// Settings persistence: NVS namespace "ascii-aq", same keys, types and
// defaults as the Arduino sketch (port-spec.md §2), so settings saved by
// either firmware are readable by the other. Float keys are stored as
// 4-byte blobs, exactly like Arduino Preferences (putFloat/getFloat).
#include "settings.h"

#include <stdlib.h>
#include <string.h>

#include "esp_timer.h"
#include "nvs.h"

#include "c6_log.h"

Settings g_settings;

namespace {

constexpr uint8_t kSettingsVersion = 15;
constexpr uint32_t kSaveDelayMs = 1200;

bool s_dirty = false;
uint32_t s_dirtyMs = 0;

uint32_t nowMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

template <typename T>
T clampVal(T v, T lo, T hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// Nearest-of-options normalisation (sketch): smallest absolute difference
// wins; ties keep the first (lowest) option, scanning in ascending order.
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

const int kOctopusOptions[] = {1, 2, 4, 6, 12, 60};
const int kCreatureOptions[] = {0, 1, 2, 4, 6, 12, 60};
const int kDimMinuteOptions[] = {1, 5, 10, 15, 30, 60};

uint8_t normalizeBackgroundStyle(uint8_t v) { return v <= 3 ? v : 1; }

// Legacy bg_mode mapping (port-spec §2), read-only when ver < 5.
uint8_t legacyBackgroundStyle(uint8_t mode, uint8_t version) {
    if (version < 4) {
        switch (mode) {
            case 0: return 0;   // BLACK
            case 7: return 2;   // SMOOTH
            case 9: return 1;   // DITHERED
            case 10: return 3;  // FLOWERS
            default: return 1;
        }
    }
    switch (mode) {
        case 0: return 0;  // BLACK
        case 1: return 1;  // DITHERED
        case 2: return 2;  // SMOOTH
        case 3: return 1;  // DITHERED + purple
        case 4: return 3;  // FLOWERS
        default: return 1;
    }
}

uint16_t legacyBackgroundColor(uint8_t mode, uint8_t version) {
    bool purple = (version < 4) ? (mode == 9) : (mode == 3);
    return purple ? rgb565(108, 6, 220) : rgb565(0, 8, 255);
}

bool isLeapYear(int year) {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

int daysInMonth(int year, int month) {
    static const int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month == 2 && isLeapYear(year)) return 29;
    return kDays[month - 1];
}

// ---- NVS read helpers: a missing key leaves the value untouched. ----
void readU8(nvs_handle_t h, const char* key, uint8_t& v) {
    uint8_t tmp;
    if (nvs_get_u8(h, key, &tmp) == ESP_OK) v = tmp;
}
void readU16(nvs_handle_t h, const char* key, uint16_t& v) {
    uint16_t tmp;
    if (nvs_get_u16(h, key, &tmp) == ESP_OK) v = tmp;
}
void readI32(nvs_handle_t h, const char* key, int& v) {
    int32_t tmp;
    if (nvs_get_i32(h, key, &tmp) == ESP_OK) v = (int)tmp;
}
void readU32(nvs_handle_t h, const char* key, uint32_t& v) {
    uint32_t tmp;
    if (nvs_get_u32(h, key, &tmp) == ESP_OK) v = tmp;
}
void readBool(nvs_handle_t h, const char* key, bool& v) {
    uint8_t tmp;
    if (nvs_get_u8(h, key, &tmp) == ESP_OK) v = (tmp != 0);
}
void readFloat(nvs_handle_t h, const char* key, float& v) {
    float tmp = v;
    size_t len = sizeof(tmp);
    if (nvs_get_blob(h, key, &tmp, &len) == ESP_OK && len == sizeof(tmp)) v = tmp;
}
void readStr(nvs_handle_t h, const char* key, char* v, size_t vSize) {
    size_t len = vSize;
    nvs_get_str(h, key, v, &len);  // missing key: buffer untouched
}

void writeBool(nvs_handle_t h, const char* key, bool v) {
    nvs_set_u8(h, key, v ? 1 : 0);
}
void writeFloat(nvs_handle_t h, const char* key, float v) {
    nvs_set_blob(h, key, &v, sizeof(v));
}

}  // namespace

void settings_load() {
    nvs_handle_t h;
    esp_err_t err = nvs_open("ascii-aq", NVS_READONLY, &h);
    uint8_t version = 0;
    bool migrated = false;
    if (err == ESP_OK) {
        nvs_get_u8(h, "ver", &version);  // absent key -> 0 (fresh NVS)
    }

    if (err == ESP_OK && version != 0) {
        Settings& s = g_settings;
        readI32(h, "fish", s.fishTargetCount);
        readI32(h, "bubbles", s.bubbleTargetCount);
        readI32(h, "oct_freq", s.octopusFrequency);
        readI32(h, "seah_freq", s.seahorseFrequency);
        readI32(h, "auto_feed", s.autoFeedFrequency);
        readI32(h, "snail_fr", s.snailFrequency);
        readI32(h, "jelly_fr", s.jellyfishFrequency);
        readU32(h, "cth_pel", s.cthulhuFeedPelletCount);
        // ver < 2 migration: seahorse 2 -> default 2 (no-op in effect).
        if (version < 8) {
            if (s.octopusFrequency == 1) {
                s.octopusFrequency = 12;
                migrated = true;
            }
            if (s.seahorseFrequency == 1) {
                s.seahorseFrequency = 2;
                migrated = true;
            }
        }
        readFloat(h, "sway", s.seaweedSway);
        readFloat(h, "sea_len", s.seaweedLength);
        readFloat(h, "sea_rand", s.seaweedLengthRandomness);
        if (version >= 5) {
            uint8_t style = s.backgroundStyle;
            readU8(h, "bg_style", style);
            s.backgroundStyle = normalizeBackgroundStyle(style);
            readU16(h, "bg_color", s.backgroundGradientColor);
            readBool(h, "bg_rain", s.backgroundRainbowEnabled);
            readBool(h, "sky_on", s.autoSkyEnabled);
            readU16(h, "sky_sr", s.autoSkySunriseColor);
            readU16(h, "sky_day", s.autoSkyDayColor);
            readU16(h, "sky_ss", s.autoSkySunsetColor);
            readU16(h, "sky_nt", s.autoSkyNightColor);
        } else {
            uint8_t mode = 1;
            readU8(h, "bg_mode", mode);
            s.backgroundStyle = legacyBackgroundStyle(mode, version);
            s.backgroundGradientColor = legacyBackgroundColor(mode, version);
            s.backgroundRainbowEnabled = false;
            s.autoSkyEnabled = false;
        }
        readBool(h, "disp_flip", s.displayFlip180);
        readBool(h, "disp_mirr", s.displayMirrorX);
        readI32(h, "lcd_brite", s.lcdBacklightBrightness);
        readBool(h, "amb_on", s.ambientLightEnabled);
        readI32(h, "amb_brite", s.ambientLightBrightness);
        readBool(h, "amb_bg", s.ambientLightLinkedToBackground);
        readU16(h, "amb_color", s.ambientLightColor);
        readBool(h, "amb_rain", s.ambientLightRainbowEnabled);
        readBool(h, "ls_on", s.lightScheduleEnabled);
        readU8(h, "ls_start", s.lightScheduleStartHour);
        readU8(h, "ls_end", s.lightScheduleEndHour);
        readU8(h, "ls_dim", s.lightScheduleDimMinutes);
        readU8(h, "ls_mode", s.lightScheduleDimmingMode);
        readBool(h, "clock_on", s.clockVisible);
        readBool(h, "clock_24h", s.clockUse24Hour);
        readBool(h, "clock_net", s.clockUseInternetTime);
        readU8(h, "clk_style", s.clockDisplayStyle);
        readU8(h, "clk_pos", s.clockSmallPosition);
        readU8(h, "clk_font", s.asciiClockFontIndex);
        readBool(h, "clk_flip", s.clockFlipHorizontal);
        readU16(h, "clk_s_col", s.smallClockColor);
        readU16(h, "clk_a_col", s.asciiClockColor);
        readBool(h, "clk_s_rn", s.smallClockRainbow);
        readBool(h, "clk_a_rn", s.asciiClockRainbow);
        readI32(h, "clk_year", s.clockYear);
        readI32(h, "clk_month", s.clockMonth);
        readI32(h, "clk_day", s.clockDay);
        readI32(h, "clk_hour", s.clockHour);
        readI32(h, "clk_min", s.clockMinute);
        readBool(h, "wifi_on", s.wifiEnabled);
        readStr(h, "wifi_ssid", s.wifiSsid, sizeof(s.wifiSsid));
        readStr(h, "wifi_pass", s.wifiPass, sizeof(s.wifiPass));
        readStr(h, "wx_key", s.weatherApiKey, sizeof(s.weatherApiKey));
        readStr(h, "wx_city", s.weatherCity, sizeof(s.weatherCity));
        readStr(h, "ap_pass", s.apPass, sizeof(s.apPass));
        // "flowers" is used only when it is exactly sizeof(pixelFlowers).
        size_t flowerLen = 0;
        if (nvs_get_blob(h, "flowers", NULL, &flowerLen) == ESP_OK &&
            flowerLen == sizeof(s.pixelFlowers)) {
            size_t want = sizeof(s.pixelFlowers);
            nvs_get_blob(h, "flowers", s.pixelFlowers, &want);
        }
        nvs_close(h);
        C6_LOG("nvs loaded ver=%d", (int)version);
    } else {
        if (err == ESP_OK) nvs_close(h);
        // Fresh NVS (ver == 0) or open failed: keep compiled-in defaults.
        if (err != ESP_OK) C6_LOG("nvs open failed %d", (int)err);
    }

    // Post-load clamps/normalisation, run even on fresh NVS (sketch does so).
    // Ranges follow the sketch's enums, not the settings.h comments.
    Settings& s = g_settings;
    s.fishTargetCount = clampVal(s.fishTargetCount, 6, 36);
    s.bubbleTargetCount = clampVal(s.bubbleTargetCount, 0, 50);
    s.octopusFrequency = nearestOption(s.octopusFrequency, kOctopusOptions, 6);
    s.seahorseFrequency = nearestOption(s.seahorseFrequency, kOctopusOptions, 6);
    s.autoFeedFrequency = nearestOption(s.autoFeedFrequency, kCreatureOptions, 7);
    s.snailFrequency = nearestOption(s.snailFrequency, kCreatureOptions, 7);
    s.jellyfishFrequency = nearestOption(s.jellyfishFrequency, kCreatureOptions, 7);
    if (s.cthulhuFeedPelletCount > 1000) s.cthulhuFeedPelletCount = 1000;
    s.seaweedSway = clampVal(s.seaweedSway, 0.25f, 2.5f);
    s.seaweedLength = clampVal(s.seaweedLength, 0.80f, 1.60f);
    s.seaweedLengthRandomness = clampVal(s.seaweedLengthRandomness, 0.0f, 0.50f);
    s.backgroundStyle = normalizeBackgroundStyle(s.backgroundStyle);
    if (s.autoSkyEnabled) {
        s.backgroundRainbowEnabled = false;
        if (s.backgroundStyle == 0 || s.backgroundStyle == 3) s.backgroundStyle = 1;
    }
    s.lcdBacklightBrightness = clampVal(s.lcdBacklightBrightness, 10, 100);
    s.ambientLightBrightness = clampVal(s.ambientLightBrightness, 5, 100);
    s.lightScheduleStartHour = clampVal<uint8_t>(s.lightScheduleStartHour, 0, 23);
    s.lightScheduleEndHour = clampVal<uint8_t>(s.lightScheduleEndHour, 0, 23);
    s.lightScheduleDimMinutes =
        (uint8_t)nearestOption(s.lightScheduleDimMinutes, kDimMinuteOptions, 6);
    s.lightScheduleDimmingMode = clampVal<uint8_t>(s.lightScheduleDimmingMode, 0, 3);
    if (s.clockDisplayStyle > 1) s.clockDisplayStyle = 0;  // sketch: SMALL_TEXT
    if (s.clockSmallPosition > 1) s.clockSmallPosition = 0;  // sketch: TOP
    s.asciiClockFontIndex = clampVal<uint8_t>(s.asciiClockFontIndex, 0, 19);
    // A saved SSID means STA is on (same rule as the portal save).
    if (s.wifiSsid[0] != '\0') s.wifiEnabled = true;
    if (!s.wifiEnabled) s.clockUseInternetTime = false;
    s.clockYear = clampVal(s.clockYear, 2024, 2099);
    s.clockMonth = clampVal(s.clockMonth, 1, 12);
    s.clockDay = clampVal(s.clockDay, 1, daysInMonth(s.clockYear, s.clockMonth));
    s.clockHour = clampVal(s.clockHour, 0, 23);
    s.clockMinute = clampVal(s.clockMinute, 0, 59);

    s_dirty = false;
    if (migrated) settings_mark_dirty();
}

void settings_save() {
    nvs_handle_t h;
    esp_err_t err = nvs_open("ascii-aq", NVS_READWRITE, &h);
    if (err != ESP_OK) {
        C6_LOG("nvs save open failed %d", (int)err);
        return;
    }
    const Settings& s = g_settings;
    nvs_set_u8(h, "ver", kSettingsVersion);
    nvs_set_i32(h, "fish", s.fishTargetCount);
    nvs_set_i32(h, "bubbles", s.bubbleTargetCount);
    nvs_set_i32(h, "oct_freq", s.octopusFrequency);
    nvs_set_i32(h, "seah_freq", s.seahorseFrequency);
    nvs_set_i32(h, "auto_feed", s.autoFeedFrequency);
    nvs_set_i32(h, "snail_fr", s.snailFrequency);
    nvs_set_i32(h, "jelly_fr", s.jellyfishFrequency);
    nvs_set_u32(h, "cth_pel", s.cthulhuFeedPelletCount);
    writeFloat(h, "sway", s.seaweedSway);
    writeFloat(h, "sea_len", s.seaweedLength);
    writeFloat(h, "sea_rand", s.seaweedLengthRandomness);
    nvs_set_u8(h, "bg_style", s.backgroundStyle);
    nvs_set_u16(h, "bg_color", s.backgroundGradientColor);
    writeBool(h, "bg_rain", s.backgroundRainbowEnabled);
    writeBool(h, "sky_on", s.autoSkyEnabled);
    nvs_set_u16(h, "sky_sr", s.autoSkySunriseColor);
    nvs_set_u16(h, "sky_day", s.autoSkyDayColor);
    nvs_set_u16(h, "sky_ss", s.autoSkySunsetColor);
    nvs_set_u16(h, "sky_nt", s.autoSkyNightColor);
    writeBool(h, "disp_flip", s.displayFlip180);
    writeBool(h, "disp_mirr", s.displayMirrorX);
    nvs_set_i32(h, "lcd_brite", s.lcdBacklightBrightness);
    writeBool(h, "amb_on", s.ambientLightEnabled);
    nvs_set_i32(h, "amb_brite", s.ambientLightBrightness);
    writeBool(h, "amb_bg", s.ambientLightLinkedToBackground);
    nvs_set_u16(h, "amb_color", s.ambientLightColor);
    writeBool(h, "amb_rain", s.ambientLightRainbowEnabled);
    writeBool(h, "ls_on", s.lightScheduleEnabled);
    nvs_set_u8(h, "ls_start", s.lightScheduleStartHour);
    nvs_set_u8(h, "ls_end", s.lightScheduleEndHour);
    nvs_set_u8(h, "ls_dim", s.lightScheduleDimMinutes);
    nvs_set_u8(h, "ls_mode", s.lightScheduleDimmingMode);
    writeBool(h, "clock_on", s.clockVisible);
    writeBool(h, "clock_24h", s.clockUse24Hour);
    writeBool(h, "clock_net", s.clockUseInternetTime);
    nvs_set_u8(h, "clk_style", s.clockDisplayStyle);
    nvs_set_u8(h, "clk_pos", s.clockSmallPosition);
    nvs_set_u8(h, "clk_font", s.asciiClockFontIndex);
    writeBool(h, "clk_flip", s.clockFlipHorizontal);
    nvs_set_u16(h, "clk_s_col", s.smallClockColor);
    nvs_set_u16(h, "clk_a_col", s.asciiClockColor);
    writeBool(h, "clk_s_rn", s.smallClockRainbow);
    writeBool(h, "clk_a_rn", s.asciiClockRainbow);
    // Clock time is intentionally not persisted: it comes from NTP.
    writeBool(h, "wifi_on", s.wifiEnabled);
    nvs_set_str(h, "wifi_ssid", s.wifiSsid);
    nvs_set_str(h, "wifi_pass", s.wifiPass);
    nvs_set_str(h, "wx_key", s.weatherApiKey);
    nvs_set_str(h, "wx_city", s.weatherCity);
    nvs_set_str(h, "ap_pass", s.apPass);
    nvs_set_blob(h, "flowers", s.pixelFlowers, sizeof(s.pixelFlowers));
    err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) {
        s_dirty = false;
        C6_LOG("nvs saved");
    } else {
        C6_LOG("nvs commit failed %d", (int)err);
    }
}

void settings_mark_dirty() {
    s_dirty = true;
    s_dirtyMs = nowMs();
}

void settings_service(uint32_t now_ms) {
    // Only the debounced dirty-save. There is no unconditional autosave:
    // the clock is not persisted (time comes from NTP), so there is
    // nothing time-based left to save.
    if (s_dirty && now_ms - s_dirtyMs >= kSaveDelayMs) {
        settings_save();
    }
}
