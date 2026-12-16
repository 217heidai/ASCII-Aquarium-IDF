// WiFi + web portal: softAP (SSID "Aquarium-" + last 6 hex digits of the
// board's WiFi STA MAC, so each board has a distinct name) at 192.168.4.1 with
// a captive portal (official ESP-IDF dns_server component), the esp_http_server
// settings page, and STA WiFi + NTP when wifiEnabled is set in NVS.
// Port of the sketch's startAquariumWeb / serviceAquariumWeb / serviceWifi /
// serviceInternetTime (port-spec.md §3, §6).
#include "wifi_portal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <string>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"

#include "aquarium.h"
#include "boids.h"
#include "fireworks.h"
#include "christmas.h"
#include "c6_log.h"
#include "coderain.h"
#include "display.h"
#include "dns_server.h"
#include "heartbeat.h"
#include "clock.h"
#include "starfield.h"
#include "molecules.h"
#include "cube.h"
#include "lorenz.h"
#include "settings.h"
#include "weather.h"

namespace {

// AP password is user-set from the portal (g_settings.apPass, NVS key
// "ap_pass"); empty means the AP starts open. The AP SSID is automatic:
// "Aquarium-" + last 6 hex digits of the board's WiFi STA MAC (see
// aquariumApSsid()), so each board has a distinct name.
constexpr uint16_t kApChannel = 1;

// AP SSID, computed once from the board's WiFi STA MAC: "Aquarium-" +
// the MAC's last 3 bytes as uppercase hex (6 digits), e.g. "Aquarium-A1B2C3".
// Distinct per board, no manual setup. Read with esp_read_mac() (the
// canonical STA-MAC API, works before WiFi starts): esp_wifi_get_mac()
// fails before esp_wifi_start(), and esp_efuse_mac_get_default() on the
// C6 returns the EUI-64 form (bytes 3..5 are FF:FE:0A), which produced
// the wrong "Aquarium-FFFE0A" name.
char s_apSsid[16] = "";
const char* aquariumApSsid() {
    if (s_apSsid[0] == '\0') {
        uint8_t mac[6] = {};
        if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
            // MAC unreadable; fall back to the old fixed name so the AP
            // still comes up.
            strncpy(s_apSsid, "Aquarium-C6", sizeof(s_apSsid) - 1);
            return s_apSsid;
        }
        snprintf(s_apSsid, sizeof(s_apSsid), "Aquarium-%02X%02X%02X",
                 mac[3], mac[4], mac[5]);
    }
    return s_apSsid;
}

constexpr uint32_t kWifiConnectTimeoutMs = 18000;
constexpr uint32_t kWifiReconnectDelayMs = 15000;
constexpr uint32_t kNtpRetryMs = 5000;
constexpr uint32_t kNtpRefreshMs = 3600000;
// serviceWifi intervals: active 250 / unsynced 1000 / idle 5000 / synced 10000.
constexpr uint32_t kWifiIntervalActiveMs = 250;
constexpr uint32_t kWifiIntervalUnsyncedMs = 1000;
constexpr uint32_t kWifiIntervalIdleMs = 5000;
constexpr uint32_t kWifiIntervalSyncedMs = 10000;

// Timezone is fixed to China (UTC+8, POSIX "CST-8"): no setting, no
// table. The user is in China and the portal has no timezone field.

const int kOctopusOptions[] = {1, 2, 4, 6, 12, 60};
const int kCreatureOptions[] = {0, 1, 2, 4, 6, 12, 60};

esp_netif_t* s_staNetif = nullptr;
esp_netif_t* s_apNetif = nullptr;
bool s_portalStarted = false;

// STA state (serviceWifi). Volatile: wifi_service() (main loop) and
// applySave() (httpd task) write it, while weather_service() reads it
// every frame and wifi_sta_connected() is called from the fetch task.
// ESP-IDF does not enable LTO here, but the cross-task reads must not be
// hoisted if that ever changes.
volatile bool s_staConnected = false;
bool s_staConnecting = false;
bool s_ntpStarted = false;
bool s_timeSynced = false;
uint32_t s_lastWifiServiceMs = 0;
uint32_t s_connectStartMs = 0;
uint32_t s_lastReconnectMs = 0;
uint32_t s_lastNtpAttemptMs = 0;
uint32_t s_lastNtpSyncMs = 0;
bool s_noSsidLogged = false;
// Deferred reboot after the AP password changes: the NVS save lands at
// ~1.2 s, the reboot fires at +1.5 s so the redirect reaches the browser
// and the new password is persisted first. 0 = no reboot pending.
uint32_t s_apRestartAtMs = 0;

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

// ---- Settings page (same HTML/fields as the sketch) ----
// The page is streamed with httpd_resp_send_chunk instead of being built
// into one std::string: buildPage's 7000-byte reserve threw std::bad_alloc
// (and aborted — C++ exceptions are stubbed) when the heap was low and
// fragmented during portal activity (fix35). Chunking needs no large
// contiguous heap block at all; each piece is a flash literal or a small
// stack buffer.
static esp_err_t sendChunk(httpd_req_t* req, const char* s) {
    // Never send a zero-length chunk: in chunked encoding it is the
    // end-of-response marker, so an empty field (e.g. an unset AP
    // password) would silently truncate the page right there. Skip it;
    // the field just renders empty. The intentional terminator is the
    // direct httpd_resp_send_chunk(req, NULL, 0) at the end of sendPage.
    if (s[0] == '\0') return ESP_OK;
    return httpd_resp_send_chunk(req, s, HTTPD_RESP_USE_STRLEN);
}

void sendOptionList(httpd_req_t* req, const int* options, int count, int current) {
    char tmp[40];
    for (int i = 0; i < count; ++i) {
        snprintf(tmp, sizeof(tmp), "<option value=\"%d\"%s>%d</option>", options[i],
                 options[i] == current ? " selected" : "", options[i]);
        sendChunk(req, tmp);
    }
}

void sendInt(httpd_req_t* req, int v) {
    char tmp[16];
    snprintf(tmp, sizeof(tmp), "%d", v);
    sendChunk(req, tmp);
}

// Forward: defined with the other form-body helpers below sendPage.
void sendEscaped(httpd_req_t* req, const char* s);

void sendPage(httpd_req_t* req, bool saved) {
    const Settings& s = g_settings;
    // Close the connection after each response: the phone browser holds
    // keep-alive connections open (and opens them in parallel), and every
    // open TCP connection pins DMA/heap buffers (TCP + WiFi). Repeated
    // page switches then accumulate open connections and DMA falls from
    // ~11K to ~6K, until DHCP rejoin starves (and httpd eventually fails
    // accept with ENFILE). The portal is low-rate, so closing after each
    // response costs nothing and frees the buffers at once.
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_set_type(req, "text/html");
    sendChunk(req, "<!DOCTYPE html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">");
    sendChunk(req, "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">");
    sendChunk(req, "<title>鱼缸设置</title><style>body{font-family:sans-serif;margin:16px;color:#222;background:#eaf4f4}h1{font-size:20px}table{width:100%;border-collapse:collapse;margin:16px 0;background:#fff}th{background:#0a7;color:#fff;text-align:left;padding:8px}td{padding:8px;border-bottom:1px solid #ddd;vertical-align:middle}td:first-child{width:42%}input,select{font-size:16px;padding:6px;width:100%;box-sizing:border-box}input[type=checkbox]{width:auto}button{font-size:17px;padding:10px 18px;margin:14px 8px 0 0;background:#0a7;border:0;color:#fff;border-radius:6px}.ok{color:#0a7}.note{font-size:14px}</style></head><body>");
    sendChunk(req, "<h1>鱼缸设置</h1>");
    if (saved) sendChunk(req, "<p class=\"ok\">已保存，鱼缸已更新。</p>");
    sendChunk(req, "<form method=\"POST\" action=\"/save\">");
    // Wi-Fi
    sendChunk(req, "<table><tr><th colspan=\"2\">Wi-Fi</th></tr>");
    sendChunk(req, "<tr><td>联网状态</td><td>");
    sendChunk(req, wifi_sta_connected() ? "已连接" : "未连接");
    sendChunk(req, "</td></tr>");
    sendChunk(req, "<tr><td>WiFi 名称</td><td><input type=\"text\" name=\"wssid\" maxlength=\"32\" value=\"");
    sendEscaped(req, s.wifiSsid);
    sendChunk(req, "\"></td></tr>");
    sendChunk(req, "<tr><td>WiFi 密码</td><td><input type=\"password\" name=\"wpass\" maxlength=\"64\" value=\"");
    sendEscaped(req, s.wifiPass);
    sendChunk(req, "\"></td></tr>");
    sendChunk(req, "<tr><td>AP 密码（留空为开放，设置时至少 8 位）</td><td><input type=\"password\" name=\"appass\" maxlength=\"64\" value=\"");
    sendEscaped(req, s.apPass);
    sendChunk(req, "\"></td></tr></table>");
    sendChunk(req, "<p class=\"note\">填好 WiFi 后板子自动连接，配置页不断线。</p>");
    // 天气
    sendChunk(req, "<table><tr><th colspan=\"2\">天气</th></tr>");
    sendChunk(req, "<tr><td>高德天气 key（lbs.amap.com 申请的 Web 服务 key）</td><td><input type=\"text\" name=\"wxkey\" maxlength=\"64\" value=\"");
    sendEscaped(req, s.weatherApiKey);
    sendChunk(req, "\"></td></tr></table>");
    // 鱼缸
    sendChunk(req, "<table><tr><th colspan=\"2\">鱼缸</th></tr>");
    sendChunk(req, "<tr><td>鱼的数量 (0-48)</td><td><input type=\"number\" name=\"fish\" min=\"0\" max=\"48\" value=\"");
    sendInt(req, s.fishTargetCount);
    sendChunk(req, "\"></td></tr>");
    sendChunk(req, "<tr><td>气泡数量 (0-50)</td><td><input type=\"number\" name=\"bubbles\" min=\"0\" max=\"50\" value=\"");
    sendInt(req, s.bubbleTargetCount);
    sendChunk(req, "\"></td></tr>");
    sendChunk(req, "<tr><td>章鱼出现 (每小时几次)</td><td><select name=\"oct\">");
    sendOptionList(req, kOctopusOptions, 6, nearestOption(s.octopusFrequency, kOctopusOptions, 6));
    sendChunk(req, "</select></td></tr>");
    sendChunk(req, "<tr><td>海马出现 (每小时几次)</td><td><select name=\"sea\">");
    sendOptionList(req, kOctopusOptions, 6, nearestOption(s.seahorseFrequency, kOctopusOptions, 6));
    sendChunk(req, "</select></td></tr>");
    sendChunk(req, "<tr><td>蜗牛出现 (每小时几次，0=关闭)</td><td><select name=\"snail\">");
    sendOptionList(req, kCreatureOptions, 7, nearestOption(s.snailFrequency, kCreatureOptions, 7));
    sendChunk(req, "</select></td></tr>");
    sendChunk(req, "<tr><td>水母出现 (每小时几次，0=关闭)</td><td><select name=\"jelly\">");
    sendOptionList(req, kCreatureOptions, 7, nearestOption(s.jellyfishFrequency, kCreatureOptions, 7));
    sendChunk(req, "</select></td></tr>");
    sendChunk(req, "<tr><td>自动喂食 (每小时几次，0=关闭)</td><td><select name=\"feed\">");
    sendOptionList(req, kCreatureOptions, 7, nearestOption(s.autoFeedFrequency, kCreatureOptions, 7));
    sendChunk(req, "</select></td></tr>");
    sendChunk(req, "<tr><td>屏幕亮度 (10-100%)</td><td><input type=\"number\" name=\"brite\" min=\"10\" max=\"100\" value=\"");
    sendInt(req, s.lcdBacklightBrightness);
    sendChunk(req, "\"></td></tr>");
    sendChunk(req, "<tr><td>背景</td><td><select name=\"bg\">");
    static const char* bgNames[] = {"黑色", "抖动", "平滑", "花朵"};
    for (int i = 0; i < 4; ++i) {
        char tmp[64];
        snprintf(tmp, sizeof(tmp), "<option value=\"%d\"%s>%s</option>", i,
                 i == (int)s.backgroundStyle ? " selected" : "", bgNames[i]);
        sendChunk(req, tmp);
    }
    sendChunk(req, "</select></td></tr>");
    sendChunk(req, "<tr><td>背景渐变色</td><td><input type=\"color\" name=\"bgc\" value=\"#");
    {
        // RGB565 -> #RRGGBB for the colour picker.
        char hex[8];
        snprintf(hex, sizeof(hex), "%02X%02X%02X",
                 ((s.backgroundGradientColor >> 11) & 0x1F) * 255 / 31,
                 ((s.backgroundGradientColor >> 5) & 0x3F) * 255 / 63,
                 (s.backgroundGradientColor & 0x1F) * 255 / 31);
        sendChunk(req, hex);
    }
    sendChunk(req, "\"></td></tr>");
    sendChunk(req, "<tr><td>彩虹渐变</td><td><input type=\"checkbox\" name=\"rain\" value=\"1\"");
    if (s.backgroundRainbowEnabled) sendChunk(req, " checked");
    sendChunk(req, "></td></tr>");
    sendChunk(req, "<tr><td>自动天空 (按时间变色)</td><td><input type=\"checkbox\" name=\"sky\" value=\"1\"");
    if (s.autoSkyEnabled) sendChunk(req, " checked");
    sendChunk(req, "></td></tr>");
    // 喂食/切换背景是鱼缸页面的功能，放在鱼缸表里；用 <a> 链接 +
    // type="button"（和切页按钮一样），点它只跳转，不会提交保存表单。
    sendChunk(req, "<tr><td>操作</td><td>");
    sendChunk(req, "<a href=\"/feed\"><button type=\"button\">喂食</button></a> ");
    sendChunk(req, "<a href=\"/cycle-bg\"><button type=\"button\">切换背景</button></a>");
    sendChunk(req, "</td></tr></table>");
    // 设备页面表放在保存表单里：旋转/镜像是页面级显示设置，随保存提交；
    // 切页按钮是 type="button" + onclick="pg()"，异步 fetch 切页，既不跳转
    // 也不提交保存表单（见下面的英文注释与页尾脚本）。
    sendChunk(req, "<table><tr><th colspan=\"2\">设备页面</th></tr><tr><td>切换显示</td><td>");
    // Async page switch: <a href> + 303 redirect makes the browser reload
    // this whole ~50-chunk page on every click (two connections, each with
    // its own httpd task stack + lwIP PCB in DMA-capable RAM). fetch() keeps
    // the page loaded, so a switch costs exactly one short request.
    sendChunk(req, "<button type=\"button\" onclick=\"pg('aquarium')\">鱼缸</button> ");
    sendChunk(req, "<button type=\"button\" onclick=\"pg('weather')\">天气</button> ");
    sendChunk(req, "<button type=\"button\" onclick=\"pg('coderain')\">代码雨</button> ");
    sendChunk(req, "<button type=\"button\" onclick=\"pg('clock')\">时钟</button> ");
    sendChunk(req, "<button type=\"button\" onclick=\"pg('starfield')\">星空</button> ");
    sendChunk(req, "<button type=\"button\" onclick=\"pg('molecules')\">分子</button> ");
    sendChunk(req, "<button type=\"button\" onclick=\"pg('cube')\">立方体</button> ");
    sendChunk(req, "<button type=\"button\" onclick=\"pg('heart')\">爱心</button> ");
    sendChunk(req, "<button type=\"button\" onclick=\"pg('lorenz')\">Lorenz</button> ");
    sendChunk(req, "<button type=\"button\" onclick=\"pg('boids')\">Boids</button> ");
    sendChunk(req, "<button type=\"button\" onclick=\"pg('fireworks')\">烟花</button> ");
    sendChunk(req, "<button type=\"button\" onclick=\"pg('christmas')\">圣诞树</button>");
    sendChunk(req, "</td></tr>");
    sendChunk(req, "<tr><td>旋转 180°</td><td><input type=\"checkbox\" name=\"flip\" value=\"1\"");
    if (s.displayFlip180) sendChunk(req, " checked");
    sendChunk(req, "></td></tr>");
    sendChunk(req, "<tr><td>左右镜像（分光玻璃）</td><td><input type=\"checkbox\" name=\"mirror\" value=\"1\"");
    if (s.displayMirrorX) sendChunk(req, " checked");
    sendChunk(req, "></td></tr></table>");
    sendChunk(req, "<button type=\"submit\">保存</button></form>");
    sendChunk(req, "<p>鱼缸 WiFi: ");
    sendEscaped(req, aquariumApSsid());
    sendChunk(req, " · AP 密码：");
    sendChunk(req, s.apPass[0] != '\0' ? "已设置" : "开放");
    sendChunk(req, " · 192.168.4.1</p>");
    // Give the async switch visible feedback: the old 303 reload at least
    // showed a page refresh, so a silent fetch() with no response looked
    // like a dead button when the request failed.
    sendChunk(req, "<span id=\"pgs\" class=\"note\"></span>");
    sendChunk(req, "<script>function pg(p){fetch('/page?p='+p).then(function(r)"
                   "{msg(r.ok?'已切换':'切换失败')},function(){msg('切换失败')})}"
                   "function msg(t){var e=document.getElementById('pgs');"
                   "e.textContent=t;setTimeout(function(){e.textContent=''},1500)}</script>");
    sendChunk(req, "</body></html>");
    // End of chunked response.
    httpd_resp_send_chunk(req, NULL, 0);
}

void redirectSaved(httpd_req_t* req) {
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/?saved=1");
    httpd_resp_set_hdr(req, "Connection", "close");  // see sendPage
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

// Copy a string form value into buf (NUL-terminated, truncated to fit).
// Returns true when the key was present.
bool argStr(const char* body, const char* key, char* buf, size_t bufSize) {
    // httpd_query_key_value URL-decodes into the buffer; give it room.
    char* tmp = (char*)malloc(bufSize);
    if (!tmp) return false;
    bool ok = httpd_query_key_value(body, key, tmp, bufSize) == ESP_OK;
    if (ok) {
        strncpy(buf, tmp, bufSize - 1);
        buf[bufSize - 1] = '\0';
    }
    free(tmp);
    return ok;
}

// HTML-escape a value for an input's value="..." attribute.
void sendEscaped(httpd_req_t* req, const char* s) {
    // Escape into a stack buffer (max field 64 chars, each char at most
    // 5 out: &amp;), then send as one chunk. No heap allocation.
    char buf[384];
    size_t n = 0;
    for (const char* p = s; *p && n + 5 < sizeof(buf); ++p) {
        const char* rep = nullptr;
        switch (*p) {
            case '&': rep = "&amp;"; break;
            case '"': rep = "&quot;"; break;
            case '<': rep = "&lt;"; break;
            case '>': rep = "&gt;"; break;
            default: buf[n++] = *p; continue;
        }
        size_t rlen = strlen(rep);
        if (n + rlen >= sizeof(buf)) break;
        memcpy(buf + n, rep, rlen);
        n += rlen;
    }
    buf[n] = '\0';
    sendChunk(req, buf);
}

// httpd_query_key_value does not URL-decode, so the colour picker's '#'
// arrives as %23 and "#RRGGBB" would be "%23RRGGBB" (9 chars), failing
// the length check below — the gradient colour could never be set from
// the portal. Decode %XX in place first. (The other fields are plain
// ASCII and never need it.)
static void urlDecodeInPlace(char* s) {
    char* w = s;
    for (char* r = s; *r; ++r) {
        if (*r == '%' && r[1] && r[2]) {
            auto hexVal = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int hi = hexVal(r[1]), lo = hexVal(r[2]);
            if (hi >= 0 && lo >= 0) {
                *w++ = (char)(hi * 16 + lo);
                r += 2;
                continue;
            }
        }
        *w++ = *r;
    }
    *w = '\0';
}

// Parse a "#RRGGBB" / "RRGGBB" colour-picker value into RGB565.
bool argColor(const char* body, const char* key, uint16_t& out) {
    char val[16];
    if (httpd_query_key_value(body, key, val, sizeof(val)) != ESP_OK) return false;
    urlDecodeInPlace(val);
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
    // Mirror X: same checkbox semantics. Panel-level, so it mirrors every
    // page (aquarium, weather, code rain). Takes effect immediately.
    bool mirror = hasArg(body, "mirror");
    if (mirror != s.displayMirrorX) {
        s.displayMirrorX = mirror;
        display_set_mirror_x(mirror);
    }
    // Clock: no manual time fields on the portal any more — NTP sets
    // g_settings.clockHour/clockMinute via syncClockFromSystemTime().
    // WiFi + weather credentials. SSID presence is the STA switch: a saved
    // SSID turns STA on, clearing it turns STA off. A changed SSID/password
    // drops the current connection so wifi_service reconnects with the new
    // credentials (the AP stays up throughout).
    char oldSsid[sizeof(s.wifiSsid)];
    char oldPass[sizeof(s.wifiPass)];
    strlcpy(oldSsid, s.wifiSsid, sizeof(oldSsid));
    strlcpy(oldPass, s.wifiPass, sizeof(oldPass));
    argStr(body, "wssid", s.wifiSsid, sizeof(s.wifiSsid));
    argStr(body, "wpass", s.wifiPass, sizeof(s.wifiPass));
    argStr(body, "wxkey", s.weatherApiKey, sizeof(s.weatherApiKey));
    // No wxcity on the portal any more: the adcode is always auto-detected
    // from IP (weather.cpp), so there is nothing to configure here.
    // AP password: empty = open AP. WPA2 needs 8..63 chars, so a 1-7 char
    // submission is invalid — keep the previous password instead.
    char oldApPass[sizeof(s.apPass)];
    strlcpy(oldApPass, s.apPass, sizeof(oldApPass));
    if (argStr(body, "appass", s.apPass, sizeof(s.apPass)) && s.apPass[0] != '\0' &&
        strlen(s.apPass) < 8) {
        snprintf(s.apPass, sizeof(s.apPass), "%s", oldApPass);
    }
    if (strcmp(oldApPass, s.apPass) != 0) {
        // The new password only takes effect at AP start, so reboot
        // (deferred: the save redirect must reach the browser first).
        s_apRestartAtMs = nowMs() + 1500;
    }
    s.wifiEnabled = (s.wifiSsid[0] != '\0');
    // STA follows the saved SSID: AP-only when it is empty, AP+STA once
    // it is set. The AP stays up across the switch.
    {
        wifi_mode_t wantMode =
            (s.wifiSsid[0] != '\0') ? WIFI_MODE_APSTA : WIFI_MODE_AP;
        wifi_mode_t curMode = WIFI_MODE_NULL;
        if (esp_wifi_get_mode(&curMode) == ESP_OK && curMode != wantMode) {
            esp_wifi_set_mode(wantMode);
        }
    }
    if (strcmp(oldSsid, s.wifiSsid) != 0 || strcmp(oldPass, s.wifiPass) != 0) {
        s_staConnected = false;
        s_staConnecting = false;
        s_timeSynced = false;
        esp_wifi_disconnect();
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
    sendPage(req, saved);
    return ESP_OK;
}

esp_err_t handleSave(httpd_req_t* req) {
    char body[1024] = {0};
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

// Current page, derived from the live flags rather than a cached name, so
// BOOT-button cycling and the web API stay in sync. Used by /status below.
static const char* currentPageName() {
    if (weather_is_active()) return "weather";
    if (coderain_is_active()) return "coderain";
    if (clock_is_active()) return "clock";
    if (starfield_is_active()) return "starfield";
    if (molecules_is_active()) return "molecules";
    if (cube_is_active()) return "cube";
    if (heartbeat_is_active()) return "heart";
    if (lorenz_is_active()) return "lorenz";
    if (boids_is_active()) return "boids";
    if (fireworks_is_active()) return "fireworks";
    if (christmas_is_active()) return "christmas";
    return "aquarium";
}

// Switch the device's displayed page from the web portal (BOOT short-press
// cycles the same pages). Turns every page off, then turns on the named
// one; "aquarium" means all off (the aquarium is the default page). The
// set_active/toggle calls run under the LVGL lock: fireworks and christmas
// free their page state here, while their _step uses it under the same lock
// in the main loop. The lock is recursive, so weather_toggle's own lock is
// fine. Both _step functions retry the allocation every frame, which makes a
// short LPRAM shortage self-healing.
void setDevicePage(const char* name) {
    bool weather = strcmp(name, "weather") == 0;
    lvgl_port_lock(0);
    if (weather_is_active() != weather) weather_toggle();
    coderain_set_active(strcmp(name, "coderain") == 0);
    clock_set_active(strcmp(name, "clock") == 0);
    starfield_set_active(strcmp(name, "starfield") == 0);
    molecules_set_active(strcmp(name, "molecules") == 0);
    cube_set_active(strcmp(name, "cube") == 0);
    heartbeat_set_active(strcmp(name, "heart") == 0);
    lorenz_set_active(strcmp(name, "lorenz") == 0);
    boids_set_active(strcmp(name, "boids") == 0);
    fireworks_set_active(strcmp(name, "fireworks") == 0);
    christmas_set_active(strcmp(name, "christmas") == 0);
    lvgl_port_unlock();
    C6_LOG("web page -> %s", name);
}

esp_err_t handlePage(httpd_req_t* req) {
    char query[32] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char val[16] = {0};
        if (httpd_query_key_value(query, "p", val, sizeof(val)) == ESP_OK) {
            setDevicePage(val);
        }
    }
    // 204, not 303 + full page reload: the buttons use fetch(), so a
    // switch must not trigger a second connection and the ~50-chunk HTML
    // stream. Each connection costs a 4 KB httpd task stack + lwIP TCP
    // PCB/send window in DMA-capable RAM; with TCP_MSL=60 s those blocks
    // churn under repeated switching and fragment the DMA heap until
    // the ~1.7 KB contiguous WiFi rx buffer can no longer be allocated
    // (AP auth/DHCP fails with "wifi:mem fail").
    httpd_resp_set_status(req, "204 No Content");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_send(req, "", 0);
    return ESP_OK;
}

// Read-only diagnostics for the automated test suite. No persistent state:
// on the C6 the default heap is DMA-capable, so even a small static buffer
// would permanently cost the AP its association memory.
esp_err_t handleStatus(httpd_req_t* req) {
    wifi_sta_list_t stas = {};
    int staCount = esp_wifi_ap_get_sta_list(&stas) == ESP_OK ? (int)stas.num : -1;
    char buf[256];
    int len = snprintf(buf, sizeof(buf),
        "{\"page\":\"%s\",\"uptime_ms\":%u,\"sta_connected\":%s,"
        "\"dma_free\":%u,\"dma_largest\":%u,"
        "\"rtcram_free\":%u,"
        "\"default_free\":%u,\"default_largest\":%u,\"ap_stations\":%d}\n",
        currentPageName(), (unsigned)nowMs(),
        wifi_sta_connected() ? "true" : "false",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_RTCRAM),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_DEFAULT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT),
        staCount);
    // Close after each response, like sendPage: an idle keep-alive socket
    // pins DMA buffers that AP auth/DHCP needs.
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, buf, len);
    return ESP_OK;
}

// Read-only heap-fragmentation diagnostics. free_blocks / allocated_blocks
// show how many holes the allocator has, which dma_largest alone cannot:
// AP auth needs a contiguous ~1.7 KB DMA block even when plenty of total
// free bytes remain. No persistent state, same Connection: close rule.
// Bounded append for the /heap JSON. Checking vsnprintf's return before it
// reaches len means cap - len can never underflow into a huge size (and a
// negative return can never wrap into a giant size_t). Returns false when
// the buffer is full or formatting fails.
static bool appendf(char* buf, size_t cap, size_t& len, const char* fmt, ...) {
    if (len >= cap) return false;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + len, cap - len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - len) return false;
    len += (size_t)n;
    return true;
}

static bool appendHeapInfo(char* buf, size_t cap, size_t& len, const char* name,
                           uint32_t caps) {
    multi_heap_info_t info = {};
    heap_caps_get_info(&info, caps);
    return appendf(buf, cap, len,
        "\"%s\":{\"free\":%u,\"allocated\":%u,\"largest\":%u,\"min_free\":%u,"
        "\"alloc_blocks\":%u,\"free_blocks\":%u,\"total_blocks\":%u},",
        name, (unsigned)info.total_free_bytes, (unsigned)info.total_allocated_bytes,
        (unsigned)info.largest_free_block,
        (unsigned)heap_caps_get_minimum_free_size(caps),
        (unsigned)info.allocated_blocks, (unsigned)info.free_blocks,
        (unsigned)info.total_blocks);
}

esp_err_t handleHeap(httpd_req_t* req) {
    char buf[768];
    size_t len = 0;
    bool ok = appendf(buf, sizeof(buf), len, "{\"uptime_ms\":%u,", (unsigned)nowMs());
    ok = appendHeapInfo(buf, sizeof(buf), len, "dma", MALLOC_CAP_DMA) && ok;
    ok = appendHeapInfo(buf, sizeof(buf), len, "default", MALLOC_CAP_DEFAULT) && ok;
    ok = appendHeapInfo(buf, sizeof(buf), len, "rtcram", MALLOC_CAP_RTCRAM) && ok;
    ok = appendf(buf, sizeof(buf), len, "\"page\":\"%s\"}\n", currentPageName()) && ok;
    if (!ok) {
        // Never send a half-written JSON if the format ever grows past 768 B.
        len = (size_t)snprintf(buf, sizeof(buf), "{}\n");
    }
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, buf, len);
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
// Official example's handler: 303 + a body (iOS requires content in the
// response to detect a captive portal, a bare redirect is not enough).
esp_err_t handle404(httpd_req_t* req, httpd_err_code_t err) {
    (void)err;
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_set_hdr(req, "Connection", "close");  // see sendPage
    httpd_resp_send(req, "Redirect to the captive portal", HTTPD_RESP_USE_STRLEN);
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
    // Fixed to China (UTC+8): no timezone setting, no table.
    setenv("TZ", "CST-8", 1);
    tzset();
    if (!s_ntpStarted) {
        esp_sntp_config_t config =
            ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(3, ESP_SNTP_SERVER_LIST(
                "ntp.aliyun.com", "pool.ntp.org", "time.google.com"));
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
    // STA netif is created at boot in wifi_portal_start() (before
    // esp_wifi_init), the standard ESP-IDF order. It must NOT be
    // created here: creating it after esp_wifi_start() leaves the
    // driver-netif binding incomplete, so the STA DHCP client fails
    // to start ("dhcp client start failed") and the board panics
    // (instruction access fault, PC=0) right after STA connects.
    // (The old "lazy" creation was based on the disproven idea that
    // the STA netif broke AP DHCP; the STA-off test proved it did
    // not — the weather task was the AP DHCP culprit.)
    if (!s_staNetif) return;
    wifi_config_t cfg = {};
    strlcpy((char*)cfg.sta.ssid, g_settings.wifiSsid, sizeof(cfg.sta.ssid));
    strlcpy((char*)cfg.sta.password, g_settings.wifiPass, sizeof(cfg.sta.password));
    if (esp_wifi_set_config(WIFI_IF_STA, &cfg) != ESP_OK) return;
    if (esp_wifi_connect() == ESP_OK) {
        s_staConnecting = true;
        s_connectStartMs = nowMs();
        s_lastReconnectMs = s_connectStartMs;
        C6_LOG("wifi connecting %s", g_settings.wifiSsid);
    }
}

// DHCP rejoin (2026-12-11): fix30 restarted the DHCP server on
// AP_STADISCONNECTED to clear a stale lease, but the 16:05 test proved
// it does not help — stop=0 start=0 (both ESP_OK) yet the rejoining
// phone still got no IP, three times in a row. Worse, the restart clears
// a still-valid lease: the phone rejoins within the 120 s lease and
// REQUESTs its old IP, which the restarted server can no longer ACK, so
// it waits ~18 s and leaves. Reverted in fix39: keep the lease, let the
// server ACK the REQUEST. Only the AP netif is touched; STA is unaffected.
void onWifiEvent(void* /*arg*/, esp_event_base_t base, int32_t id, void* data) {
    if (base != WIFI_EVENT || id != WIFI_EVENT_AP_STADISCONNECTED) return;
    auto* e = static_cast<wifi_event_ap_stadisconnected_t*>(data);
    C6_LOG("ap station left %02x:%02x:%02x:%02x:%02x:%02x reason=%u (dma=%u)",
           e->mac[0], e->mac[1], e->mac[2], e->mac[3], e->mac[4], e->mac[5],
           e->reason, heap_caps_get_free_size(MALLOC_CAP_DMA));
}

}  // namespace

void wifi_portal_start() {
    if (s_portalStarted) return;
    s_portalStarted = true;

    // Idempotent if app_main already did this; errors are ignored.
    esp_netif_init();
    esp_event_loop_create_default();

    esp_netif_t* apNetif = esp_netif_create_default_wifi_ap();
    s_apNetif = apNetif;
    // Create the STA netif here too, before esp_wifi_init() — the
    // standard ESP-IDF order. The old "lazy" creation in
    // startStaConnect() (after esp_wifi_start()) left the driver-netif
    // binding incomplete: STA connected, then "dhcp client start
    // failed", then a panic (instruction access fault, PC=0).
    // The STA netif does NOT break AP DHCP (the STA-off test on
    // 2026-12-09 proved that; the weather task was the culprit), so
    // there is no reason to defer it. It stays idle until a home SSID
    // is configured; the WiFi mode (AP vs APSTA) is set below.
    s_staNetif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    // fix27: shrink WiFi's DMA footprint so the AP can complete
    // association ("m f auth" = driver couldn't allocate a mgmt TX
    // buffer) and DHCP. The 115 KB canvas sits in DMA-capable RAM
    // despite MALLOC_CAP_8BIT (on C6 the regions overlap), leaving
    // only ~4.5 KB DMA after display init in fix26. Defaults keep
    // 10 static RX bufs (17 KB) + 32 mgmt short bufs; this device
    // is a light STA (weather/NTP) + a brief config AP, so 6 static
    // RX + 16 mgmt short + 16 dynamic RX/TX is ample. Static RX is
    // the upfront cost (dynamic bufs allocate on demand); the caps
    // only bound peak use. If WiFi ever drops frames under load,
    // raise these back toward defaults first.
    cfg.static_rx_buf_num = 6;
    cfg.mgmt_sbuf_num = 16;
    cfg.dynamic_rx_buf_num = 16;
    cfg.dynamic_tx_buf_num = 16;
    // Diagnostic: free DMA heap here decides whether WiFi can allocate
    // a management-frame TX buffer for the auth response ("m f auth"
    // with no join = starved). The 115 KB canvas already took its share at
    // display init; per-page state lives in RTCRAM, so this reading is the
    // real headroom the AP has to work with.
    C6_LOG("heap before wifi: dma=%u largest=%u default=%u",
           heap_caps_get_free_size(MALLOC_CAP_DMA),
           heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
           heap_caps_get_free_size(MALLOC_CAP_DEFAULT));
    esp_wifi_init(&cfg);
    // DHCP rejoin fix: restart the DHCP server when a station leaves so
    // a rejoin gets a fresh offer (see onWifiEvent).
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STADISCONNECTED, onWifiEvent, nullptr);
    wifi_config_t apCfg = {};
    strncpy((char*)apCfg.ap.ssid, aquariumApSsid(), sizeof(apCfg.ap.ssid) - 1);
    apCfg.ap.ssid_len = strlen(aquariumApSsid());
    if (g_settings.apPass[0] != '\0') {
        strlcpy((char*)apCfg.ap.password, g_settings.apPass, sizeof(apCfg.ap.password));
        apCfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        // No AP password set yet: start open so the phone can connect on
        // first use and set one from the portal.
        apCfg.ap.authmode = WIFI_AUTH_OPEN;
    }
    apCfg.ap.channel = kApChannel;
    apCfg.ap.max_connection = 4;
    // AP-only when no home WiFi is configured. AP+STA with an idle STA
    // breaks the softAP on this chip: the phone's auth frames arrive but
    // the AP never completes association (repeated "m f auth", no join).
    // The Arduino never runs AP+STA either (WIFI_AP for the portal,
    // WIFI_STA only when connecting). Switch to AP+STA only once a home
    // SSID is saved, when weather/NTP need the STA (see applySave).
    // No esp_wifi_set_protocol override: the Arduino works with the
    // default protocol, and forcing 11n-only coincided with the phone
    // not associating at all.
    esp_wifi_set_mode(g_settings.wifiSsid[0] != '\0' ? WIFI_MODE_APSTA : WIFI_MODE_AP);
    esp_wifi_set_config(WIFI_IF_AP, &apCfg);
    if (apNetif) {
        esp_netif_ip_info_t ipInfo = {};
        IP4_ADDR(&ipInfo.ip, 192, 168, 4, 1);
        IP4_ADDR(&ipInfo.gw, 192, 168, 4, 1);
        IP4_ADDR(&ipInfo.netmask, 255, 255, 255, 0);
        esp_netif_set_ip_info(apNetif, &ipInfo);
    }
    esp_wifi_start();

    // Power save off: the board must stay awake for the portal, NTP and
    // the weather fetch. Set once here, not in wifi_service(): re-applying
    // it on every 10 s service tick made the driver log
    // "wifi:Set ps type: 0, coexist: 0" every 10 s. The setting persists
    // for the session (WiFi is never stopped, only disconnected/reconnected).
    esp_wifi_set_ps(WIFI_PS_NONE);

    // Captive-portal probe traffic yields lots of invalid requests; keep
    // the httpd logs quiet like the official example does.
    esp_log_level_set("httpd_uri", ESP_LOG_ERROR);
    esp_log_level_set("httpd_txrx", ESP_LOG_ERROR);
    esp_log_level_set("httpd_parse", ESP_LOG_ERROR);
    esp_log_level_set("example_dns_redirect_server", ESP_LOG_WARN);

    httpd_config_t httpCfg = HTTPD_DEFAULT_CONFIG();
    httpCfg.server_port = 80;
    // 7 is the max here: LWIP_MAX_SOCKETS is 10 and the HTTP server uses
    // 3 internally, so 13 (the official example's value) fails to start.
    httpCfg.max_open_sockets = 7;
    httpCfg.lru_purge_enable = true;
    httpd_handle_t server = nullptr;
    if (httpd_start(&server, &httpCfg) == ESP_OK) {
        httpd_uri_t root = {"/", HTTP_GET, handleRoot, nullptr};
        httpd_uri_t save = {"/save", HTTP_POST, handleSave, nullptr};
        httpd_uri_t feed = {"/feed", HTTP_GET, handleFeed, nullptr};
        httpd_uri_t cycleBg = {"/cycle-bg", HTTP_GET, handleCycleBg, nullptr};
        httpd_uri_t page = {"/page", HTTP_GET, handlePage, nullptr};
        httpd_uri_t status = {"/status", HTTP_GET, handleStatus, nullptr};
        httpd_uri_t heap = {"/heap", HTTP_GET, handleHeap, nullptr};
        httpd_register_uri_handler(server, &root);
        httpd_register_uri_handler(server, &save);
        httpd_register_uri_handler(server, &feed);
        httpd_register_uri_handler(server, &cycleBg);
        httpd_register_uri_handler(server, &page);
        httpd_register_uri_handler(server, &status);
        httpd_register_uri_handler(server, &heap);
        httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, handle404);
    }

    // Captive portal DNS: official ESP-IDF dns_server component (replaces
    // the custom dnsTask). Answers all A queries with the softAP IP.
    // Started after the webserver, like the official example. (Built
    // explicitly instead of DNS_SERVER_CONFIG_SINGLE: the macro leaves
    // .ip uninitialized, which is -Werror in C++.)
    dns_server_config_t dnsConfig = {};
    dnsConfig.num_of_entries = 1;
    dnsConfig.item[0].name = "*";
    dnsConfig.item[0].if_key = "WIFI_AP_DEF";
    start_dns_server(&dnsConfig);

    C6_LOG("web config AP %s 192.168.4.1", aquariumApSsid());
}

void wifi_portal_service() {
    // Deferred reboot after the AP password changed (see applySave): the
    // NVS save lands at ~1.2 s, the reboot at ~1.5 s, so the new password
    // is persisted before the board restarts.
    if (s_apRestartAtMs != 0 && nowMs() >= s_apRestartAtMs) {
        C6_LOG("ap password changed, rebooting");
        esp_restart();
    }
    // Nothing else to pump: esp_http_server and the DNS server run on their
    // own tasks (the Arduino sketch's handleClient()/processNextRequest()
    // calls have no IDF equivalent). Kept for the loop-order API.
}

void wifi_service(uint32_t now_ms) {
    if (!g_settings.wifiEnabled) return;  // STA dormant; the AP stays up.

    uint32_t interval = s_staConnecting    ? kWifiIntervalActiveMs
                        : s_staConnected  ? (s_timeSynced ? kWifiIntervalSyncedMs
                                                          : kWifiIntervalUnsyncedMs)
                                          : kWifiIntervalIdleMs;
    if (s_lastWifiServiceMs != 0 && now_ms - s_lastWifiServiceMs < interval) return;
    s_lastWifiServiceMs = now_ms;

    // Mode follows the saved SSID (set at startup and in applySave):
    // AP-only with no SSID, AP+STA once one is saved. The AP never drops.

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
            // Sketch forces internet time on at connect. Only save NVS
            // when the value actually changed (it is already true in
            // normal use); saving unconditionally on every connect is a
            // redundant flash write for nothing.
            if (!g_settings.clockUseInternetTime) {
                g_settings.clockUseInternetTime = true;
                settings_save();
            }
            beginInternetTimeSync();
            C6_LOG("wifi connected");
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
