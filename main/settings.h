// Aquarium settings, persisted in NVS namespace "ascii-aq".
// Same keys, types and defaults as the Arduino sketch (port-spec.md §2),
// so settings saved by the Arduino firmware are readable here and vice
// versa. Float keys use nvs blob storage, exactly like Arduino Preferences.
#pragma once

#include <stdint.h>
#include <stddef.h>
#include "gfx.h"

// Pixel flower spec (sketch line 3348): {int cx, cy, radius; float rotation;
// uint16_t color}. sizeof == 20 (alignment padding after color).
struct PixelFlowerSpec {
    int cx;
    int cy;
    int radius;
    float rotation;
    uint16_t color;
};

struct Settings {
    // Populations
    int fishTargetCount = 16;
    int bubbleTargetCount = 10;
    int octopusFrequency = 12;    // per hour
    int seahorseFrequency = 2;    // per hour
    int autoFeedFrequency = 0;    // per hour (0 = off)
    int snailFrequency = 2;       // per hour
    int jellyfishFrequency = 1;   // per hour
    uint32_t cthulhuFeedPelletCount = 0;
    // Seaweed
    float seaweedSway = 1.10f;
    float seaweedLength = 1.35f;
    float seaweedLengthRandomness = 0.35f;
    // Background
    uint8_t backgroundStyle = 1;  // 0 black, 1 dithered, 2 smooth, 3 flowers
    uint16_t backgroundGradientColor = rgb565(0, 8, 255);
    bool backgroundRainbowEnabled = false;
    bool autoSkyEnabled = false;
    uint16_t autoSkySunriseColor = rgb565(255, 128, 20);
    uint16_t autoSkyDayColor = rgb565(0, 8, 255);
    uint16_t autoSkySunsetColor = rgb565(255, 96, 16);
    uint16_t autoSkyNightColor = rgb565(108, 6, 220);
    // Display / lighting
    bool displayFlip180 = false;
    bool displayMirrorX = false;  // left-right mirror (beam-splitter glass)
    int lcdBacklightBrightness = 100;   // 10..100 %
    bool ambientLightEnabled = false;   // C6: no RGB LED, kept for NVS compat
    int ambientLightBrightness = 45;    // 10..100 %
    bool ambientLightLinkedToBackground = true;
    uint16_t ambientLightColor = rgb565(0, 8, 255);
    bool ambientLightRainbowEnabled = false;
    bool lightScheduleEnabled = false;
    uint8_t lightScheduleStartHour = 8;
    uint8_t lightScheduleEndHour = 20;
    uint8_t lightScheduleDimMinutes = 60;
    uint8_t lightScheduleDimmingMode = 0;  // 0 none, 1 LCD, 2 ambient, 3 both
    // Clock
    bool clockVisible = false;
    bool clockUse24Hour = false;
    bool clockUseInternetTime = false;
    uint8_t clockDisplayStyle = 0;  // 0 small text, 1 ASCII art
    uint8_t clockSmallPosition = 0; // 0 top, 1 bottom
    uint8_t asciiClockFontIndex = 0;
    bool clockFlipHorizontal = false;
    uint16_t smallClockColor = TFT_WHITE;
    uint16_t asciiClockColor = rgb565(0, 20, 95);
    bool smallClockRainbow = false;
    bool asciiClockRainbow = false;
    int clockYear = 2026;
    int clockMonth = 1;
    int clockDay = 1;
    int clockHour = 12;
    int clockMinute = 0;
    // WiFi (STA, currently unreachable on C6: no touch UI to enable)
    bool wifiEnabled = false;
    char wifiSsid[33] = "";
    char wifiPass[65] = "";
    // AP password, set from the portal; empty = the AP starts open.
    char apPass[65] = "";
    // Weather (Amap): key is the user's Web-service key, city is the adcode.
    char weatherApiKey[65] = "";
    char weatherCity[16] = "";  // adcode; empty = auto-detect from IP
    // Flowers (persisted as one blob; must be exactly sizeof(pixelFlowers)).
    // Defaults are the sketch's kDefaultPixelFlowers (verbatim).
    PixelFlowerSpec pixelFlowers[3] = {
        {70, 70, 58, 6.28318f, rgb565(0, 26, 76)},
        {248, 72, 58, 6.82318f, rgb565(0, 22, 66)},
        {202, 156, 28, 3.14159f, rgb565(116, 108, 18)},
    };
};

extern Settings g_settings;

// Load from NVS (loadPersistentState, incl. ver migrations).
// If ver == 0 (fresh NVS) nothing is read and defaults stand.
void settings_load();
// Save all keys to NVS (savePersistentState) and clear the dirty flag.
void settings_save();
// Mark settings dirty (a web save or other change happened).
void settings_mark_dirty();
// Debounced persistence: save 1200 ms after last change.
// No unconditional autosave; the clock is not persisted (time comes
// from NTP), so there is nothing time-based left to save.
void settings_service(uint32_t now_ms);
