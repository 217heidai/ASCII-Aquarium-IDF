// Weather page: Amap live weather for today only over plain HTTP, LVGL page.
// GUI layout ported from ClimbSnail/HoloCubic_AIO (GPL-3.0) weather app
// (src/app/weather/weather_gui.c): black background, weather image icon
// top-right, city + air-quality badge top-left, scrolling weather text,
// big IBM Plex clock + date, temperature/humidity icons + bars + labels,
// animated spaceman bottom-right. No forecast screen (user asked
// 2026-12-10: today only). The fetch runs in a background task so the
// aquarium animation never blocks on the network.
#include "weather.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

#include "aquarium.h"
#include "c6_log.h"
#include "settings.h"
#include "weather_img.h"
#include "wifi_portal.h"

// Fonts: wx_font20 is the Noto Sans SC subset at 20 px (AIO ch_font20
// equivalent); lv_font_ibmplex_115/64 are IBM Plex Sans digits for the
// clock (AIO's clock fonts, regenerated for LVGL 9 from the same TTF).
// The "115"/"64" names are AIO's (Lvgl Font Tool sizes); lv_font_conv
// reproduces AIO's digit metrics (adv ~40/22 px, box_h ~48/27 px) at
// sizes 67/38, so the files are generated at 67 and 38 px.
extern lv_font_t wx_font20;
extern lv_font_t lv_font_ibmplex_115;
extern lv_font_t lv_font_ibmplex_64;

namespace {

constexpr uint32_t kRefreshMs = 900000;      // 15 min (HoloCubic default)
constexpr uint32_t kRetryMs = 60000;         // retry 60 s after a failure
constexpr uint32_t kNotReadyMs = 5000;       // re-check STA/key every 5 s
// Kept short so closing the page returns the RTCRAM stack + response buffer
// to the LPRAM heap quickly: the DNS/connect path has no data event to abort
// on. Neither allocation costs DMA now.
constexpr int kHttpTimeoutMs = 5000;
// Response buffer for Amap JSON. Was 8192, but after STA connects the
// default heap's largest free block is only ~6 KB (task stack 2 KB +
// STA/NTP), so the 8 KB malloc failed ("no heap for response buffer")
// and weather never fetched. Live-only now (~250 B). fix29: 2048, not
// 4096 — the 4 KB buffer sat in DMA-capable RAM and the fetch's DMA
// fell to ~3.1 KB with a station on the AP, so DNS failed (202).
// 2048 still leaves 8x margin over the ~250 B live response.
constexpr size_t kRespBufSize = 2048;

// ---- Fetched data (written only by the fetch task) ----
// Live weather for today only; no forecast (user asked 2026-12-10).
struct WeatherData {
    char city[32];
    char cond[32];
    char temp[8];
    char hum[8];
    char windDir[16];
    char windPow[16];
    int code = 0;       // index into weaImage_map (AIO weatherMap)
    int airQulity = 0;  // 0..5, AIO airQualityCh index (wind-derived, see below)
    bool valid = false;
};
WeatherData s_data = {};  // zeroed: a missing API field shows empty, not garbage

// ---- LVGL page (AIO scr_1 layout, 240x240) ----
lv_obj_t* s_page = nullptr;
lv_obj_t* s_weatherImg = nullptr;
lv_obj_t* s_cityLabel = nullptr;
lv_obj_t* s_airQualityBtn = nullptr;
lv_obj_t* s_airQualityLabel = nullptr;
lv_obj_t* s_txtLabel = nullptr;
lv_obj_t* s_clockLabel1 = nullptr;  // HH MM, 115 px
lv_obj_t* s_clockLabel2 = nullptr;  // seconds, 64 px
lv_obj_t* s_dateLabel = nullptr;
lv_obj_t* s_tempImg = nullptr;
lv_obj_t* s_tempBar = nullptr;
lv_obj_t* s_tempLabel = nullptr;
lv_obj_t* s_humiImg = nullptr;
lv_obj_t* s_humiBar = nullptr;
lv_obj_t* s_humiLabel = nullptr;
lv_obj_t* s_spaceImg = nullptr;  // spaceman, cycles manImage_map[0..9]
bool s_active = false;
int s_manIndex = 0;
// Spaceman frame timer: AIO cycles every 30 ms, but at the port's ~30 fps
// that repaints the 80x80 box every frame and the box visibly flickers.
// 150 ms/frame keeps the astronaut animated without the repaint shimmer.
uint32_t s_lastSpaceMs = 0;
static const uint32_t kSpaceFrameMs = 150;
int s_lastClockSec = -1;  // clock labels refresh only when the second changes
// Set by the fetch task when data changed; cleared by weather_service()
// after applying the labels. The fetch task never touches LVGL itself:
// it only updates data + this flag, and the main loop applies the
// labels. (The fetch task used to take the LVGL lock here every 5 s,
// which starved the AP DHCP server — no-weather test passed, full
// firmware failed.)
volatile bool s_uiDirty = false;
// True while the fetch task exists. It is NOT started in weather_init():
// starting it early broke AP DHCP at association time (task-only failed,
// page-only passed). It starts only when the weather page opens while STA
// is connected, and is torn down when the page closes.
volatile bool s_taskStarted = false;
// Set when the weather page closes: the fetch task exits its loop.
static volatile bool s_taskStop = false;

// Task stack + TCB live in RTCRAM (LPRAM), the only C6 memory type without
// MALLOC_CAP_DMA, so this 2 KB stack no longer comes out of the DMA heap
// the AP needs. Allocated on page open and freed by weather_service();
// creation and deletion both happen in the main loop, gated by
// s_taskFinished, so the static buffers can never be reused while the
// task is still running on them.
constexpr uint32_t kTaskStackBytes = 2048;
static StackType_t* s_taskStack = nullptr;
static StaticTask_t* s_taskTcb = nullptr;
static TaskHandle_t s_taskHandle = nullptr;
static volatile bool s_taskFinished = false;

// Fetch deadline, kept across task restarts. weather_toggle() tears the
// fetch task down on every page close and weather_service() recreates it
// on the next open; without a surviving deadline each switch looks like a
// fresh start and immediately runs two httpGet() calls (IP adcode lookup
// + live weather), whose DNS/TCP/esp_http_client allocations churn the
// DMA heap. 0 means "fetch immediately on the very first start".
static uint32_t s_nextFetchMs = 0;
// STA reconnect detection belongs in the main loop, not in the task:
// a task restart used to look like a reconnect and cleared the IP cache.
static bool s_wifiWasConnected = false;
// The fetch task is the sole owner of s_ipAdcode / s_ipCity /
// s_ipAdcodeReady. The main loop only bumps a generation counter on a real
// STA (re)connect; the task compares its own copy before each fetch and
// clears the cache itself. That keeps every cache read/write in one task
// (no torn adcode, no lost clear) while still surviving task restarts:
// s_taskGeneration is file-static, so a new task does not misread its
// start as a reconnect. Both counters are monotonically increasing and
// each has exactly one writer.
static volatile uint32_t s_staGeneration = 0;   // written by the main loop
static uint32_t s_taskGeneration = 0;           // written by the fetch task

const char kWeekDayCh[7][4] = {"日", "一", "二", "三", "四", "五", "六"};
const char kAirQualityCh[6][10] = {"优", "良", "轻度", "中度", "重度", "严重"};

// AIO weatherMap (Amap condition string -> weaImage_map index), verbatim.
// weaImage_map order is {weather_0, weather_9, weather_14, weather_5,
// weather_25, weather_30, weather_26, weather_11, weather_23}.
int weatherCodeFor(const char* cond) {
    struct Entry { const char* name; int code; };
    static const Entry kMap[] = {
        {"晴", 0}, {"少云", 0}, {"热", 0}, {"冷", 0}, {"未知", 0},
        {"阴", 1}, {"疾风", 1}, {"大风", 1}, {"烈风", 1}, {"风暴", 1},
        {"狂爆风", 1}, {"飓风", 1}, {"热带风暴", 1},
        {"阵雨", 2}, {"小雨", 2}, {"中雨", 2}, {"大雨", 2}, {"暴雨", 2},
        {"大暴雨", 2}, {"特大暴雨", 2}, {"强阵雨", 2}, {"极端降雨", 2},
        {"毛毛雨/细雨", 2}, {"雨", 2}, {"小雨-中雨", 2}, {"中雨-大雨", 2},
        {"大雨-暴雨", 2}, {"暴雨-大暴雨", 2}, {"大暴雨-特大暴雨", 2},
        {"晴间多云", 3}, {"多云", 3}, {"有风", 3}, {"平静", 3},
        {"微风", 3}, {"和风", 3}, {"清风", 3}, {"强风/劲风", 3},
        {"雷阵雨并伴有冰雹", 4}, {"冻雨", 4},
        {"霾", 5}, {"中度霾", 5}, {"重度霾", 5}, {"严重霾", 5},
        {"雾", 5}, {"浓雾", 5}, {"强浓雾", 5}, {"轻雾", 5},
        {"大雾", 5}, {"特强浓雾", 5},
        {"浮尘", 6}, {"扬沙", 6}, {"沙尘暴", 6}, {"强沙尘暴", 6},
        {"龙卷风", 6},
        {"雷阵雨", 7}, {"强雷阵雨", 7},
        {"雨雪天气", 8}, {"雨夹雪", 8}, {"阵雨夹雪", 8}, {"雪", 8},
        {"阵雪", 8}, {"小雪", 8}, {"中雪", 8}, {"大雪", 8},
        {"暴雪", 8}, {"小雪-中雪", 8}, {"中雪-大雪", 8}, {"大雪-暴雪", 8},
    };
    for (const auto& e : kMap) {
        if (strcmp(cond, e.name) == 0) return e.code;
    }
    return 0;  // unknown -> sunny icon (AIO default)
}

// AIO airQulityLevel: Amap has no air-quality field, so AIO derives a
// 0..5 level from the wind-power number (its own comment says so).
// windpower looks like "≤3" or "4"; extract the digits.
int airQulityLevel(const char* windPow) {
    int number = 0;
    for (const char* p = windPow; *p; ++p) {
        if (*p >= '0' && *p <= '9') number = number * 10 + (*p - '0');
    }
    if (number <= 3) return 0;
    if (number <= 4) return 1;
    if (number <= 6) return 2;
    if (number <= 8) return 3;
    if (number <= 9) return 4;
    return 5;
}

// Weekday from Y/M/D (Zeller's congruence). Returns 0=Sunday..6=Saturday.
int weekdayOf(int y, int m, int d) {
    if (m < 3) { m += 12; y -= 1; }
    int k = y % 100, j = y / 100;
    int h = (d + (13 * (m + 1)) / 5 + k + k / 4 + j / 4 + 5 * j) % 7;
    return (h + 6) % 7;  // Zeller: 0=Saturday -> shift to 0=Sunday
}

// Record a data change (fetch task only). Never touches LVGL: it only
// updates the data + dirty flag; weather_service() applies it from the
// main loop.
void setDirty() { s_uiDirty = true; }

// Apply s_data to the weather widgets (call with the LVGL lock held,
// from weather_service() in the main loop only). Mirrors AIO
// display_weather(): city, air-quality badge, icon, scrolling text,
// temperature/humidity bars + labels.
// When no valid fetch has happened yet (STA down, no API key, or fetch
// failed), s_data is zeroed: show "--" placeholders instead of the
// misleading 0°C / 0% that atoi("") produces, and keep the city label
// from create_page instead of clearing it to empty.
void updateWeatherLabels() {
    if (s_data.city[0] != '\0') {
        lv_label_set_text(s_cityLabel, s_data.city);
        if (strlen(s_data.city) > 6) {
            lv_obj_align(s_cityLabel, LV_ALIGN_TOP_LEFT, 5, 15);
        } else {
            lv_obj_align(s_cityLabel, LV_ALIGN_TOP_LEFT, 20, 15);
        }
    }
    if (s_data.valid) {
        lv_label_set_text(s_airQualityLabel, kAirQualityCh[s_data.airQulity]);
        lv_image_set_src(s_weatherImg, weaImage_map[s_data.code]);
        lv_label_set_text_fmt(s_txtLabel, "   今日天气:%s, %s风%s级.              ",
                              s_data.cond, s_data.windDir, s_data.windPow);
        int tempC = atoi(s_data.temp);
        int humPct = atoi(s_data.hum);
        lv_bar_set_value(s_tempBar, tempC, LV_ANIM_ON);
        lv_label_set_text_fmt(s_tempLabel, "%2d°C", tempC);
        lv_bar_set_value(s_humiBar, humPct, LV_ANIM_ON);
        lv_label_set_text_fmt(s_humiLabel, "%d%%", humPct);
    } else {
        // No data yet: placeholders, bars empty. NOTE: the scrolling
        // text must only use glyphs present in wx_font20 (ASCII
        // 0x20-0x7E plus the weather subset); "正在获取" and the "…"
        // ellipsis are NOT in the font and render as tofu boxes.
        // "今日天气" + ASCII ":" + "--" are all in the font.
        lv_label_set_text(s_airQualityLabel, "--");
        lv_label_set_text(s_txtLabel, "   今日天气:--              ");
        // Temp bar range is -50..50, so 0 would draw half full; use
        // the minimum (-50) for a truly empty bar.
        lv_bar_set_value(s_tempBar, -50, LV_ANIM_OFF);
        lv_label_set_text(s_tempLabel, "--°C");
        lv_bar_set_value(s_humiBar, 0, LV_ANIM_OFF);
        lv_label_set_text(s_humiLabel, "--%");
    }
}

// Apply the clock + date (call with the LVGL lock held, main loop
// only). Mirrors AIO display_time().
void updateClockLabels() {
    lv_label_set_text_fmt(s_clockLabel1, "%02d#ffa500 %02d#", g_clkHour, g_clkMin);
    lv_label_set_text_fmt(s_clockLabel2, "%02d", g_clkSec);
    lv_label_set_text_fmt(s_dateLabel, "%2d月%2d日   周%s", g_clkMonth, g_clkDay,
                          kWeekDayCh[weekdayOf(g_clkYear, g_clkMonth, g_clkDay)]);
}

// ---- HTTP + JSON ----
bool httpGet(const char* url, char* out, size_t outSize) {
    // perform() + event handler is the documented pattern: it handles both
    // Content-Length and chunked bodies. (perform() followed by
    // read_response() would lose the body — perform already consumes it.)
    struct HttpCtx {
        char* buf;
        size_t cap;
        size_t len;
    };
    auto onEvent = [](esp_http_client_event_t* evt) -> esp_err_t {
        if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data && evt->data_len > 0) {
            auto* ctx = (HttpCtx*)evt->user_data;
            size_t avail = ctx->cap - 1 - ctx->len;
            size_t n = evt->data_len < (int)avail ? (size_t)evt->data_len : avail;
            memcpy(ctx->buf + ctx->len, evt->data, n);
            ctx->len += n;
            ctx->buf[ctx->len] = '\0';
        }
        return ESP_OK;
    };
    HttpCtx ctx{out, outSize, 0};
    out[0] = '\0';
    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.timeout_ms = kHttpTimeoutMs;
    // Small internal buffer: the heap's largest free block is only ~6 KB
    // after STA connects, and the 4 KB response buffer is already held,
    // so the default 4096 would fail to allocate mid-fetch. 1024 is
    // enough (Amap responses are ~1 KB; the event handler accumulates
    // into the response buffer across chunks).
    cfg.buffer_size = 1024;
    cfg.event_handler = onEvent;
    cfg.user_data = &ctx;
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return false;
    bool ok = esp_http_client_perform(client) == ESP_OK &&
              esp_http_client_get_status_code(client) == 200 && ctx.len > 0;
    esp_http_client_cleanup(client);
    return ok;
}

bool getStrField(cJSON* obj, const char* key, char* dst, size_t n) {
    cJSON* item = cJSON_GetObjectItem(obj, key);
    if (!cJSON_IsString(item) || !item->valuestring) return false;
    strncpy(dst, item->valuestring, n - 1);
    dst[n - 1] = '\0';
    return true;
}

// IP auto-detect (2026-12-11): Amap IP location returns the caller's
// public-IP city adcode. The board sits behind the home router, so the
// public IP is the home's — the detected city is the home city. There is
// no web config for adcode any more; the city is always auto-detected.
// RAM cache only, never flash: fetched once, on the first weather fetch
// after each WiFi (re)connection, then reused for the rest of that
// connection.
char s_ipAdcode[16] = "";
char s_ipCity[32] = "";  // city name that came with the adcode, for display
bool s_ipAdcodeReady = false;  // true once attempted (ok or not) this session

bool parseLive(const char* json) {
    cJSON* root = cJSON_Parse(json);
    if (!root) return false;
    bool ok = false;
    cJSON* status = cJSON_GetObjectItem(root, "status");
    if (cJSON_IsString(status) && strcmp(status->valuestring, "1") == 0) {
        cJSON* lives = cJSON_GetObjectItem(root, "lives");
        cJSON* live = cJSON_GetArrayItem(lives, 0);
        if (live) {
            WeatherData d = s_data;
            // City name comes with the adcode from the IP lookup (same
            // call), so the display shows the auto-detected city rather
            // than the weather API's copy of it.
            if (s_ipCity[0]) {
                snprintf(d.city, sizeof(d.city), "%s", s_ipCity);
            } else {
                getStrField(live, "city", d.city, sizeof(d.city));
            }
            getStrField(live, "weather", d.cond, sizeof(d.cond));
            getStrField(live, "temperature", d.temp, sizeof(d.temp));
            getStrField(live, "humidity", d.hum, sizeof(d.hum));
            getStrField(live, "winddirection", d.windDir, sizeof(d.windDir));
            getStrField(live, "windpower", d.windPow, sizeof(d.windPow));
            d.code = weatherCodeFor(d.cond);
            d.airQulity = airQulityLevel(d.windPow);
            s_data = d;
            ok = true;
        }
    }
    cJSON_Delete(root);
    return ok;
}

bool fetchAdcodeFromIp(char* respBuf, size_t respSize) {
    char url[192];
    snprintf(url, sizeof(url), "http://restapi.amap.com/v3/ip?key=%s",
             g_settings.weatherApiKey);
    if (!httpGet(url, respBuf, respSize)) return false;
    cJSON* root = cJSON_Parse(respBuf);
    if (!root) return false;
    bool ok = false;
    cJSON* status = cJSON_GetObjectItem(root, "status");
    if (cJSON_IsString(status) && strcmp(status->valuestring, "1") == 0) {
        char adcode[16] = "";
        if (getStrField(root, "adcode", adcode, sizeof(adcode)) && adcode[0]) {
            snprintf(s_ipAdcode, sizeof(s_ipAdcode), "%s", adcode);
            // The city name comes with the adcode in the same response;
            // the weather display shows this name (see parseLive).
            char city[32] = "";
            if (getStrField(root, "city", city, sizeof(city)) && city[0]) {
                snprintf(s_ipCity, sizeof(s_ipCity), "%s", city);
            }
            C6_LOG("weather: ip auto %s adcode %s", s_ipCity, s_ipAdcode);
            ok = true;
        }
    }
    cJSON_Delete(root);
    return ok;
}

// One fetch cycle: live weather for today only (no forecast).
bool fetchWeather(char* respBuf, size_t respSize) {
    // City is always auto-detected from IP now (no web config for adcode);
    // once per WiFi connection (see s_ipAdcodeReady).
    const char* city;
    if (!s_ipAdcodeReady) {
        s_ipAdcodeReady = true;
        fetchAdcodeFromIp(respBuf, respSize);
    }
    city = s_ipAdcode[0] != '\0' ? s_ipAdcode : "310000";
    char url[192];
    snprintf(url, sizeof(url),
             "http://restapi.amap.com/v3/weather/weatherInfo?key=%s&city=%s"
             "&extensions=base",
             g_settings.weatherApiKey, city);
    if (!httpGet(url, respBuf, respSize) || !parseLive(respBuf)) return false;
    return true;
}

// Sleep in 1 s slices so a stop request (s_taskStop) is honored within ~1 s
// even during the 15 min / 60 s waits.
static void sleepStopAware(uint32_t ms) {
    uint32_t whole = ms / 1000;
    for (uint32_t i = 0; i < whole && !s_taskStop; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    uint32_t rem = ms % 1000;
    if (rem && !s_taskStop) {
        vTaskDelay(pdMS_TO_TICKS(rem));
    }
}

void weatherTask(void* arg) {
    (void)arg;
    // Lazy response buffer: allocated only when a fetch is about to
    // happen (STA connected + key present), and kept for the task's
    // lifetime. (fix27 reverted fix26's static .bss buffer: .bss eats
    // the same SRAM the heap draws from, so the static buffer shrank
    // DMA by 4 KB from boot and made "m f auth" worse. Lazy heap
    // allocation leaves the 4 KB free until a fetch actually runs,
    // and the fetch is gated while a station is on the AP.)
    char* respBuf = nullptr;
    while (!s_taskStop) {
        bool connected = wifi_sta_connected();
        if (!connected) {
            // No LVGL here: just record the status; the main loop
            // applies it. (The old 5 s lock cycle starved AP DHCP.)
            setDirty();
            sleepStopAware(kNotReadyMs);
            continue;
        }
        if (g_settings.weatherApiKey[0] == '\0') {
            setDirty();
            sleepStopAware(kNotReadyMs);
            continue;
        }
        // Honour the deadline set by the previous task run. A page switch
        // restarts this task but must not restart the DNS/TCP/HTTP burst:
        // each burst allocates lwIP PCBs and esp_http_client buffers in
        // DMA-capable RAM and fragments it down to <1.7 KB (AP auth then
        // fails with "wifi:mem fail"). Waiting here also keeps respBuf
        // unallocated, so no RTCRAM is pinned during the idle interval.
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        if (s_nextFetchMs != 0 && (int32_t)(s_nextFetchMs - now) > 0) {
            sleepStopAware(s_nextFetchMs - now);
            continue;
        }
        if (!respBuf) {
            // Prefer RTC fast memory (LPRAM). On the C6 every RAM-type
            // heap carries MALLOC_CAP_DMA, so MALLOC_CAP_8BIT alone still
            // takes the 4 KB of DMA that AP DHCP needs; RTCRAM is the only
            // type without that cap. Fall back to normal RAM if short.
            respBuf = (char*)heap_caps_malloc_prefer(
                kRespBufSize, 2,
                (uint32_t)MALLOC_CAP_RTCRAM, (uint32_t)MALLOC_CAP_8BIT);
            if (!respBuf) {
                C6_LOG("weather: no heap for response buffer");
                sleepStopAware(kRetryMs);
                continue;
            }
        }
        // fix24: don't fetch while a station is on the AP. The fetch's
        // DNS/HTTP allocations drive DMA to ~1.2 KB and starve the DHCP
        // exchange (wifi:mem fail, phone leaves after ~18 s with no IP).
        // Wait up to 15 s for the station to finish DHCP; if it's still
        // there, fetch anyway — DHCP is long done by then, and the fetch
        // only needs the burst window to be clear.
        for (int i = 0; i < 3; i++) {
            wifi_sta_list_t stas = {};
            if (esp_wifi_ap_get_sta_list(&stas) != ESP_OK || stas.num == 0) break;
            sleepStopAware(5000);
        }
        // Consume a STA (re)connect here, in the only task that owns the
        // IP cache, so the clear cannot interleave with fetchWeather()'s
        // reads or fetchAdcodeFromIp()'s snprintf. s_taskGeneration is
        // file-static: a restarted task sees the last generation and does
        // not mistake its own start for a reconnect.
        if (s_taskGeneration != s_staGeneration) {
            s_taskGeneration = s_staGeneration;
            s_ipAdcode[0] = '\0';
            s_ipCity[0] = '\0';
            s_ipAdcodeReady = false;
        }
        // Log the heap right before the fetch: the DNS failure
        // (getaddrinfo 202, preceded by wifi:mem fail) is a WiFi/DMA
        // memory problem, not default heap, so both heaps are shown.
        C6_LOG("weather fetch heap dma=%u largest=%u default=%u largest=%u",
               heap_caps_get_free_size(MALLOC_CAP_DMA),
               heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
               heap_caps_get_free_size(MALLOC_CAP_DEFAULT),
               heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT));
        if (fetchWeather(respBuf, kRespBufSize)) {
            s_data.valid = true;
            setDirty();
            s_nextFetchMs = (uint32_t)(esp_timer_get_time() / 1000) + kRefreshMs;
            C6_LOG("weather updated %s %s°C (stack free %u)",
                   s_data.city, s_data.temp,
                   uxTaskGetStackHighWaterMark(nullptr));
        } else {
            // Keep the last good data (if any) on screen.
            setDirty();
            s_nextFetchMs = (uint32_t)(esp_timer_get_time() / 1000) + kRetryMs;
            C6_LOG("weather fetch failed (stack free %u)",
                   uxTaskGetStackHighWaterMark(nullptr));
        }
    }
    // Page closed: free the response buffer, then suspend instead of
    // deleting ourselves. weather_service() (main loop) deletes the task
    // and frees the RTCRAM stack/TCB, so no static buffer is reused while
    // the task still runs on it. vTaskSuspend(nullptr) never returns.
    if (respBuf) {
        heap_caps_free(respBuf);
    }
    s_taskFinished = true;
    vTaskSuspend(nullptr);
}

}  // namespace

// Create the LVGL weather page (hidden) without starting the fetch
// task. Layout mirrors AIO display_weather_init() (240x240, black
// background).
void weather_create_page() {
    lvgl_port_lock(0);
    s_page = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_page, SCREEN_W, SCREEN_H);
    lv_obj_set_pos(s_page, 0, 0);
    lv_obj_set_style_bg_color(s_page, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_page, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_page, 0, 0);
    lv_obj_set_style_pad_all(s_page, 0, 0);
    lv_obj_set_style_radius(s_page, 0, 0);
    lv_obj_set_hidden(s_page, true);

    // Weather icon (image, top-right).
    s_weatherImg = lv_image_create(s_page);
    lv_image_set_src(s_weatherImg, weaImage_map[0]);
    lv_obj_align(s_weatherImg, LV_ALIGN_TOP_RIGHT, -10, 10);

    // City name (top-left).
    s_cityLabel = lv_label_create(s_page);
    lv_obj_set_style_text_font(s_cityLabel, &wx_font20, 0);
    lv_obj_set_style_text_color(s_cityLabel, lv_color_white(), 0);
    lv_obj_set_style_text_opa(s_cityLabel, LV_OPA_COVER, 0);
    lv_label_set_recolor(s_cityLabel, true);
    // No default city name: before the first successful fetch the city is
    // unknown, so show nothing instead of a misleading hardcoded "上海".
    // applyWeatherData fills in the auto-detected city once fetched.
    lv_label_set_text(s_cityLabel, "");
    lv_obj_align(s_cityLabel, LV_ALIGN_TOP_LEFT, 20, 25);

    // Air-quality badge (orange button, top area).
    s_airQualityBtn = lv_btn_create(s_page);
    lv_obj_set_style_border_width(s_airQualityBtn, 0, 0);
    lv_obj_set_pos(s_airQualityBtn, 90, 15);
    lv_obj_set_size(s_airQualityBtn, 50, 25);
    lv_obj_set_style_bg_color(s_airQualityBtn, lv_palette_main(LV_PALETTE_ORANGE),
                              LV_STATE_DEFAULT);
    s_airQualityLabel = lv_label_create(s_airQualityBtn);
    lv_obj_set_style_text_font(s_airQualityLabel, &wx_font20, 0);
    lv_obj_set_style_text_color(s_airQualityLabel, lv_color_white(), 0);
    lv_obj_set_style_text_opa(s_airQualityLabel, LV_OPA_COVER, 0);
    lv_obj_align(s_airQualityLabel, LV_ALIGN_CENTER, 0, 0);
    lv_label_set_text(s_airQualityLabel, kAirQualityCh[0]);

    // Scrolling weather text.
    s_txtLabel = lv_label_create(s_page);
    lv_obj_set_style_text_font(s_txtLabel, &wx_font20, 0);
    lv_obj_set_style_text_color(s_txtLabel, lv_color_white(), 0);
    lv_obj_set_style_text_opa(s_txtLabel, LV_OPA_COVER, 0);
    lv_label_set_text(s_txtLabel, "最低气温12°C, ");
    lv_obj_set_size(s_txtLabel, 120, 30);
    lv_label_set_long_mode(s_txtLabel, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_label_set_text_fmt(s_txtLabel, "晴天, %s 0 级.   ", "风力");
    lv_obj_align(s_txtLabel, LV_ALIGN_TOP_LEFT, 10, 50);

    // Big clock: hour + minute (115 px, minute in orange), seconds (64 px).
    s_clockLabel1 = lv_label_create(s_page);
    lv_obj_set_style_text_font(s_clockLabel1, &lv_font_ibmplex_115, 0);
    lv_obj_set_style_text_color(s_clockLabel1, lv_color_white(), 0);
    lv_obj_set_style_text_opa(s_clockLabel1, LV_OPA_COVER, 0);
    lv_label_set_recolor(s_clockLabel1, true);
    lv_label_set_text_fmt(s_clockLabel1, "%02d#ffa500 %02d#", 10, 52);
    // AIO aligns at (0, 10), but its font puts the 48 px digits at the top
    // of a 131 px line, while lv_font_conv's 49 px line is filled by the
    // digits: same align would land the digits ~20 px too low, covering
    // the date row (fix14 photo). Shift up 20 px to match AIO's glyphs.
    lv_obj_align(s_clockLabel1, LV_ALIGN_LEFT_MID, 0, -10);
    s_clockLabel2 = lv_label_create(s_page);
    lv_obj_set_style_text_font(s_clockLabel2, &lv_font_ibmplex_64, 0);
    lv_obj_set_style_text_color(s_clockLabel2, lv_color_white(), 0);
    lv_obj_set_style_text_opa(s_clockLabel2, LV_OPA_COVER, 0);
    lv_label_set_recolor(s_clockLabel2, true);
    lv_label_set_text_fmt(s_clockLabel2, "%02d", 00);
    // Same compensation as the big clock: AIO's 27 px digits sit at the
    // top of a 73 px line; ours fill a 26 px line, so shift up 11 px.
    lv_obj_align(s_clockLabel2, LV_ALIGN_LEFT_MID, 165, -2);

    // Date.
    s_dateLabel = lv_label_create(s_page);
    lv_obj_set_style_text_font(s_dateLabel, &wx_font20, 0);
    lv_obj_set_style_text_color(s_dateLabel, lv_color_white(), 0);
    lv_obj_set_style_text_opa(s_dateLabel, LV_OPA_COVER, 0);
    lv_label_set_text_fmt(s_dateLabel, "%2d月%2d日   周%s", 11, 23, kWeekDayCh[1]);
    lv_obj_align(s_dateLabel, LV_ALIGN_LEFT_MID, 10, 38);

    // Temperature: icon + bar + label.
    s_tempImg = lv_image_create(s_page);
    lv_image_set_src(s_tempImg, &temp);
    lv_image_set_scale(s_tempImg, 180);
    lv_obj_align(s_tempImg, LV_ALIGN_LEFT_MID, 10, 70);
    s_tempBar = lv_bar_create(s_page);
    lv_obj_set_style_bg_color(s_tempBar, lv_color_hex(0x000000), 0);
    lv_obj_set_style_border_width(s_tempBar, 2, 0);
    lv_obj_set_style_border_color(s_tempBar, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_pad_top(s_tempBar, 1, 0);
    lv_obj_set_style_pad_bottom(s_tempBar, 1, 0);
    lv_obj_set_style_pad_left(s_tempBar, 1, 0);
    lv_obj_set_style_pad_right(s_tempBar, 1, 0);
    lv_bar_set_range(s_tempBar, -50, 50);
    lv_obj_set_size(s_tempBar, 60, 12);
    lv_obj_set_style_bg_color(s_tempBar, lv_palette_main(LV_PALETTE_RED),
                              LV_PART_INDICATOR);
    lv_bar_set_value(s_tempBar, 10, LV_ANIM_ON);
    lv_obj_align(s_tempBar, LV_ALIGN_LEFT_MID, 35, 70);
    s_tempLabel = lv_label_create(s_page);
    lv_obj_set_style_text_font(s_tempLabel, &wx_font20, 0);
    lv_obj_set_style_text_color(s_tempLabel, lv_color_white(), 0);
    lv_obj_set_style_text_opa(s_tempLabel, LV_OPA_COVER, 0);
    lv_label_set_text_fmt(s_tempLabel, "%2d°C", 18);
    lv_obj_align(s_tempLabel, LV_ALIGN_LEFT_MID, 103, 70);

    // Humidity: icon + bar + label.
    s_humiImg = lv_image_create(s_page);
    lv_image_set_src(s_humiImg, &humi);
    lv_image_set_scale(s_humiImg, 180);
    lv_obj_align(s_humiImg, LV_ALIGN_LEFT_MID, 0, 100);
    s_humiBar = lv_bar_create(s_page);
    lv_obj_set_style_bg_color(s_humiBar, lv_color_hex(0x000000), 0);
    lv_obj_set_style_border_width(s_humiBar, 2, 0);
    lv_obj_set_style_border_color(s_humiBar, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_pad_top(s_humiBar, 1, 0);
    lv_obj_set_style_pad_bottom(s_humiBar, 1, 0);
    lv_obj_set_style_pad_left(s_humiBar, 1, 0);
    lv_obj_set_style_pad_right(s_humiBar, 1, 0);
    lv_bar_set_range(s_humiBar, 0, 100);
    lv_obj_set_size(s_humiBar, 60, 12);
    lv_obj_set_style_bg_color(s_humiBar, lv_palette_main(LV_PALETTE_BLUE),
                              LV_PART_INDICATOR);
    lv_bar_set_value(s_humiBar, 49, LV_ANIM_ON);
    lv_obj_align(s_humiBar, LV_ALIGN_LEFT_MID, 35, 100);
    s_humiLabel = lv_label_create(s_page);
    lv_obj_set_style_text_font(s_humiLabel, &wx_font20, 0);
    lv_obj_set_style_text_color(s_humiLabel, lv_color_white(), 0);
    lv_obj_set_style_text_opa(s_humiLabel, LV_OPA_COVER, 0);
    lv_label_set_text(s_humiLabel, "50%");
    lv_obj_align(s_humiLabel, LV_ALIGN_LEFT_MID, 103, 100);

    // Spaceman (bottom-right, cycles manImage_map frames).
    s_spaceImg = lv_image_create(s_page);
    lv_image_set_src(s_spaceImg, manImage_map[0]);
    lv_obj_align(s_spaceImg, LV_ALIGN_BOTTOM_RIGHT, -10, -10);

    // Show the real clock/date immediately (before the first fetch).
    updateClockLabels();
    lvgl_port_unlock();
}

void weather_init() {
    // Page only. The fetch task is NOT started here, nor at STA
    // connect: the fetch's DNS/HTTP allocations still draw DMA during
    // association, where the canvas leaves little headroom (fix27: phone
    // associates and weather fetches, but DHCP times out). Stack and
    // response buffer are in RTCRAM now. weather_service() starts the
    // task only when the weather page opens, after portal DHCP succeeded.
    weather_create_page();
}

// Start only the fetch task, without creating the LVGL page.
// The decoupled task touches no LVGL object.
// Stack is 2048 bytes, not 2560: ESP-IDF FreeRTOS takes usStackDepth in
// bytes (StackType_t is 1 byte on this port), unlike vanilla FreeRTOS's
// words. fix27/fix28 logs show the task's peak is ~1404 bytes (high-water
// ~1156 free of 2560), so 2048 leaves ~644 bytes of headroom. It now comes
// from RTCRAM via xTaskCreateStatic instead of xTaskCreate's DMA-capable
// heap, so opening this page no longer costs the AP any DMA. No fallback
// to normal RAM: that would put the stack straight back into DMA. If LPRAM
// is short we simply don't start; weather_service retries next loop. The
// high-water mark is still logged in weatherTask so an overflow risk stays
// visible.
void weather_start_task() {
    if (s_taskStarted) return;  // already running
    if (!s_taskStack) {
        s_taskStack = (StackType_t*)heap_caps_malloc(kTaskStackBytes,
                                                     MALLOC_CAP_RTCRAM);
    }
    if (!s_taskTcb) {
        s_taskTcb = (StaticTask_t*)heap_caps_malloc(sizeof(StaticTask_t),
                                                    MALLOC_CAP_RTCRAM);
    }
    if (!s_taskStack || !s_taskTcb) {
        C6_LOG("weather: no RTCRAM for task stack");
        heap_caps_free(s_taskStack);
        heap_caps_free(s_taskTcb);
        s_taskStack = nullptr;
        s_taskTcb = nullptr;
        return;
    }
    s_taskStop = false;
    s_taskFinished = false;
    s_taskStarted = true;
    s_taskHandle = xTaskCreateStatic(weatherTask, "aq_wx", kTaskStackBytes,
                                     nullptr, 2, s_taskStack, s_taskTcb);
    if (!s_taskHandle) {
        s_taskStarted = false;
        C6_LOG("weather: xTaskCreateStatic failed");
    }
}

void weather_toggle() {
    lvgl_port_lock(0);
    s_active = !s_active;
    lv_obj_set_hidden(s_page, !s_active);
    lvgl_port_unlock();
    if (!s_active) {
        // Weather page closed: stop the fetch task so its RTCRAM stack and
        // response buffer are returned to the LPRAM heap. weather_service
        // restarts it on the next open.
        s_taskStop = true;
    }
    C6_LOG("weather page %s", s_active ? "on" : "off");
}

bool weather_is_active() { return s_active; }

// Apply pending label updates from the fetch task. Main loop only: the
// fetch task never touches LVGL itself (see s_uiDirty). No-op when
// nothing changed or the page is uncreated.
// fix28: start the fetch task only when the weather page is actually
// open (s_active), not as soon as STA connects. fix27 proved the phone
// associates and weather fetches once DMA reached ~15.5 KB, but DHCP
// still timed out because the idle task's footprint left too little
// for the DHCP exchange. Deferring the task until the page opens keeps
// DMA high during AP config (when the phone needs DHCP); by the time
// the user opens the weather page, DHCP is long done. Also reaps a
// finished task here, so create/delete/free stay single-threaded.
void weather_service() {
    // Detect a real STA (re)connect here, in the main loop, so it survives
    // fetch task restarts. It used to live inside the task, where a new
    // task looked like a reconnect and cleared the IP city cache -> an
    // extra IP-location HTTP request on every weather page open.
    bool connected = wifi_sta_connected();
    if (connected && !s_wifiWasConnected) {
        // Only signal the fetch task; never touch the IP cache here. The
        // deadline is deliberately not reset: re-detecting the city waits
        // until the current refresh/retry deadline, which keeps a burst of
        // page switches from turning into a burst of DNS/HTTP fetches.
        // Explicit assignment: ++ on a volatile is deprecated in C++26
        // (and -Werror=volatile is on for this project).
        s_staGeneration = s_staGeneration + 1;
    }
    s_wifiWasConnected = connected;
    // The task suspends itself on exit; only the main loop deletes it and
    // releases the RTCRAM stack/TCB, so no buffer is reused while in use.
    if (s_taskFinished) {
        if (s_taskHandle) vTaskDelete(s_taskHandle);
        heap_caps_free(s_taskStack);
        heap_caps_free(s_taskTcb);
        s_taskHandle = nullptr;
        s_taskStack = nullptr;
        s_taskTcb = nullptr;
        s_taskStarted = false;
        s_taskStop = false;
        s_taskFinished = false;
    }
    if (!s_taskStarted && s_page && s_active && wifi_sta_connected()) {
        weather_start_task();
        C6_LOG("weather task started (heap default=%u largest=%u)",
               heap_caps_get_free_size(MALLOC_CAP_DEFAULT),
               heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT));
    }
    if (!s_page) return;
    // Spaceman: advance one frame only every kSpaceFrameMs, not every
    // main-loop call, or the 80x80 box repaints ~30x/s and flickers.
    uint32_t nowMs = (uint32_t)(esp_timer_get_time() / 1000);
    bool spaceDue = s_active && (nowMs - s_lastSpaceMs >= kSpaceFrameMs);
    bool needLock = s_uiDirty || g_clkSec != s_lastClockSec || spaceDue;
    if (!needLock) return;
    lvgl_port_lock(0);
    if (s_uiDirty) {
        updateWeatherLabels();
        s_uiDirty = false;
    }
    if (g_clkSec != s_lastClockSec) {
        updateClockLabels();
        s_lastClockSec = g_clkSec;
    }
    if (spaceDue) {
        lv_image_set_src(s_spaceImg, manImage_map[s_manIndex]);
        s_manIndex = (s_manIndex + 1) % 10;
        s_lastSpaceMs = nowMs;
    }
    lvgl_port_unlock();
}
