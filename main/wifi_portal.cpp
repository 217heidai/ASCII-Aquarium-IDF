// WiFi + web portal: softAP "Aquarium-C6" at 192.168.4.1 with a captive
// portal (minimal UDP DNS wildcard responder), the esp_http_server settings
// page, and STA WiFi + NTP when wifiEnabled is set in NVS.
// Port of the sketch's startAquariumWeb / serviceAquariumWeb / serviceWifi /
// serviceInternetTime (port-spec.md §3, §6).
#include "wifi_portal.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <string>

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#include "aquarium.h"
#include "c6_log.h"
#include "display.h"
#include "settings.h"

namespace {

// AP credentials from the sketch's C6 web-config block
// (AQUARIUM_AP_SSID / AQUARIUM_AP_PASSWORD constants).
constexpr const char* kApSsid = "Aquarium-C6";
constexpr const char* kApPassword = "aquarium123";
constexpr uint16_t kApChannel = 1;

constexpr uint32_t kWifiConnectTimeoutMs = 18000;
constexpr uint32_t kWifiReconnectDelayMs = 15000;
constexpr uint32_t kNtpRetryMs = 5000;
constexpr uint32_t kNtpRefreshMs = 3600000;
// serviceWifi intervals: active 250 / unsynced 1000 / idle 5000 / synced 10000.
constexpr uint32_t kWifiIntervalActiveMs = 250;
constexpr uint32_t kWifiIntervalUnsyncedMs = 1000;
constexpr uint32_t kWifiIntervalIdleMs = 5000;
constexpr uint32_t kWifiIntervalSyncedMs = 10000;

// Timezone table copied verbatim from the sketch (31 entries, default 5).
struct TimezoneOption {
    const char* label;
    const char* posix;
};
const TimezoneOption kTimezones[] = {
    {"UTC", "UTC0"},
    {"Hawaii", "HST10"},
    {"Alaska", "AKST9AKDT,M3.2.0/2,M11.1.0/2"},
    {"Pacific", "PST8PDT,M3.2.0/2,M11.1.0/2"},
    {"Mountain", "MST7MDT,M3.2.0/2,M11.1.0/2"},
    {"Central", "CST6CDT,M3.2.0/2,M11.1.0/2"},
    {"Eastern", "EST5EDT,M3.2.0/2,M11.1.0/2"},
    {"Atlantic", "AST4ADT,M3.2.0/2,M11.1.0/2"},
    {"Newfound", "NST3:30NDT,M3.2.0/2,M11.1.0/2"},
    {"UTC-3", "UTC3"},
    {"UTC-2", "UTC2"},
    {"UTC-1", "UTC1"},
    {"UK", "GMT0BST,M3.5.0/1,M10.5.0/2"},
    {"Central EU", "CET-1CEST,M3.5.0/2,M10.5.0/3"},
    {"Eastern EU", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"UTC+3", "UTC-3"},
    {"Iran", "IRST-3:30"},
    {"Gulf", "GST-4"},
    {"UTC+5", "UTC-5"},
    {"India", "IST-5:30"},
    {"UTC+6", "UTC-6"},
    {"UTC+7", "UTC-7"},
    {"China", "CST-8"},
    {"Japan", "JST-9"},
    {"Darwin", "ACST-9:30"},
    {"Sydney", "AEST-10AEDT,M10.1.0/2,M4.1.0/3"},
    {"UTC+11", "UTC-11"},
    {"New Zealand", "NZST-12NZDT,M9.5.0/2,M4.1.0/3"},
    {"UTC+13", "UTC-13"},
    {"UTC+14", "UTC-14"},
};
constexpr int kTimezoneCount = sizeof(kTimezones) / sizeof(kTimezones[0]);

const int kOctopusOptions[] = {1, 2, 4, 6, 12, 60};
const int kCreatureOptions[] = {0, 1, 2, 4, 6, 12, 60};

esp_netif_t* s_staNetif = nullptr;
bool s_portalStarted = false;

// STA state (serviceWifi).
bool s_staConnected = false;
bool s_staConnecting = false;
bool s_ntpStarted = false;
bool s_timeSynced = false;
uint32_t s_lastWifiServiceMs = 0;
uint32_t s_connectStartMs = 0;
uint32_t s_lastReconnectMs = 0;
uint32_t s_lastNtpAttemptMs = 0;
uint32_t s_lastNtpSyncMs = 0;
bool s_noSsidLogged = false;

uint32_t nowMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

int nearestOption(int v, const int* options, int count) {
    int best = options[0];
    int bestDiff = abs(v - options[0]);
    for (int i = 1; i < count; ++i) {
        int diff = abs(v - options[i]);
        if (diff < bestDiff) {
            bestDiff = diff;
            best = options[i];
        }
    }
    return best;
}

uint8_t normalizeBackgroundStyle(uint8_t v) { return v <= 3 ? v : 1; }

// ---- DNS wildcard responder: every query gets an A record for 192.168.4.1.
void dnsTask(void* arg) {
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        C6_LOG("dns socket failed");
        vTaskDelete(nullptr);
        return;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(53);
    if (bind(sock, (sockaddr*)&addr, sizeof(addr)) < 0) {
        C6_LOG("dns bind failed");
        close(sock);
        vTaskDelete(nullptr);
        return;
    }
    uint8_t buf[512];
    while (true) {
        sockaddr_in from{};
        socklen_t fromLen = sizeof(from);
        int len = recvfrom(sock, buf, sizeof(buf), 0, (sockaddr*)&from, &fromLen);
        if (len < 12) continue;
        if (((buf[4] << 8) | buf[5]) < 1) continue;  // QDCOUNT
        // Walk the question section to its end (labels + QTYPE/QCLASS).
        int pos = 12;
        while (pos < len && buf[pos] != 0) pos += buf[pos] + 1;
        pos += 1 + 4;
        if (pos > len || pos + 16 > (int)sizeof(buf)) continue;
        buf[2] = 0x81;
        buf[3] = 0x80;  // standard response, no error
        buf[6] = 0;
        buf[7] = 1;  // ANCOUNT
        buf[8] = buf[9] = 0;
        buf[10] = buf[11] = 0;
        uint8_t* ans = buf + pos;
        ans[0] = 0xC0;
        ans[1] = 0x0C;  // name: pointer to the question
        ans[2] = 0;
        ans[3] = 1;  // TYPE A
        ans[4] = 0;
        ans[5] = 1;  // CLASS IN
        ans[6] = 0;
        ans[7] = 0;
        ans[8] = 0;
        ans[9] = 60;  // TTL 60 s
        ans[10] = 0;
        ans[11] = 4;  // RDLENGTH
        ans[12] = 192;
        ans[13] = 168;
        ans[14] = 4;
        ans[15] = 1;  // 192.168.4.1
        sendto(sock, buf, pos + 16, 0, (sockaddr*)&from, fromLen);
    }
}

// ---- Settings page (same HTML/fields as the sketch) ----
std::string optionList(const int* options, int count, int current) {
    std::string out;
    char tmp[40];
    for (int i = 0; i < count; ++i) {
        snprintf(tmp, sizeof(tmp), "<option value=\"%d\"%s>%d</option>", options[i],
                 options[i] == current ? " selected" : "", options[i]);
        out += tmp;
    }
    return out;
}

void appendInt(std::string& out, int v) {
    char tmp[16];
    snprintf(tmp, sizeof(tmp), "%d", v);
    out += tmp;
}

std::string buildPage(bool saved) {
    const Settings& s = g_settings;
    std::string p;
    p.reserve(3800);
    p += "<!DOCTYPE html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">";
    p += "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">";
    p += "<title>鱼缸设置</title><style>body{font-family:sans-serif;margin:16px;color:#222;background:#eaf4f4}h1{font-size:20px}label{display:block;margin:12px 0 4px}input,select{font-size:16px;padding:6px;width:100%;box-sizing:border-box}button{font-size:17px;padding:10px 18px;margin:14px 8px 0 0;background:#0a7;border:0;color:#fff;border-radius:6px}.ok{color:#0a7}</style></head><body>";
    p += "<h1>鱼缸设置</h1>";
    if (saved) p += "<p class=\"ok\">已保存，鱼缸已更新。</p>";
    p += "<form method=\"POST\" action=\"/save\">";
    p += "<label>鱼的数量 (0-48)</label><input type=\"number\" name=\"fish\" min=\"0\" max=\"48\" value=\"";
    appendInt(p, s.fishTargetCount);
    p += "\">";
    p += "<label>气泡数量 (0-50)</label><input type=\"number\" name=\"bubbles\" min=\"0\" max=\"50\" value=\"";
    appendInt(p, s.bubbleTargetCount);
    p += "\">";
    p += "<label>章鱼出现 (每小时几次)</label><select name=\"oct\">";
    p += optionList(kOctopusOptions, 6, nearestOption(s.octopusFrequency, kOctopusOptions, 6));
    p += "</select>";
    p += "<label>海马出现 (每小时几次)</label><select name=\"sea\">";
    p += optionList(kOctopusOptions, 6, nearestOption(s.seahorseFrequency, kOctopusOptions, 6));
    p += "</select>";
    p += "<label>蜗牛出现 (每小时几次，0=关闭)</label><select name=\"snail\">";
    p += optionList(kCreatureOptions, 7, nearestOption(s.snailFrequency, kCreatureOptions, 7));
    p += "</select>";
    p += "<label>水母出现 (每小时几次，0=关闭)</label><select name=\"jelly\">";
    p += optionList(kCreatureOptions, 7, nearestOption(s.jellyfishFrequency, kCreatureOptions, 7));
    p += "</select>";
    p += "<label>自动喂食 (每小时几次，0=关闭)</label><select name=\"feed\">";
    p += optionList(kCreatureOptions, 7, nearestOption(s.autoFeedFrequency, kCreatureOptions, 7));
    p += "</select>";
    p += "<label>屏幕亮度 (10-100%)</label><input type=\"number\" name=\"brite\" min=\"10\" max=\"100\" value=\"";
    appendInt(p, s.lcdBacklightBrightness);
    p += "\">";
    p += "<label>时钟小时 (0-23)</label><input type=\"number\" name=\"clkh\" min=\"0\" max=\"23\" value=\"";
    appendInt(p, s.clockHour);
    p += "\">";
    p += "<label>时钟分钟 (0-59)</label><input type=\"number\" name=\"clkm\" min=\"0\" max=\"59\" value=\"";
    appendInt(p, s.clockMinute);
    p += "\">";
    p += "<label>背景</label><select name=\"bg\">";
    static const char* bgNames[] = {"黑色", "抖动", "平滑", "花朵"};
    for (int i = 0; i < 4; ++i) {
        char tmp[64];
        snprintf(tmp, sizeof(tmp), "<option value=\"%d\"%s>%s</option>", i,
                 i == (int)s.backgroundStyle ? " selected" : "", bgNames[i]);
        p += tmp;
    }
    p += "</select>";
    p += "<label>背景渐变色</label><input type=\"color\" name=\"bgc\" value=\"#";
    {
        // RGB565 -> #RRGGBB for the colour picker.
        char hex[8];
        snprintf(hex, sizeof(hex), "%02X%02X%02X",
                 ((s.backgroundGradientColor >> 11) & 0x1F) * 255 / 31,
                 ((s.backgroundGradientColor >> 5) & 0x3F) * 255 / 63,
                 (s.backgroundGradientColor & 0x1F) * 255 / 31);
        p += hex;
    }
    p += "\">";
    p += "<label><input type=\"checkbox\" name=\"rain\" value=\"1\" style=\"width:auto\"";
    if (s.backgroundRainbowEnabled) p += " checked";
    p += "> 彩虹渐变</label>";
    p += "<label><input type=\"checkbox\" name=\"sky\" value=\"1\" style=\"width:auto\"";
    if (s.autoSkyEnabled) p += " checked";
    p += "> 自动天空 (按时间变色)</label>";
    p += "<label><input type=\"checkbox\" name=\"flip\" value=\"1\" style=\"width:auto\"";
    if (s.displayFlip180) p += " checked";
    p += "> 旋转 180°</label>";
    p += "<button type=\"submit\">保存</button></form>";
    p += "<form method=\"GET\" action=\"/feed\"><button type=\"submit\">喂食</button></form>";
    p += "<form method=\"GET\" action=\"/cycle-bg\"><button type=\"submit\">切换背景</button></form>";
    p += "<p>鱼缸 WiFi: Aquarium-C6 · 密码 aquarium123 · 192.168.4.1</p>";
    p += "</body></html>";
    return p;
}

void redirectSaved(httpd_req_t* req) {
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/?saved=1");
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, "", 0);
}

// Form-body helpers: each field is applied only if present (sketch hasArg).
bool hasArg(const char* body, const char* key) {
    char val[16];
    return httpd_query_key_value(body, key, val, sizeof(val)) == ESP_OK;
}

int argInt(const char* body, const char* key, int fallback) {
    char val[16];
    if (httpd_query_key_value(body, key, val, sizeof(val)) != ESP_OK) return fallback;
    return atoi(val);
}

// Parse a "#RRGGBB" / "RRGGBB" colour-picker value into RGB565.
bool argColor(const char* body, const char* key, uint16_t& out) {
    char val[16];
    if (httpd_query_key_value(body, key, val, sizeof(val)) != ESP_OK) return false;
    const char* hex = val[0] == '#' ? val + 1 : val;
    if (strlen(hex) != 6) return false;
    auto hexDigit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    int d0 = hexDigit(hex[0]), d1 = hexDigit(hex[1]), d2 = hexDigit(hex[2]);
    int d3 = hexDigit(hex[3]), d4 = hexDigit(hex[4]), d5 = hexDigit(hex[5]);
    if (d0 < 0 || d1 < 0 || d2 < 0 || d3 < 0 || d4 < 0 || d5 < 0) return false;
    out = rgb565From888((uint8_t)(d0 * 16 + d1), (uint8_t)(d2 * 16 + d3),
                        (uint8_t)(d4 * 16 + d5));
    return true;
}

void applySave(const char* body) {
    Settings& s = g_settings;
    if (hasArg(body, "fish"))
        s.fishTargetCount = clampInt(argInt(body, "fish", s.fishTargetCount), 0, 48);
    if (hasArg(body, "bubbles"))
        s.bubbleTargetCount = clampInt(argInt(body, "bubbles", s.bubbleTargetCount), 0, 50);
    if (hasArg(body, "oct"))
        s.octopusFrequency = nearestOption(argInt(body, "oct", s.octopusFrequency), kOctopusOptions, 6);
    if (hasArg(body, "sea"))
        s.seahorseFrequency = nearestOption(argInt(body, "sea", s.seahorseFrequency), kOctopusOptions, 6);
    if (hasArg(body, "snail"))
        s.snailFrequency = nearestOption(argInt(body, "snail", s.snailFrequency), kCreatureOptions, 7);
    if (hasArg(body, "jelly"))
        s.jellyfishFrequency =
            nearestOption(argInt(body, "jelly", s.jellyfishFrequency), kCreatureOptions, 7);
    if (hasArg(body, "feed"))
        s.autoFeedFrequency =
            nearestOption(argInt(body, "feed", s.autoFeedFrequency), kCreatureOptions, 7);
    if (hasArg(body, "brite"))
        s.lcdBacklightBrightness =
            clampInt(argInt(body, "brite", s.lcdBacklightBrightness), 10, 100);
    if (hasArg(body, "bg")) {
        uint8_t newBg = normalizeBackgroundStyle((uint8_t)argInt(body, "bg", s.backgroundStyle));
        if (newBg != s.backgroundStyle) {
            s.backgroundStyle = newBg;
            // Sketch also calls invalidateBackgroundGradientCache(); no such
            // API exists in aquarium.h, so the engine must pick the change up
            // itself (see report).
        }
    }
    // Rainbow / Auto Sky toggles (sketch setBackgroundRainbowEnabled /
    // setAutoSkyEnabled: the two are mutually exclusive; Auto Sky needs a
    // gradient style). The engine services pick the change up next frame
    // and the gradient cache rebuilds when the top colour changes.
    bool rain = hasArg(body, "rain");
    if (rain != s.backgroundRainbowEnabled) {
        s.backgroundRainbowEnabled = rain;
        if (rain) s.autoSkyEnabled = false;
    }
    bool sky = hasArg(body, "sky");
    if (sky != s.autoSkyEnabled) {
        s.autoSkyEnabled = sky;
        if (sky) {
            s.backgroundRainbowEnabled = false;
            if (s.backgroundStyle != 1 && s.backgroundStyle != 2) s.backgroundStyle = 1;
        }
    }
    // Gradient colour (sketch setBackgroundGradientColor: a new colour
    // turns rainbow and Auto Sky off). Only acts when the colour actually
    // changed, so an unchanged picker value does not clear the toggles.
    uint16_t newColor = 0;
    if (argColor(body, "bgc", newColor) && newColor != s.backgroundGradientColor) {
        s.backgroundGradientColor = newColor;
        s.backgroundRainbowEnabled = false;
        s.autoSkyEnabled = false;
    }
    // Checkbox semantics: unchecked sends nothing, so saving unchecked turns
    // flip OFF. Takes effect immediately.
    bool flip = hasArg(body, "flip");
    if (flip != s.displayFlip180) {
        s.displayFlip180 = flip;
        aquarium_set_display_flip(flip);
        display_set_flip(flip);
    }
    int newHour = s.clockHour;
    int newMinute = s.clockMinute;
    if (hasArg(body, "clkh")) newHour = clampInt(argInt(body, "clkh", newHour), 0, 23);
    if (hasArg(body, "clkm")) newMinute = clampInt(argInt(body, "clkm", newMinute), 0, 59);
    if (newHour != s.clockHour || newMinute != s.clockMinute) {
        s.clockHour = newHour;
        s.clockMinute = newMinute;
        g_clkHour = newHour;
        g_clkMin = newMinute;
        aquarium_reset_clock_tick();
    }
    // Like the sketch, no applyFishPopulation()/applyBubblePopulation()/
    // applyLcdBacklight() here: more fish/bubbles only take effect at the
    // next boot; brightness lands within ~1 s via the light schedule.
    settings_mark_dirty();
}

esp_err_t handleRoot(httpd_req_t* req) {
    char query[64] = {0};
    bool saved = false;
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char val[8];
        saved = httpd_query_key_value(query, "saved", val, sizeof(val)) == ESP_OK;
    }
    std::string page = buildPage(saved);
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, page.c_str(), page.size());
    return ESP_OK;
}

esp_err_t handleSave(httpd_req_t* req) {
    char body[512] = {0};
    int len = req->content_len;
    if (len > 0) {
        if (len > (int)sizeof(body) - 1) len = sizeof(body) - 1;
        int got = 0;
        while (got < len) {
            int n = httpd_req_recv(req, body + got, len - got);
            if (n <= 0) break;
            got += n;
        }
        body[got] = '\0';
    }
    applySave(body);
    redirectSaved(req);
    return ESP_OK;
}

esp_err_t handleFeed(httpd_req_t* req) {
    aquarium_spawn_flake(SCREEN_W / 2.0f, 8);
    redirectSaved(req);
    return ESP_OK;
}

esp_err_t handleCycleBg(httpd_req_t* req) {
    aquarium_cycle_background_style();
    settings_mark_dirty();
    redirectSaved(req);
    return ESP_OK;
}

// Captive portal: anything unknown redirects to the settings page.
esp_err_t handle404(httpd_req_t* req, httpd_err_code_t err) {
    (void)err;
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, "", 0);
    return ESP_OK;
}

// ---- STA + NTP (sketch serviceWifi / serviceInternetTime) ----
bool staHasIp() {
    if (!s_staNetif) return false;
    esp_netif_ip_info_t ip = {};
    if (esp_netif_get_ip_info(s_staNetif, &ip) != ESP_OK) return false;
    return ip.ip.addr != 0;
}

void beginInternetTimeSync() {
    if (!s_staConnected) return;
    int idx = g_settings.timezoneIndex;
    if (idx < 0 || idx >= kTimezoneCount) idx = 5;  // Central
    setenv("TZ", kTimezones[idx].posix, 1);
    tzset();
    if (!s_ntpStarted) {
        esp_sntp_config_t config =
            ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(3, ESP_SNTP_SERVER_LIST(
                "pool.ntp.org", "time.nist.gov", "time.google.com"));
        if (esp_netif_sntp_init(&config) == ESP_OK) s_ntpStarted = true;
    }
    s_lastNtpAttemptMs = 0;
    s_timeSynced = false;
}

// Sketch syncClockFromSystemTime: copy local time into the clock globals.
// Time is "valid" once SNTP has set it past 2024-01-01 (epoch before that
// means no sync yet); the sketch's 10 ms getLocalTime timeout has no IDF
// equivalent — time()/localtime_r() return immediately.
bool syncClockFromSystemTime() {
    time_t now = time(nullptr);
    if (now < 1704067200) return false;  // 2024-01-01 UTC: not synced yet
    struct tm tmv = {};
    localtime_r(&now, &tmv);
    g_clkYear = tmv.tm_year + 1900;
    g_clkMonth = tmv.tm_mon + 1;
    g_clkDay = tmv.tm_mday;
    g_clkHour = tmv.tm_hour;
    g_clkMin = tmv.tm_min;
    g_clkSec = tmv.tm_sec;
    g_settings.clockYear = g_clkYear;
    g_settings.clockMonth = g_clkMonth;
    g_settings.clockDay = g_clkDay;
    g_settings.clockHour = g_clkHour;
    g_settings.clockMinute = g_clkMin;
    aquarium_reset_clock_tick();
    s_timeSynced = true;
    s_lastNtpSyncMs = nowMs();
    // No settings_mark_dirty(): the clock is not persisted.
    C6_LOG("ntp synced %04d-%02d-%02d %02d:%02d", g_clkYear, g_clkMonth, g_clkDay, g_clkHour,
           g_clkMin);
    return true;
}

void serviceInternetTime(uint32_t now_ms) {
    if (!g_settings.clockUseInternetTime || !s_staConnected) return;
    bool retry = !s_timeSynced &&
                 (s_lastNtpAttemptMs == 0 || now_ms - s_lastNtpAttemptMs >= kNtpRetryMs);
    bool refresh = s_timeSynced && (now_ms - s_lastNtpSyncMs >= kNtpRefreshMs);
    if (!retry && !refresh) return;
    s_lastNtpAttemptMs = now_ms;
    syncClockFromSystemTime();
}

void startStaConnect() {
    wifi_config_t cfg = {};
    strncpy((char*)cfg.sta.ssid, g_settings.wifiSsid, sizeof(cfg.sta.ssid) - 1);
    strncpy((char*)cfg.sta.password, g_settings.wifiPass, sizeof(cfg.sta.password) - 1);
    if (esp_wifi_set_config(WIFI_IF_STA, &cfg) != ESP_OK) return;
    if (esp_wifi_connect() == ESP_OK) {
        s_staConnecting = true;
        s_connectStartMs = nowMs();
        s_lastReconnectMs = s_connectStartMs;
        C6_LOG("wifi connecting %s", g_settings.wifiSsid);
    }
}

}  // namespace

void wifi_portal_start() {
    if (s_portalStarted) return;
    s_portalStarted = true;

    // Idempotent if app_main already did this; errors are ignored.
    esp_netif_init();
    esp_event_loop_create_default();

    esp_netif_t* apNetif = esp_netif_create_default_wifi_ap();
    s_staNetif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&cfg);
    wifi_config_t apCfg = {};
    strncpy((char*)apCfg.ap.ssid, kApSsid, sizeof(apCfg.ap.ssid) - 1);
    apCfg.ap.ssid_len = strlen(kApSsid);
    strncpy((char*)apCfg.ap.password, kApPassword, sizeof(apCfg.ap.password) - 1);
    apCfg.ap.channel = kApChannel;
    apCfg.ap.max_connection = 4;
    apCfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    esp_wifi_set_mode(WIFI_MODE_AP);
    esp_wifi_set_config(WIFI_IF_AP, &apCfg);
    if (apNetif) {
        esp_netif_ip_info_t ipInfo = {};
        IP4_ADDR(&ipInfo.ip, 192, 168, 4, 1);
        IP4_ADDR(&ipInfo.gw, 192, 168, 4, 1);
        IP4_ADDR(&ipInfo.netmask, 255, 255, 255, 0);
        esp_netif_set_ip_info(apNetif, &ipInfo);
    }
    esp_wifi_start();

    xTaskCreate(dnsTask, "aq_dns", 4096, nullptr, 5, nullptr);

    httpd_config_t httpCfg = HTTPD_DEFAULT_CONFIG();
    httpCfg.server_port = 80;
    httpd_handle_t server = nullptr;
    if (httpd_start(&server, &httpCfg) == ESP_OK) {
        httpd_uri_t root = {"/", HTTP_GET, handleRoot, nullptr};
        httpd_uri_t save = {"/save", HTTP_POST, handleSave, nullptr};
        httpd_uri_t feed = {"/feed", HTTP_GET, handleFeed, nullptr};
        httpd_uri_t cycleBg = {"/cycle-bg", HTTP_GET, handleCycleBg, nullptr};
        httpd_register_uri_handler(server, &root);
        httpd_register_uri_handler(server, &save);
        httpd_register_uri_handler(server, &feed);
        httpd_register_uri_handler(server, &cycleBg);
        httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, handle404);
    }
    C6_LOG("web config AP Aquarium-C6 192.168.4.1");
}

void wifi_portal_service() {
    // Nothing to pump: esp_http_server and the DNS task run on their own
    // tasks (the Arduino sketch's handleClient()/processNextRequest() calls
    // have no IDF equivalent). Kept for the loop-order API.
}

void wifi_service(uint32_t now_ms) {
    if (!g_settings.wifiEnabled) return;  // STA dormant; the AP stays up.

    uint32_t interval = s_staConnecting    ? kWifiIntervalActiveMs
                        : s_staConnected  ? (s_timeSynced ? kWifiIntervalSyncedMs
                                                          : kWifiIntervalUnsyncedMs)
                                          : kWifiIntervalIdleMs;
    if (s_lastWifiServiceMs != 0 && now_ms - s_lastWifiServiceMs < interval) return;
    s_lastWifiServiceMs = now_ms;

    // NOTE: switching the radio to STA drops the config AP — the sketch's
    // known hazard, preserved here (port-spec §6.2).
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_ps(WIFI_PS_NONE);

    if (g_settings.wifiSsid[0] == '\0') {
        // Sketch would scan for networks; with no touch UI to pick one there
        // is nothing to connect to, so stay idle.
        if (!s_noSsidLogged) {
            s_noSsidLogged = true;
            C6_LOG("wifi: no saved SSID");
        }
        return;
    }
    s_noSsidLogged = false;

    bool connectedNow = staHasIp();
    if (connectedNow) {
        if (!s_staConnected) {
            s_staConnected = true;
            s_staConnecting = false;
            // Sketch forces internet time on at connect and saves NVS at once.
            g_settings.clockUseInternetTime = true;
            beginInternetTimeSync();
            C6_LOG("wifi connected");
            settings_save();
        }
        serviceInternetTime(now_ms);
        return;
    }

    if (s_staConnected) {
        s_staConnected = false;
        s_timeSynced = false;
        C6_LOG("wifi disconnected");
    }

    if (s_staConnecting) {
        if (now_ms - s_connectStartMs >= kWifiConnectTimeoutMs) {
            s_staConnecting = false;
            esp_wifi_disconnect();
            C6_LOG("wifi connect failed");
        }
        return;
    }

    if (s_lastReconnectMs == 0 || now_ms - s_lastReconnectMs >= kWifiReconnectDelayMs) {
        startStaConnect();
    }
}

bool wifi_sta_connected() { return s_staConnected; }
