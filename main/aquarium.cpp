// Aquarium engine for the ESP32-C6 IDF port.
// Ported from ASCII_Aquarium_C6.ino (v2.39, C6 LCD 1.3 branch). The sketch is
// authoritative where it and port-spec.md disagree (see notes below).
// No Arduino APIs: rand() seeded once with esp_random(), time comes in as
// now_ms / dt parameters, drawing goes into the Sprite canvas.
//
// Notes on deliberate deviations from the sketch:
//  - Squid is parked (SQUID_ENABLED=false): no squid state, steering or draw.
//  - Touch panels, WiFi/STA/NTP, SD capture and persistence live elsewhere
//    (or not at all on this board); this file keeps only the engine.
//  - Sprite has no readPixel, so the mirrored small clock uses the sketch's
//    own fallback (reversed text, TC datum) instead of the 192x20 flip sprite.
//  - Sprite has no fillRoundRect/drawRoundRect, so HUD buttons are flat
//    (fillRect + drawRect) instead of rounded.
//  - Gradient band cache is a static buffer holding native RGB565 (no
//    swap565 byte-swap: that was a TFT_eSPI pushImage quirk, the Sprite
//    framebuffer here is plain RGB565).
//  - Settings field meanings follow main/settings.h, which matches the
//    sketch enums: clockDisplayStyle 0=small text/1=ASCII art,
//    clockSmallPosition 0=top/1=bottom, lightScheduleDimmingMode
//    0=NONE/1=LCD/2=AMBIENT/3=BOTH. See the light-schedule section.
#include "aquarium.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <esp_random.h>

#include "clock_fonts.h"
#include "display.h"
#include "c6_log.h"

// ---- Geometry / timing constants (sketch values, verbatim) ----
static const int SEA_LEVEL_Y = SCREEN_H - 36;             // 204
static const int BACKGROUND_GRADIENT_H = 80;
static const int MIN_FISH = 6;
static const int MAX_FISH = 36;
static const int MAX_FISH_POOL = 48;
static const int MAX_FLAKES = 16;
static const int MAX_BUBBLES = 50;
static const int MIN_BUBBLES = 0;
static const int MIN_LCD_BACKLIGHT_BRIGHTNESS = 10;
static const int MAX_LCD_BACKLIGHT_BRIGHTNESS = 100;
static const int MIN_AMBIENT_BRIGHTNESS = 5;
static const int MAX_AMBIENT_BRIGHTNESS = 100;
static const unsigned long LIGHT_SCHEDULE_SERVICE_MS = 1000UL;
static const unsigned long BACKGROUND_RAINBOW_CYCLE_MS = 120000UL;
static const unsigned long BACKGROUND_RAINBOW_UPDATE_MS = 1000UL;
static const int CLOCK_MIN_YEAR = 2024;
static const int CLOCK_MAX_YEAR = 2099;
static const int ASCII_CLOCK_CHAR_W = 6;
static const int ASCII_CLOCK_ROW_H = 10;
static const int ASCII_CLOCK_Y = 82;
static const int FISH_CENTER_Y_OFFSET = 7;
static const float FISH_AVOID_RADIUS_X = 52.0f;
static const float FISH_AVOID_RADIUS_Y = 20.0f;
static const float FISH_AVOID_STRENGTH = 4.2f;
static const float FISH_SWIM_WAVE_AMPLITUDE = 1.5f;
static const float FISH_SWIM_WAVE_SPEED = 5.6f;
static const float FISH_SWIM_WAVE_SPACING = 0.85f;
static const float OCTOPUS_EXIT_PAD = 42.0f;
static const float OCTOPUS_CENTER_Y_OFFSET = 8.0f;
static const float OCTOPUS_FISH_AVOID_RADIUS_X = 76.0f;
static const float OCTOPUS_FISH_AVOID_RADIUS_Y = 34.0f;
static const float OCTOPUS_FISH_AVOID_STRENGTH = 8.0f;
static const float OCTOPUS_FISH_CLEAR_RADIUS_X = 46.0f;
static const float OCTOPUS_FISH_CLEAR_RADIUS_Y = 22.0f;
static const int CTHULHU_SPAWN_CHANCE_PERCENT = 1;
static const unsigned long CTHULHU_FEED_PELLET_THRESHOLD = 1000UL;
static const float CTHULHU_FISH_AVOID_RADIUS_SCALE = 1.55f;
static const float CTHULHU_FISH_AVOID_STRENGTH_SCALE = 1.85f;
static const float CTHULHU_FISH_CLEAR_RADIUS_SCALE = 1.30f;
static const float SEAHORSE_EXIT_PAD = 48.0f;
static const float SEAHORSE_CENTER_X_OFFSET = 15.0f;
static const float SEAHORSE_CENTER_Y_OFFSET = 24.0f;
static const float SEAHORSE_FISH_AVOID_RADIUS_X = 58.0f;
static const float SEAHORSE_FISH_AVOID_RADIUS_Y = 38.0f;
static const float SEAHORSE_FISH_AVOID_STRENGTH = 6.0f;
static const float SEAHORSE_FISH_CLEAR_RADIUS_X = 34.0f;
static const float SEAHORSE_FISH_CLEAR_RADIUS_Y = 28.0f;
static const float SEAHORSE_SPEED_BOOST = 1.35f;
static const float VISITOR_CLEAR_RADIUS_X = 56.0f;
static const float VISITOR_CLEAR_RADIUS_Y = 38.0f;
static const float SNAIL_EXIT_PAD = 46.0f;
static const float SNAIL_CENTER_X_OFFSET = 9.0f;
static const float SNAIL_CENTER_Y_OFFSET = 7.0f;
static const float SNAIL_FISH_AVOID_RADIUS_X = 30.0f;
static const float SNAIL_FISH_AVOID_RADIUS_Y = 18.0f;
static const float SNAIL_FISH_AVOID_STRENGTH = 4.0f;
static const float SNAIL_FISH_CLEAR_RADIUS_X = 20.0f;
static const float SNAIL_FISH_CLEAR_RADIUS_Y = 12.0f;
static const float JELLYFISH_CENTER_X_OFFSET = 12.0f;
static const float JELLYFISH_CENTER_Y_OFFSET = 15.0f;
static const float JELLYFISH_FISH_AVOID_RADIUS_X = 42.0f;
static const float JELLYFISH_FISH_AVOID_RADIUS_Y = 38.0f;
static const float JELLYFISH_FISH_AVOID_STRENGTH = 4.6f;
static const float JELLYFISH_FISH_CLEAR_RADIUS_X = 30.0f;
static const float JELLYFISH_FISH_CLEAR_RADIUS_Y = 26.0f;
static const int AUTO_FEED_SPRINKLE_COUNT = 9;
static const unsigned long AUTO_FEED_SPRINKLE_MIN_MS = 1200UL;
static const unsigned long AUTO_FEED_SPRINKLE_MAX_MS = 2800UL;
static const int OCTOPUS_FREQUENCY_OPTIONS[] = {1, 2, 4, 6, 12, 60};
static const int SEAHORSE_FREQUENCY_OPTIONS[] = {1, 2, 4, 6, 12, 60};
static const int AUTO_FEED_FREQUENCY_OPTIONS[] = {0, 1, 2, 4, 6, 12, 60};
static const int CREATURE_FREQUENCY_OPTIONS[] = {0, 1, 2, 4, 6, 12, 60};
static const int BACKGROUND_CYCLE_STYLES[] = {0, 1, 2, 3};  // BLACK, DITHERED, SMOOTH, FLOWERS
static const uint8_t kGradientStops[] = {0, 18, 42, 74, 112, 156, 204, 232, 255};
static const uint8_t kGradientBrightness[] = {255, 228, 198, 164, 126, 90, 58, 30, 0};
static const int kGradientStopCount = 9;
static const int PIXEL_FLOWER_SEGMENTS = 80;
static const int PIXEL_FLOWER_COUNT = 3;

// ---- Clock state (aquarium.h) ----
int g_clkYear = 2026;
int g_clkMonth = 1;
int g_clkDay = 1;
int g_clkHour = 12;
int g_clkMin = 0;
int g_clkSec = 0;
bool g_clockTickValid = false;

// ---- Entity structs (sketch fields, verbatim) ----
struct Flake { bool active; float x, y; float vy; uint16_t color; };
struct Bubble { bool active; float x, y; float baseX; float vy; float phase; float swayAmp; uint16_t color; };
struct FishSpecies { const char* right; uint16_t baseColor; };
struct Fish {
    bool active; int type; float x, y; float vx, vy; float speed;
    float phase; float wanderBias; int visualWidth;
    uint16_t displayColor; uint16_t renderColor; float depthBrightness;
};
struct Octopus { bool active; bool cthulhu; float x; float y; float baseY; float vx; float phase; float colorPhase; uint32_t nextSpawnMs; };
struct Seahorse { bool active; bool facingRight; float x; float y; float baseY; float vx; float phase; float finPhase; uint32_t nextSpawnMs; };
struct Snail { bool active; bool facingRight; float x; float y; float vx; float phase; uint32_t nextSpawnMs; };
struct Jellyfish { bool active; float x; float y; float baseY; float vx; float phase; uint32_t nextSpawnMs; };
struct PixelFlowerPoint { int16_t x; int16_t y; };

// ---- Fish species (sketch table; Pink Tetra is ">(')>" in the sketch,
// port-spec.md §3.2/§4.4 wrote ">((')>" -- the sketch wins) ----
static const FishSpecies kFishSpecies[] = {
    {"><>", rgb565(80, 200, 120)},
    {">)))'>", rgb565(0, 150, 255)},
    {"oO0", TFT_PINK},
    {"><((( '>", rgb565(255, 184, 0)},
    {"~~{o}", TFT_VIOLET},
    {"><(((o>", TFT_RED},
    {"><((((>`", TFT_ORANGE},
    {"><((( '>", rgb565(0, 180, 170)},
    {"}>{{{{* >", rgb565(75, 0, 156)},
    {"><((( *>", rgb565(200, 120, 255)},
    {">(')>", rgb565(255, 158, 200)},
    {">'>", TFT_YELLOW},
};
static const int GLYPH_COUNT = sizeof(kFishSpecies) / sizeof(kFishSpecies[0]);
static const size_t kFishGlyphBuf = 28;
static const uint16_t kAltFishColors[] = {
    TFT_CYAN, TFT_MAGENTA, TFT_WHITE, TFT_SKYBLUE, TFT_GOLD,
    TFT_ORANGE, TFT_GREENYELLOW, TFT_DARKGREY};
static const int kAltFishColorCount = sizeof(kAltFishColors) / sizeof(kAltFishColors[0]);

// ---- Engine state ----
static Sprite* s_canvas = nullptr;
static Fish s_fishPool[MAX_FISH_POOL];
static Flake s_flakes[MAX_FLAKES];
static Bubble s_bubbles[MAX_BUBBLES];
static Octopus s_octopus;
static Seahorse s_seahorse;
static Snail s_snail;
static Jellyfish s_jellyfish;
static char s_fishMirroredLeft[12][kFishGlyphBuf];
static uint8_t s_fishGlyphLenRight[12];
static uint8_t s_fishGlyphLenLeft[12];
static int16_t s_fishGlyphWidthRight[12];
static int16_t s_fishGlyphWidthLeft[12];
static int16_t s_fishGlyphOffsetRight[12][kFishGlyphBuf];
static int16_t s_fishGlyphOffsetLeft[12][kFishGlyphBuf];
// Runtime (non-persisted) background colours.
static uint16_t s_backgroundRainbowColor = 0;
static uint16_t s_autoSkyGradientColor = 0;
static uint32_t s_lastBackgroundRainbowUpdateMs = 0;
// Gradient band cache (240x80 native RGB565) keyed by (style, top colour).
static uint16_t s_gradientBand[SCREEN_W * BACKGROUND_GRADIENT_H];
static int s_gradientBandCacheStyle = -1;
static uint16_t s_gradientBandCacheColor = 0;
static uint16_t s_activeGradientColors[kGradientStopCount];
// Flower geometry cache.
static PixelFlowerPoint s_flowerPoints[PIXEL_FLOWER_COUNT][PIXEL_FLOWER_SEGMENTS + 1];
static bool s_flowerGeometryDirty = true;
// Auto-feed sprinkle state.
static uint32_t s_nextAutoFeedMs = 0;
static bool s_autoFeedSprinkleActive = false;
static bool s_autoFeedSprinkleLeftToRight = true;
static int s_autoFeedSprinkleDropped = 0;
static uint32_t s_autoFeedSprinkleNextMs = 0;
static uint32_t s_autoFeedSprinkleIntervalMs = 220;
// Light schedule state.
static uint32_t s_lastLightScheduleServiceMs = 0;
// (No touch-wake state: the 60 s touch-wake window is never armed on C6.)
// Time: the sketch keeps aquariumNowMs (animation/spawn clock) apart from
// millis() (clock/light/persistence clock). They agree except during SD
// capture, which is compiled out; both are fed in as now_ms parameters.
static uint32_t s_aquariumNowMs = 0;
static uint32_t s_millisMs = 0;
static uint32_t s_clockLastMinuteMs = 0;
// FPS accounting (loop() measured over 500 ms windows).
static uint32_t s_fpsTimerMs = 0;
static uint32_t s_frameCount = 0;
static float s_fps = 0.0f;
static bool s_hudVisible = false;  // no touch UI on C6, so the HUD stays hidden

// ---- Small helpers ----
template <typename T>
static T clampVal(T v, T lo, T hi) { return (v < lo) ? lo : ((v > hi) ? hi : v); }

static bool timeReached(uint32_t now, uint32_t target) {
    return (int32_t)(now - target) >= 0;
}

// Arduino random(a, b) == [a, b); random(n) == [0, n).
static int randRangeInt(int a, int b) {
    if (b <= a) return a;
    return a + rand() % (b - a);
}
static float frand(float a, float b) {
    return a + (b - a) * (float)randRangeInt(0, 10000) / 9999.0f;
}
static float aquariumTimeSec() { return s_aquariumNowMs * 0.001f; }

// 256-entry Q15 sine table with linear interpolation. The C6 has no FPU:
// sinf()/fmodf() in the seaweed loop (~230 calls/frame) dominated the
// aquarium render cost. Index wrapping is the & 255 below, so no fmodf.
static const int16_t kSinQ15[257] = {
         0,    804,   1608,   2410,   3212,   4011,   4808,   5602,   6393,   7179,   7962,   8739,   9512,  10278,  11039,  11793,
     12539,  13279,  14010,  14732,  15446,  16151,  16846,  17530,  18204,  18868,  19519,  20159,  20787,  21403,  22005,  22594,
     23170,  23731,  24279,  24811,  25329,  25832,  26319,  26790,  27245,  27683,  28105,  28510,  28898,  29268,  29621,  29956,
     30273,  30571,  30852,  31113,  31356,  31580,  31785,  31971,  32137,  32285,  32412,  32521,  32609,  32678,  32728,  32757,
     32767,  32757,  32728,  32678,  32609,  32521,  32412,  32285,  32137,  31971,  31785,  31580,  31356,  31113,  30852,  30571,
     30273,  29956,  29621,  29268,  28898,  28510,  28105,  27683,  27245,  26790,  26319,  25832,  25329,  24811,  24279,  23731,
     23170,  22594,  22005,  21403,  20787,  20159,  19519,  18868,  18204,  17530,  16846,  16151,  15446,  14732,  14010,  13279,
     12539,  11793,  11039,  10278,   9512,   8739,   7962,   7179,   6393,   5602,   4808,   4011,   3212,   2410,   1608,    804,
         0,   -804,  -1608,  -2410,  -3212,  -4011,  -4808,  -5602,  -6393,  -7179,  -7962,  -8739,  -9512, -10278, -11039, -11793,
    -12539, -13279, -14010, -14732, -15446, -16151, -16846, -17530, -18204, -18868, -19519, -20159, -20787, -21403, -22005, -22594,
    -23170, -23731, -24279, -24811, -25329, -25832, -26319, -26790, -27245, -27683, -28105, -28510, -28898, -29268, -29621, -29956,
    -30273, -30571, -30852, -31113, -31356, -31580, -31785, -31971, -32137, -32285, -32412, -32521, -32609, -32678, -32728, -32757,
    -32767, -32757, -32728, -32678, -32609, -32521, -32412, -32285, -32137, -31971, -31785, -31580, -31356, -31113, -30852, -30571,
    -30273, -29956, -29621, -29268, -28898, -28510, -28105, -27683, -27245, -26790, -26319, -25832, -25329, -24811, -24279, -23731,
    -23170, -22594, -22005, -21403, -20787, -20159, -19519, -18868, -18204, -17530, -16846, -16151, -15446, -14732, -14010, -13279,
    -12539, -11793, -11039, -10278,  -9512,  -8739,  -7962,  -7179,  -6393,  -5602,  -4808,  -4011,  -3212,  -2410,  -1608,   -804,
         0
};
static inline float fastSin(float radians) {
    float f = radians * 40.74366543f;  // 256 / (2*pi)
    int32_t i = (int32_t)f;            // truncate toward zero
    float frac = f - (float)i;
    if (frac < 0.0f) { frac += 1.0f; i -= 1; }
    int a = (int)((uint32_t)i & 255u);
    int slope = kSinQ15[a + 1] - kSinQ15[a];
    return (float)(kSinQ15[a] + (int)(slope * frac)) / 32768.0f;
}
static float wrappedSinf(float radians) { return fastSin(radians); }

// Sketch rgb565R8/G8/B8 use *255/31 and *255/63 (gfx.h uses <<3/<<2 instead).
static int r8From565(uint16_t c) { return ((c >> 11) & 0x1F) * 255 / 31; }
static int g8From565(uint16_t c) { return ((c >> 5) & 0x3F) * 255 / 63; }
static int b8From565(uint16_t c) { return (c & 0x1F) * 255 / 31; }
static int color5To8(int v5) { return (v5 << 3) | (v5 >> 2); }
static int color6To8(int v6) { return (v6 << 2) | (v6 >> 4); }
static uint16_t rgb565From888i(int r8, int g8, int b8) {
    return rgb565((uint8_t)clampVal(r8, 0, 255), (uint8_t)clampVal(g8, 0, 255),
                  (uint8_t)clampVal(b8, 0, 255));
}

static uint16_t colorWheel565(uint16_t phase) {
    phase %= 1536;
    uint8_t segment = phase / 256;
    uint8_t offset = phase & 0xFF;
    uint8_t inv = 255 - offset;
    switch (segment) {
        case 0: return rgb565(255, offset, 0);
        case 1: return rgb565(inv, 255, 0);
        case 2: return rgb565(0, 255, offset);
        case 3: return rgb565(0, inv, 255);
        case 4: return rgb565(offset, 0, 255);
        default: return rgb565(255, 0, inv);
    }
}
static uint16_t rainbowColorAtMs(uint32_t now) {
    uint32_t phase = ((now % BACKGROUND_RAINBOW_CYCLE_MS) * 1536UL) / BACKGROUND_RAINBOW_CYCLE_MS;
    return colorWheel565((uint16_t)phase);
}
static uint16_t activeRainbowColor() {
    uint32_t now = s_aquariumNowMs != 0 ? s_aquariumNowMs : s_millisMs;
    return rainbowColorAtMs(now);
}
static uint16_t randomBubbleColor() {
    return rgb565((uint8_t)randRangeInt(0, 5), (uint8_t)randRangeInt(8, 24),
                  (uint8_t)randRangeInt(45, 106));
}
static uint16_t randomFoodColor() {
    return rgb565((uint8_t)randRangeInt(220, 256), (uint8_t)randRangeInt(118, 166),
                  (uint8_t)randRangeInt(0, 34));
}

static void copySafe(char* out, size_t outCap, const char* src) {
    if (outCap == 0) return;
    if (!src) src = "";
    strncpy(out, src, outCap - 1);
    out[outCap - 1] = '\0';
}
static void appendCharSafe(char* out, size_t outCap, char c) {
    size_t len = strlen(out);
    if (len + 1 >= outCap) return;
    out[len] = c;
    out[len + 1] = '\0';
}
static void trimTrailingSpaces(char* out) {
    int len = (int)strlen(out);
    while (len > 0 && out[len - 1] == ' ') out[--len] = '\0';
}

// ---- Frequency normalisers (nearest of options, ties -> first/lowest) ----
static int normalizeFrequency(int value, const int* options, int count) {
    int best = options[0];
    int bestDiff = abs(value - best);
    for (int i = 1; i < count; ++i) {
        int diff = abs(value - options[i]);
        if (diff < bestDiff) { best = options[i]; bestDiff = diff; }
    }
    return best;
}
static int normalizeOctopusFrequency(int v) {
    return normalizeFrequency(v, OCTOPUS_FREQUENCY_OPTIONS, 6);
}
static int normalizeSeahorseFrequency(int v) {
    return normalizeFrequency(v, SEAHORSE_FREQUENCY_OPTIONS, 6);
}
static int normalizeAutoFeedFrequency(int v) {
    return normalizeFrequency(v, AUTO_FEED_FREQUENCY_OPTIONS, 7);
}
static int normalizeCreatureFrequency(int v) {
    return normalizeFrequency(v, CREATURE_FREQUENCY_OPTIONS, 7);
}
static uint32_t octopusSpawnIntervalMs() {
    return 3600000UL / (uint32_t)normalizeOctopusFrequency(g_settings.octopusFrequency);
}
static uint32_t seahorseSpawnIntervalMs() {
    return 3600000UL / (uint32_t)normalizeSeahorseFrequency(g_settings.seahorseFrequency);
}
static uint32_t autoFeedIntervalMs() {
    int f = normalizeAutoFeedFrequency(g_settings.autoFeedFrequency);
    if (f <= 0) return 0;
    return 3600000UL / (uint32_t)f;
}
static uint32_t snailSpawnIntervalMs() {
    int f = normalizeCreatureFrequency(g_settings.snailFrequency);
    if (f <= 0) return 0;
    return 3600000UL / (uint32_t)f;
}
static uint32_t jellyfishSpawnIntervalMs() {
    int f = normalizeCreatureFrequency(g_settings.jellyfishFrequency);
    if (f <= 0) return 0;
    return 3600000UL / (uint32_t)f;
}

// ---- Gradient helpers (sketch, verbatim math) ----
static int gradientNoiseThreshold(int x, int y) {
    uint32_t h = (uint32_t)x * 374761393UL + (uint32_t)y * 668265263UL + 0x9E3779B9UL;
    h = (h ^ (h >> 13)) * 1274126177UL;
    h ^= (h >> 16);
    return (int)(h & 0xFF);
}
static int gradientBayerThreshold(int x, int y, int scale) {
    static const uint8_t kBayer8x8[64] = {
        0, 48, 12, 60, 3, 51, 15, 63,
        32, 16, 44, 28, 35, 19, 47, 31,
        8, 56, 4, 52, 11, 59, 7, 55,
        40, 24, 36, 20, 43, 27, 39, 23,
        2, 50, 14, 62, 1, 49, 13, 61,
        34, 18, 46, 30, 33, 17, 45, 29,
        10, 58, 6, 54, 9, 57, 5, 53,
        42, 26, 38, 22, 41, 25, 37, 21};
    int sx = x / (scale < 1 ? 1 : scale);
    int sy = y / (scale < 1 ? 1 : scale);
    return kBayer8x8[(sy & 7) * 8 + (sx & 7)] << 2;
}
enum GradientDitherPattern {
    GRADIENT_DITHER_ORDERED,
    GRADIENT_DITHER_CHECKER,
    GRADIENT_DITHER_CHECKER_LOCKED,
    GRADIENT_DITHER_NOISE,
    GRADIENT_DITHER_NONE
};
static int gradientDitherThreshold(int x, int y, int pattern, int scale) {
    switch (pattern) {
        case GRADIENT_DITHER_ORDERED: return gradientBayerThreshold(x, y, scale);
        case GRADIENT_DITHER_CHECKER:
        case GRADIENT_DITHER_CHECKER_LOCKED:
            return (((x / (scale < 1 ? 1 : scale)) + (y / (scale < 1 ? 1 : scale))) & 1) ? 224 : 32;
        case GRADIENT_DITHER_NOISE: return gradientNoiseThreshold(x, y);
        default: return 128;
    }
}
static void gradientRgbAtT(const uint16_t* colors, const uint8_t* stops, int count, int t255,
                           int& r8, int& g8, int& b8) {
    // Default: black. The segment loop below returns once it finds a stop
    // >= t255; if stops[] were unsorted it could fall through, so the
    // outputs must be defined on every path (-O2 -Werror=maybe-uninitialized).
    r8 = g8 = b8 = 0;
    if (count <= 0) return;
    if (t255 <= stops[0]) {
        r8 = color5To8((colors[0] >> 11) & 0x1F);
        g8 = color6To8((colors[0] >> 5) & 0x3F);
        b8 = color5To8(colors[0] & 0x1F);
        return;
    }
    if (t255 >= stops[count - 1]) {
        r8 = color5To8((colors[count - 1] >> 11) & 0x1F);
        g8 = color6To8((colors[count - 1] >> 5) & 0x3F);
        b8 = color5To8(colors[count - 1] & 0x1F);
        return;
    }
    for (int i = 1; i < count; ++i) {
        if (t255 <= stops[i]) {
            int t0 = stops[i - 1];
            int t1 = stops[i];
            int seg = t1 - t0;
            int blend = (seg > 0) ? ((t255 - t0) * 255) / seg : 255;
            int inv = 255 - blend;
            int c0r = color5To8((colors[i - 1] >> 11) & 0x1F);
            int c0g = color6To8((colors[i - 1] >> 5) & 0x3F);
            int c0b = color5To8(colors[i - 1] & 0x1F);
            int c1r = color5To8((colors[i] >> 11) & 0x1F);
            int c1g = color6To8((colors[i] >> 5) & 0x3F);
            int c1b = color5To8(colors[i] & 0x1F);
            r8 = (c0r * inv + c1r * blend) / 255;
            g8 = (c0g * inv + c1g * blend) / 255;
            b8 = (c0b * inv + c1b * blend) / 255;
            return;
        }
    }
}
static void buildGradientColorsFromTop(uint16_t topColor, uint16_t* colorsOut, int count) {
    int rTop = color5To8((topColor >> 11) & 0x1F);
    int gTop = color6To8((topColor >> 5) & 0x3F);
    int bTop = color5To8(topColor & 0x1F);
    for (int i = 0; i < count; ++i) {
        int brightness = (i < kGradientStopCount) ? kGradientBrightness[i] : 0;
        colorsOut[i] = rgb565From888i((rTop * brightness) / 255, (gTop * brightness) / 255,
                                      (bTop * brightness) / 255);
    }
    if (count > 0) colorsOut[count - 1] = TFT_BLACK;
}
static void invalidateBackgroundGradientCache() { s_gradientBandCacheStyle = -1; }
static void buildGradientBandCache(const uint16_t* colors, const uint8_t* stops, int stopCount,
                                   int ditherPattern, int ditherScale, int ditherAmplitude) {
    int cellSize = ditherScale < 1 ? 1 : ditherScale;
    bool lockToDitherCells = (ditherPattern == GRADIENT_DITHER_CHECKER_LOCKED);
    for (int y = 0; y < BACKGROUND_GRADIENT_H; ++y) {
        int sampleY = lockToDitherCells ? ((y / cellSize) * cellSize) : y;
        int baseT255 = (sampleY * 255) / (BACKGROUND_GRADIENT_H - 1);
        for (int x = 0; x < SCREEN_W; ++x) {
            int threshold = gradientDitherThreshold(x, y, ditherPattern, ditherScale) - 128;
            int sampleT255 = clampVal(baseT255 + (threshold * ditherAmplitude) / 128, 0, 255);
            int r8, g8, b8;
            gradientRgbAtT(colors, stops, stopCount, sampleT255, r8, g8, b8);
            s_gradientBand[y * SCREEN_W + x] = rgb565From888i(r8, g8, b8);
        }
    }
}

// ---- Clock helpers (sketch, verbatim) ----
bool aquarium_is_leap_year(int year) {
    return ((year % 4 == 0) && (year % 100 != 0)) || (year % 400 == 0);
}
int aquarium_days_in_month(int year, int month) {
    static const uint8_t daysByMonth[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    month = clampVal(month, 1, 12);
    if (month == 2 && aquarium_is_leap_year(year)) return 29;
    return daysByMonth[month - 1];
}
void aquarium_normalize_clock_date() {
    g_clkYear = clampVal(g_clkYear, CLOCK_MIN_YEAR, CLOCK_MAX_YEAR);
    g_clkMonth = clampVal(g_clkMonth, 1, 12);
    g_clkDay = clampVal(g_clkDay, 1, aquarium_days_in_month(g_clkYear, g_clkMonth));
    g_clkHour = clampVal(g_clkHour, 0, 23);
    g_clkMin = clampVal(g_clkMin, 0, 59);
}
static void incrementClockDay() {
    g_clkDay++;
    if (g_clkDay > aquarium_days_in_month(g_clkYear, g_clkMonth)) {
        g_clkDay = 1;
        g_clkMonth++;
        if (g_clkMonth > 12) {
            g_clkMonth = 1;
            if (g_clkYear < CLOCK_MAX_YEAR) g_clkYear++;
        }
    }
}
static void decrementClockDay() {
    g_clkDay--;
    if (g_clkDay < 1) {
        g_clkMonth--;
        if (g_clkMonth < 1) {
            g_clkMonth = 12;
            if (g_clkYear > CLOCK_MIN_YEAR) g_clkYear--;
        }
        g_clkDay = aquarium_days_in_month(g_clkYear, g_clkMonth);
    }
}
static void addClockMinuteStep(int delta) {
    if (delta > 0) {
        g_clkMin++;
        if (g_clkMin >= 60) {
            g_clkMin = 0;
            g_clkHour++;
            if (g_clkHour >= 24) { g_clkHour = 0; incrementClockDay(); }
        }
    } else if (delta < 0) {
        g_clkMin--;
        if (g_clkMin < 0) {
            g_clkMin = 59;
            g_clkHour--;
            if (g_clkHour < 0) { g_clkHour = 23; decrementClockDay(); }
        }
    }
}
void aquarium_add_clock_minute(int delta) {
    // Sketch addClockMinute() steps by one minute per call; loop here so a
    // larger delta from the web UI behaves the same way.
    int steps = delta < 0 ? -delta : delta;
    int dir = delta < 0 ? -1 : 1;
    for (int i = 0; i < steps; ++i) addClockMinuteStep(dir);
    // No settings_mark_dirty(): the clock is not persisted.
}
void aquarium_reset_clock_tick() {
    // Anchors the next minute tick a full 60 s after the edit (sketch
    // resetClockTick: clockLastMinuteMs = millis()).
    s_clockLastMinuteMs = s_millisMs;
}
void aquarium_update_clock(uint32_t now_ms) {
    s_millisMs = now_ms;
    if (s_clockLastMinuteMs == 0) {
        // First tick (or a reset before any now was seen): anchor here so
        // the clock never fast-forwards from a zero base.
        s_clockLastMinuteMs = now_ms;
        if (!g_clockTickValid) {
            g_clockTickValid = true;
            C6_LOG("clock start %04d-%02d-%02d %02d:%02d", g_clkYear, g_clkMonth, g_clkDay,
                   g_clkHour, g_clkMin);
        }
    }
    while (now_ms - s_clockLastMinuteMs >= 60000UL) {
        s_clockLastMinuteMs += 60000UL;
        addClockMinuteStep(1);
    }
    int sec = (int)((now_ms - s_clockLastMinuteMs) / 1000UL);
    g_clkSec = clampVal(sec, 0, 59);
    g_clockTickValid = true;
}
void aquarium_set_clock_time(int hour, int minute) {
    g_clkHour = clampVal(hour, 0, 23);
    g_clkMin = clampVal(minute, 0, 59);
    aquarium_reset_clock_tick();
    // No settings_mark_dirty(): the clock is not persisted.
}

// ---- Clock text formatting (sketch, verbatim) ----
static void formatClockDisplay(char* out, size_t outCap) {
    static const char* monthNames[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int month = clampVal(g_clkMonth, 1, 12);
    if (g_settings.clockUse24Hour) {
        snprintf(out, outCap, "%s %02d  %02d:%02d", monthNames[month - 1], g_clkDay, g_clkHour, g_clkMin);
    } else {
        int h = g_clkHour % 12;
        if (h == 0) h = 12;
        snprintf(out, outCap, "%s %02d  %d:%02d %s", monthNames[month - 1], g_clkDay, h, g_clkMin,
                 g_clkHour < 12 ? "AM" : "PM");
    }
}
static void formatClockTimeOnly(char* out, size_t outCap, bool includeMeridiem) {
    if (g_settings.clockUse24Hour) {
        snprintf(out, outCap, "%02d:%02d", g_clkHour, g_clkMin);
    } else {
        int h = g_clkHour % 12;
        if (h == 0) h = 12;
        if (includeMeridiem) {
            snprintf(out, outCap, "%d:%02d %s", h, g_clkMin, g_clkHour < 12 ? "am" : "pm");
        } else {
            snprintf(out, outCap, "%d:%02d", h, g_clkMin);
        }
    }
}
static const AsciiClockFont& currentAsciiClockFont() {
    int idx = clampVal((int)g_settings.asciiClockFontIndex, 0, ASCII_CLOCK_FONT_COUNT - 1);
    return kAsciiClockFonts[idx];
}
static const AsciiClockGlyph& asciiClockGlyphFor(const AsciiClockFont& font, char c) {
    for (int i = 0; i < font.glyphCount; ++i) {
        if (font.glyphs[i].c == c) return font.glyphs[i];
    }
    return font.glyphs[font.glyphCount - 1];  // Space
}
static int asciiClockGlyphWidth(const AsciiClockFont& font, const AsciiClockGlyph& glyph) {
    int width = 1;
    for (int row = 0; row < font.rowCount; ++row) {
        const char* glyphRow = glyph.rows[row] ? glyph.rows[row] : "";
        int rowWidth = (int)strlen(glyphRow);
        if (rowWidth > width) width = rowWidth;
    }
    return width;
}
static int asciiClockTextCols(const char* text, const AsciiClockFont& font) {
    int cols = 0;
    for (size_t i = 0; text[i] != '\0'; ++i) {
        if (i > 0) cols += font.glyphGap;
        cols += asciiClockGlyphWidth(font, asciiClockGlyphFor(font, text[i]));
    }
    return cols;
}
static void appendAsciiClockGlyphRow(char* out, size_t outCap, const AsciiClockFont& font,
                                     const AsciiClockGlyph& glyph, int row) {
    int width = asciiClockGlyphWidth(font, glyph);
    const char* glyphRow = glyph.rows[row] ? glyph.rows[row] : "";
    int rowLen = (int)strlen(glyphRow);
    for (int col = 0; col < width; ++col) {
        appendCharSafe(out, outCap, col < rowLen ? glyphRow[col] : ' ');
    }
}
static char mirroredClockChar(char c) {
    switch (c) {
        case '/': return '\\';
        case '\\': return '/';
        case '(': return ')';
        case ')': return '(';
        case '[': return ']';
        case ']': return '[';
        case '{': return '}';
        case '}': return '{';
        case '<': return '>';
        case '>': return '<';
        default: return c;
    }
}
static void mirrorClockTextInPlace(char* text) {
    int len = (int)strlen(text);
    for (int i = 0; i < len / 2; ++i) {
        char left = mirroredClockChar(text[i]);
        char right = mirroredClockChar(text[len - 1 - i]);
        text[i] = right;
        text[len - 1 - i] = left;
    }
    if (len % 2 == 1) text[len / 2] = mirroredClockChar(text[len / 2]);
}
static uint16_t currentSmallClockTextColor() {
    return g_settings.smallClockRainbow ? activeRainbowColor() : g_settings.smallClockColor;
}
static uint16_t currentAsciiClockTextColor() {
    return g_settings.asciiClockRainbow ? activeRainbowColor() : g_settings.asciiClockColor;
}
// settings.h clockDisplayStyle (sketch enum): 0 small text, 1 ASCII art.
static bool smallClockShown() {
    return g_settings.clockVisible && g_settings.clockDisplayStyle == 0;
}
static bool asciiClockShown() {
    return g_settings.clockVisible && g_settings.clockDisplayStyle == 1;
}

// ---- Background / Auto Sky ----
static bool backgroundUsesGradientColor() {
    return g_settings.backgroundStyle == 1 || g_settings.backgroundStyle == 2;  // DITHERED / SMOOTH
}
static uint16_t blendRgb565(uint16_t a, uint16_t b, int t, int span) {
    if (span <= 0) return b;
    t = clampVal(t, 0, span);
    int r = r8From565(a) + ((r8From565(b) - r8From565(a)) * t) / span;
    int g = g8From565(a) + ((g8From565(b) - g8From565(a)) * t) / span;
    int bl = b8From565(a) + ((b8From565(b) - b8From565(a)) * t) / span;
    return rgb565From888i(r, g, bl);
}
static uint16_t autoSkyColorForSecond(int secondOfDay) {
    static const int kSunriseSecond = 6 * 3600;
    static const int kDaySecond = 9 * 3600;
    static const int kSunsetSecond = 18 * 3600;
    static const int kNightSecond = 21 * 3600;
    static const int kDaySeconds = 24 * 3600;
    secondOfDay = clampVal(secondOfDay, 0, kDaySeconds - 1);
    if (secondOfDay < kSunriseSecond) {
        return blendRgb565(g_settings.autoSkyNightColor, g_settings.autoSkySunriseColor,
                           secondOfDay + kDaySeconds - kNightSecond,
                           kDaySeconds - kNightSecond + kSunriseSecond);
    }
    if (secondOfDay < kDaySecond) {
        return blendRgb565(g_settings.autoSkySunriseColor, g_settings.autoSkyDayColor,
                           secondOfDay - kSunriseSecond, kDaySecond - kSunriseSecond);
    }
    if (secondOfDay < kSunsetSecond) {
        return blendRgb565(g_settings.autoSkyDayColor, g_settings.autoSkySunsetColor,
                           secondOfDay - kDaySecond, kSunsetSecond - kDaySecond);
    }
    if (secondOfDay < kNightSecond) {
        return blendRgb565(g_settings.autoSkySunsetColor, g_settings.autoSkyNightColor,
                           secondOfDay - kSunsetSecond, kNightSecond - kSunsetSecond);
    }
    return blendRgb565(g_settings.autoSkyNightColor, g_settings.autoSkySunriseColor,
                       secondOfDay - kNightSecond, kDaySeconds - kNightSecond + kSunriseSecond);
}
static uint16_t currentAutoSkyColor() {
    uint32_t secondsIntoMinute =
        (s_millisMs >= s_clockLastMinuteMs) ? ((s_millisMs - s_clockLastMinuteMs) / 1000UL) : 0UL;
    if (secondsIntoMinute > 59UL) secondsIntoMinute = 59UL;
    return autoSkyColorForSecond(g_clkHour * 3600 + g_clkMin * 60 + (int)secondsIntoMinute);
}
static uint16_t activeBackgroundGradientColor() {
    if (g_settings.autoSkyEnabled) return s_autoSkyGradientColor;
    return g_settings.backgroundRainbowEnabled ? s_backgroundRainbowColor
                                               : g_settings.backgroundGradientColor;
}
void aquarium_service_auto_sky(uint32_t now_ms) {
    s_millisMs = now_ms;
    if (!g_settings.autoSkyEnabled) return;
    uint16_t nextColor = currentAutoSkyColor();
    if (nextColor == s_autoSkyGradientColor) return;
    s_autoSkyGradientColor = nextColor;
    invalidateBackgroundGradientCache();
    // applyAmbientLight() is a no-op on C6 (no RGB LED); see lighting section.
}
void aquarium_service_background_rainbow(uint32_t now_ms) {
    s_aquariumNowMs = now_ms;
    if (!g_settings.backgroundRainbowEnabled) return;
    if (s_backgroundRainbowColor != 0 &&
        now_ms - s_lastBackgroundRainbowUpdateMs < BACKGROUND_RAINBOW_UPDATE_MS) return;
    uint16_t nextColor = rainbowColorAtMs(now_ms);
    s_lastBackgroundRainbowUpdateMs = now_ms;
    if (nextColor == s_backgroundRainbowColor) return;
    s_backgroundRainbowColor = nextColor;
    invalidateBackgroundGradientCache();
    // applyAmbientLight() is a no-op on C6 (no RGB LED); see lighting section.
}
void aquarium_cycle_background_style() {
    int cur = 1;  // DITHERED fallback, as in the sketch's backgroundCycleIndex()
    for (int i = 0; i < 4; ++i) {
        if (BACKGROUND_CYCLE_STYLES[i] == (int)g_settings.backgroundStyle) { cur = i; break; }
    }
    int next = cur + 1;
    if (next >= 4) next -= 4;
    g_settings.backgroundStyle = (uint8_t)BACKGROUND_CYCLE_STYLES[next];
    if (g_settings.autoSkyEnabled && !backgroundUsesGradientColor()) {
        g_settings.autoSkyEnabled = false;
    }
    invalidateBackgroundGradientCache();
    settings_mark_dirty();
}

// ---- Pixel flowers ----
static void rebuildPixelFlowerGeometry() {
    if (!s_flowerGeometryDirty) return;
    for (int flowerIndex = 0; flowerIndex < PIXEL_FLOWER_COUNT; ++flowerIndex) {
        const PixelFlowerSpec& flower = g_settings.pixelFlowers[flowerIndex];
        for (int i = 0; i <= PIXEL_FLOWER_SEGMENTS; ++i) {
            float theta = flower.rotation + (6.28318f * i) / PIXEL_FLOWER_SEGMENTS;
            float petal = 0.5f + 0.5f * sinf(theta * 5.0f);
            float r = flower.radius * (0.58f + 0.42f * petal);
            s_flowerPoints[flowerIndex][i].x = (int16_t)(flower.cx + (int)(cosf(theta) * r));
            s_flowerPoints[flowerIndex][i].y = (int16_t)(flower.cy + (int)(sinf(theta) * r));
        }
    }
    s_flowerGeometryDirty = false;
}
static void drawThickLine(Sprite& s, int x0, int y0, int x1, int y1, uint16_t color) {
    s.drawLine(x0, y0, x1, y1, color);
    s.drawLine(x0 + 1, y0, x1 + 1, y1, color);
    s.drawLine(x0, y0 + 1, x1, y1 + 1, color);
    s.drawLine(x0 - 1, y0, x1 - 1, y1, color);
    s.drawLine(x0, y0 - 1, x1, y1 - 1, color);
}
static void drawPixelFlower(Sprite& s, int flowerIndex, uint16_t color) {
    for (int i = 1; i <= PIXEL_FLOWER_SEGMENTS; ++i) {
        const PixelFlowerPoint& prev = s_flowerPoints[flowerIndex][i - 1];
        const PixelFlowerPoint& point = s_flowerPoints[flowerIndex][i];
        drawThickLine(s, prev.x, prev.y, point.x, point.y, color);
    }
}
static void drawFlowerBackground(Sprite& s) {
    s.fillSprite(TFT_BLACK);
    rebuildPixelFlowerGeometry();
    for (int i = 0; i < PIXEL_FLOWER_COUNT; ++i) {
        drawPixelFlower(s, i, g_settings.pixelFlowers[i].color);
    }
}
static void drawCachedTopGradientBackground(Sprite& s, int style, uint16_t topColor,
                                            int ditherPattern, int ditherScale, int ditherAmplitude) {
    if (s_gradientBandCacheStyle != style || s_gradientBandCacheColor != topColor) {
        buildGradientColorsFromTop(topColor, s_activeGradientColors, kGradientStopCount);
        buildGradientBandCache(s_activeGradientColors, kGradientStops, kGradientStopCount,
                               ditherPattern, ditherScale, ditherAmplitude);
        s_gradientBandCacheStyle = style;
        s_gradientBandCacheColor = topColor;
    }
    s.fillSprite(TFT_BLACK);
    s.pushImage(0, 0, SCREEN_W, BACKGROUND_GRADIENT_H, s_gradientBand);
}
static void drawBackground(Sprite& s) {
    switch (g_settings.backgroundStyle) {
        case 0:  // BLACK
            s.fillSprite(TFT_BLACK);
            break;
        case 1:  // DITHERED: Bayer ordered dither, scale 4, amplitude 28
            drawCachedTopGradientBackground(s, 1, activeBackgroundGradientColor(),
                                            GRADIENT_DITHER_ORDERED, 4, 28);
            break;
        case 2:  // SMOOTH: no dither
            drawCachedTopGradientBackground(s, 2, activeBackgroundGradientColor(),
                                            GRADIENT_DITHER_NONE, 1, 0);
            break;
        case 3:  // FLOWERS
            drawFlowerBackground(s);
            break;
        default:
            s.fillSprite(TFT_BLACK);
            break;
    }
}

// ---- Lighting / light schedule ----
// settings.h lightScheduleDimmingMode (sketch enum): 0 NONE, 1 LCD,
// 2 AMBIENT, 3 BOTH. Ambient is a no-op on C6 either way, so modes 1 and 3
// differ only in the (unobservable) ambient path.
static bool lightScheduleControlsLcd() {
    return g_settings.lightScheduleEnabled &&
           (g_settings.lightScheduleDimmingMode == 1 ||
            g_settings.lightScheduleDimmingMode == 3);
}
static bool lightScheduleControlsAmbient() {
    return g_settings.lightScheduleEnabled &&
           (g_settings.lightScheduleDimmingMode == 2 ||
            g_settings.lightScheduleDimmingMode == 3);
}
static int lightScheduleSecondOfDay(uint32_t now) {
    uint32_t secondsIntoMinute =
        (now >= s_clockLastMinuteMs) ? ((now - s_clockLastMinuteMs) / 1000UL) : 0UL;
    if (secondsIntoMinute > 59UL) secondsIntoMinute = 59UL;
    return g_clkHour * 3600 + g_clkMin * 60 + (int)secondsIntoMinute;
}
static int lightScheduleBaseScalePercent(uint32_t now) {
    if (!g_settings.lightScheduleEnabled || g_settings.lightScheduleDimmingMode == 0) return 100;
    const int daySeconds = 86400;
    int nowSecond = lightScheduleSecondOfDay(now);
    int startSecond = clampVal((int)g_settings.lightScheduleStartHour, 0, 23) * 3600;
    int endSecond = clampVal((int)g_settings.lightScheduleEndHour, 0, 23) * 3600;
    if (startSecond == endSecond) return 100;
    int windowSeconds = endSecond - startSecond;
    if (windowSeconds <= 0) windowSeconds += daySeconds;
    int positionSeconds = nowSecond - startSecond;
    if (positionSeconds < 0) positionSeconds += daySeconds;
    int dimSeconds = clampVal((int)g_settings.lightScheduleDimMinutes, 1, 60) * 60;
    if (positionSeconds >= windowSeconds) {
        int secondsUntilStart = startSecond - nowSecond;
        if (secondsUntilStart < 0) secondsUntilStart += daySeconds;
        if (secondsUntilStart >= dimSeconds) return 0;
        return clampVal(((dimSeconds - secondsUntilStart) * 100) / dimSeconds, 0, 100);
    }
    int scale = 100;
    int secondsUntilEnd = windowSeconds - positionSeconds;
    if (secondsUntilEnd < dimSeconds) {
        scale = scale < (secondsUntilEnd * 100) / dimSeconds ? scale : (secondsUntilEnd * 100) / dimSeconds;
    }
    return clampVal(scale, 0, 100);
}
static int lightScheduleWakeScalePercent(uint32_t now) {
    // No touch on C6, so the 60 s touch-wake window is never armed.
    (void)now;
    return 0;
}
static int lightScheduleScalePercent(uint32_t now) {
    int base = lightScheduleBaseScalePercent(now);
    int wake = lightScheduleWakeScalePercent(now);
    return base > wake ? base : wake;
}
static int scheduledLcdBrightness(uint32_t now) {
    int brightness = clampVal(g_settings.lcdBacklightBrightness,
                              MIN_LCD_BACKLIGHT_BRIGHTNESS, MAX_LCD_BACKLIGHT_BRIGHTNESS);
    if (!lightScheduleControlsLcd()) return brightness;
    int scheduledBrightness = (brightness * lightScheduleScalePercent(now)) / 100;
    // Sketch floors at 35% while a light panel is open; there are no panels
    // on C6, so the guard is never active.
    return clampVal(scheduledBrightness, 0, MAX_LCD_BACKLIGHT_BRIGHTNESS);
}
static int scheduledAmbientBrightness(uint32_t now) {
    int brightness = clampVal(g_settings.ambientLightBrightness,
                              MIN_AMBIENT_BRIGHTNESS, MAX_AMBIENT_BRIGHTNESS);
    if (!lightScheduleControlsAmbient()) return brightness;
    return clampVal((brightness * lightScheduleScalePercent(now)) / 100, 0, MAX_AMBIENT_BRIGHTNESS);
}
static uint16_t activeAmbientLightColor() {
    if (g_settings.ambientLightLinkedToBackground) return activeBackgroundGradientColor();
    return g_settings.ambientLightRainbowEnabled ? activeRainbowColor() : g_settings.ambientLightColor;
}
void aquarium_apply_lcd_backlight() {
    g_settings.lcdBacklightBrightness =
        clampVal(g_settings.lcdBacklightBrightness,
                 MIN_LCD_BACKLIGHT_BRIGHTNESS, MAX_LCD_BACKLIGHT_BRIGHTNESS);
    int dutyPercent = scheduledLcdBrightness(s_millisMs);
    display_set_backlight_duty(dutyPercent);
}
static void applyAmbientLight() {
    // No RGB LED on this board: the sketch's ambient pins are all -1, so the
    // writes were already no-ops. Keep the colour/brightness computation so
    // the settings stay meaningful, but drive nothing.
    g_settings.ambientLightBrightness =
        clampVal(g_settings.ambientLightBrightness, MIN_AMBIENT_BRIGHTNESS, MAX_AMBIENT_BRIGHTNESS);
    uint16_t color = activeAmbientLightColor();
    int scale = g_settings.ambientLightEnabled ? scheduledAmbientBrightness(s_millisMs) : 0;
    (void)(r8From565(color) * scale / 100);
    (void)(g8From565(color) * scale / 100);
    (void)(b8From565(color) * scale / 100);
}
void aquarium_apply_lighting() {
    aquarium_apply_lcd_backlight();
    applyAmbientLight();
}
void aquarium_service_light_schedule(uint32_t now_ms) {
    s_millisMs = now_ms;
    if (now_ms - s_lastLightScheduleServiceMs < LIGHT_SCHEDULE_SERVICE_MS) return;
    s_lastLightScheduleServiceMs = now_ms;
    aquarium_apply_lighting();
}
void aquarium_attach_lighting() {
    // The display layer owns the backlight PWM (GPIO22); there is no ambient
    // LED to attach on C6. Just apply the current outputs.
    aquarium_apply_lighting();
}

// ---- Fish mirrors / glyph metrics ----
static char mirrorAsciiBracket(char c) {
    switch (c) {
        case '>': return '<';
        case '<': return '>';
        case '(': return ')';
        case ')': return '(';
        case '{': return '}';
        case '}': return '{';
        case '[': return ']';
        case ']': return '[';
        default: return c;
    }
}
static bool buildMirroredGlyph(const char* right, char* leftOut, size_t outCap) {
    size_t n = strlen(right);
    if (n == 0 || n + 1 > outCap) return false;
    for (size_t i = 0; i < n; ++i) {
        unsigned char u = static_cast<unsigned char>(right[i]);
        if (u < 32 || u > 126) return false;
        leftOut[i] = mirrorAsciiBracket(right[n - 1 - i]);
    }
    leftOut[n] = '\0';
    return true;
}
static void initFishMirrors() {
    for (int i = 0; i < GLYPH_COUNT; ++i) {
        if (!buildMirroredGlyph(kFishSpecies[i].right, s_fishMirroredLeft[i], kFishGlyphBuf)) {
            strncpy(s_fishMirroredLeft[i], kFishSpecies[i].right, kFishGlyphBuf - 1);
            s_fishMirroredLeft[i][kFishGlyphBuf - 1] = '\0';
        }
    }
}
static void cacheGlyphMetrics(const char* txt, uint8_t& lenOut, int16_t& widthOut, int16_t offsetsOut[]) {
    char prefix[kFishGlyphBuf];
    size_t len = strlen(txt);
    if (len >= kFishGlyphBuf) len = kFishGlyphBuf - 1;
    for (size_t c = 0; c < len; ++c) {
        memcpy(prefix, txt, c);
        prefix[c] = '\0';
        offsetsOut[c] = (int16_t)s_canvas->textWidth(prefix);
    }
    lenOut = (uint8_t)len;
    widthOut = (int16_t)s_canvas->textWidth(txt);
}
static void initFishGlyphMetrics() {
    for (int i = 0; i < GLYPH_COUNT; ++i) {
        cacheGlyphMetrics(kFishSpecies[i].right, s_fishGlyphLenRight[i], s_fishGlyphWidthRight[i],
                          s_fishGlyphOffsetRight[i]);
        cacheGlyphMetrics(s_fishMirroredLeft[i], s_fishGlyphLenLeft[i], s_fishGlyphWidthLeft[i],
                          s_fishGlyphOffsetLeft[i]);
    }
}
static const char* fishGlyphDrawing(const Fish& f) {
    return (f.vx >= 0.0f) ? kFishSpecies[f.type].right : s_fishMirroredLeft[f.type];
}
static int fishVisualWidth(const Fish& f) {
    if (f.visualWidth > 0) return f.visualWidth;
    return (int)strlen(fishGlyphDrawing(f)) * 12;  // Font 2 fallback before metrics init
}
static uint8_t fishGlyphLength(const Fish& f) {
    return (f.vx >= 0.0f) ? s_fishGlyphLenRight[f.type] : s_fishGlyphLenLeft[f.type];
}
static const int16_t* fishGlyphOffsets(const Fish& f) {
    return (f.vx >= 0.0f) ? s_fishGlyphOffsetRight[f.type] : s_fishGlyphOffsetLeft[f.type];
}
static int activeFishLimit() {
    return clampVal(g_settings.fishTargetCount, 0, MAX_FISH_POOL);
}
static int activeBubbleLimit() {
    return clampVal(g_settings.bubbleTargetCount, 0, MAX_BUBBLES);
}

// ---- Flakes / bubbles / fish populations ----
static void noteFeedPelletSpawned() {
    bool crossedThreshold = false;
    if (g_settings.cthulhuFeedPelletCount < CTHULHU_FEED_PELLET_THRESHOLD) {
        g_settings.cthulhuFeedPelletCount++;
        crossedThreshold = (g_settings.cthulhuFeedPelletCount >= CTHULHU_FEED_PELLET_THRESHOLD);
    }
    if (crossedThreshold) settings_mark_dirty();
    if (g_settings.cthulhuFeedPelletCount >= CTHULHU_FEED_PELLET_THRESHOLD && !s_octopus.active) {
        uint32_t soon = s_aquariumNowMs + (uint32_t)randRangeInt(6000, 18000);
        if (s_octopus.nextSpawnMs == 0 || (int32_t)(soon - s_octopus.nextSpawnMs) < 0) {
            s_octopus.nextSpawnMs = soon;
        }
    }
}
void aquarium_spawn_flake(float x, float y) {
    for (int i = 0; i < MAX_FLAKES; i++) {
        if (!s_flakes[i].active) {
            s_flakes[i].active = true;
            s_flakes[i].x = x;
            s_flakes[i].y = y;
            s_flakes[i].vy = frand(22.0f, 48.0f);
            s_flakes[i].color = randomFoodColor();
            noteFeedPelletSpawned();
            return;
        }
    }
}
static float randomFishDepthBrightness() {
    int roll = randRangeInt(0, 100);
    if (roll < 28) return frand(0.48f, 0.64f);
    if (roll < 70) return frand(0.66f, 0.84f);
    return frand(0.88f, 1.0f);
}
static void refreshFishRenderColor(Fish& f) {
    f.renderColor = scaleRgb565(f.displayColor, f.depthBrightness);
}
static void refreshFishDepth(Fish& f) {
    f.depthBrightness = randomFishDepthBrightness();
    refreshFishRenderColor(f);
}
static void activateFish(Fish& f, bool activeNow) {
    f.active = activeNow;
    if (!activeNow) return;
    f.type = randRangeInt(0, GLYPH_COUNT);
    int rightWidth = s_fishGlyphWidthRight[f.type];
    int leftWidth = s_fishGlyphWidthLeft[f.type];
    f.visualWidth = (rightWidth > leftWidth) ? rightWidth : leftWidth;
    if (f.visualWidth <= 0) f.visualWidth = (int)strlen(kFishSpecies[f.type].right) * 12;
    f.displayColor = kFishSpecies[f.type].baseColor;
    if (randRangeInt(0, 100) < 20) {
        f.displayColor = kAltFishColors[randRangeInt(0, kAltFishColorCount)];
    }
    refreshFishDepth(f);
    f.x = frand(-42, SCREEN_W + 12);
    f.y = frand(20, SEA_LEVEL_Y - 10);
    f.vx = frand(-1.0f, 1.0f);
    f.vy = frand(-0.5f, 0.5f);
    f.speed = frand(14.0f, 30.0f);
    f.phase = frand(0.0f, 6.28318f);
    f.wanderBias = frand(0.4f, 1.3f);
}
static void applyFishPopulation() {
    g_settings.fishTargetCount = clampVal(g_settings.fishTargetCount, MIN_FISH, MAX_FISH);
    for (int i = 0; i < MAX_FISH_POOL; i++) {
        bool shouldBeActive = (i < g_settings.fishTargetCount);
        if (shouldBeActive && !s_fishPool[i].active) activateFish(s_fishPool[i], true);
        if (!shouldBeActive && s_fishPool[i].active) s_fishPool[i].active = false;
    }
}
static bool fishSpawnClear(int fishIndex, float x, float y, float minGapX, float minGapY) {
    Fish& f = s_fishPool[fishIndex];
    float centerX = x + f.visualWidth * 0.5f;
    float centerY = y + FISH_CENTER_Y_OFFSET;
    int fishCount = activeFishLimit();
    for (int i = 0; i < fishCount; ++i) {
        if (i == fishIndex || !s_fishPool[i].active) continue;
        Fish& other = s_fishPool[i];
        float otherCenterX = other.x + other.visualWidth * 0.5f;
        float otherCenterY = other.y + FISH_CENTER_Y_OFFSET;
        if (fabsf(otherCenterX - centerX) < minGapX && fabsf(otherCenterY - centerY) < minGapY) return false;
    }
    return true;
}
static void spreadInitialFishLayout() {
    int fishCount = activeFishLimit();
    float minGapX = FISH_AVOID_RADIUS_X * 0.92f;
    float minGapY = FISH_AVOID_RADIUS_Y * 1.05f;
    for (int i = 0; i < fishCount; ++i) {
        Fish& f = s_fishPool[i];
        if (!f.active) continue;
        float bestX = f.x;
        float bestY = f.y;
        bool placed = false;
        for (int attempt = 0; attempt < 80; ++attempt) {
            float candidateX = frand(10.0f, SCREEN_W - f.visualWidth - 10.0f);
            float candidateY = frand(18.0f, SEA_LEVEL_Y - 18.0f);
            bestX = candidateX;
            bestY = candidateY;
            if (fishSpawnClear(i, candidateX, candidateY, minGapX, minGapY)) {
                placed = true;
                break;
            }
        }
        f.x = bestX;
        f.y = bestY;
        if (!placed) {
            f.y = clampVal(f.y + frand(-8.0f, 8.0f), 18.0f, (float)SEA_LEVEL_Y - 18.0f);
        }
        f.vx = (randRangeInt(0, 100) < 50) ? -1.0f : 1.0f;
        f.vy = frand(-0.22f, 0.22f);
    }
}
static void resetBubble(Bubble& b, bool spreadOut) {
    b.active = true;
    b.baseX = frand(8.0f, SCREEN_W - 8.0f);
    b.x = b.baseX;
    b.y = spreadOut ? frand(4.0f, SCREEN_H + 48.0f) : frand(SCREEN_H - 4.0f, SCREEN_H + 48.0f);
    b.vy = frand(12.0f, 28.0f);
    b.phase = frand(0.0f, 6.28318f);
    b.swayAmp = frand(2.0f, 7.0f);
    b.color = randomBubbleColor();
}
static void applyBubblePopulation(bool spreadNew) {
    g_settings.bubbleTargetCount = clampVal(g_settings.bubbleTargetCount, MIN_BUBBLES, MAX_BUBBLES);
    for (int i = 0; i < MAX_BUBBLES; i++) {
        bool shouldBeActive = (i < g_settings.bubbleTargetCount);
        if (shouldBeActive && !s_bubbles[i].active) resetBubble(s_bubbles[i], spreadNew);
        if (!shouldBeActive && s_bubbles[i].active) s_bubbles[i].active = false;
    }
}
void aquarium_update_flakes(float dt) {
    // s_aquariumNowMs is the frame-start real time (the service/creature
    // updates set it from now_ms each frame); it is not an accumulator.
    float t = aquariumTimeSec();
    for (int i = 0; i < MAX_FLAKES; i++) {
        if (!s_flakes[i].active) continue;
        s_flakes[i].y += s_flakes[i].vy * dt;
        s_flakes[i].x += sinf(t * 1.2f + i) * 8.0f * dt;
        if (s_flakes[i].y > SEA_LEVEL_Y) s_flakes[i].active = false;
    }
}
void aquarium_update_bubbles(float dt) {
    float t = aquariumTimeSec();
    int bubbleCount = activeBubbleLimit();
    for (int i = 0; i < bubbleCount; i++) {
        if (!s_bubbles[i].active) continue;
        s_bubbles[i].y -= s_bubbles[i].vy * dt;
        s_bubbles[i].x = s_bubbles[i].baseX + sinf(t * 1.8f + s_bubbles[i].phase) * s_bubbles[i].swayAmp;
        if (s_bubbles[i].y < -10.0f) resetBubble(s_bubbles[i], false);
    }
}
static int closestFlakeForFish(const Fish& f, float maxDist) {
    int best = -1;
    float bestD2 = maxDist * maxDist;
    for (int i = 0; i < MAX_FLAKES; i++) {
        if (!s_flakes[i].active) continue;
        float dx = s_flakes[i].x - f.x;
        float dy = s_flakes[i].y - f.y;
        float d2 = dx * dx + dy * dy;
        if (d2 < bestD2) { bestD2 = d2; best = i; }
    }
    return best;
}

// ---- Creature steering / push-out (elliptical repulsion, sketch verbatim) ----
static void steerFishAway(Fish& f, float fishCenterX, float fishCenterY,
                          float creatureCenterX, float creatureCenterY,
                          float radiusX, float radiusY, float strength, float dt) {
    float dx = fishCenterX - creatureCenterX;
    float dy = fishCenterY - creatureCenterY;
    float sx = dx / radiusX;
    float sy = dy / radiusY;
    float scaledD2 = sx * sx + sy * sy;
    if (scaledD2 <= 0.0001f || scaledD2 >= 1.0f) return;
    float dist = sqrtf(dx * dx + dy * dy) + 0.0001f;
    float push = 1.0f - scaledD2;
    push *= push;
    f.vx += (dx / dist) * push * strength * dt;
    f.vy += (dy / dist) * push * strength * dt;
}
static void steerFishAwayFromOctopus(Fish& f, float cx, float cy, float dt) {
    if (!s_octopus.active) return;
    float rx = s_octopus.cthulhu ? OCTOPUS_FISH_AVOID_RADIUS_X * CTHULHU_FISH_AVOID_RADIUS_SCALE
                                 : OCTOPUS_FISH_AVOID_RADIUS_X;
    float ry = s_octopus.cthulhu ? OCTOPUS_FISH_AVOID_RADIUS_Y * CTHULHU_FISH_AVOID_RADIUS_SCALE
                                 : OCTOPUS_FISH_AVOID_RADIUS_Y;
    float st = s_octopus.cthulhu ? OCTOPUS_FISH_AVOID_STRENGTH * CTHULHU_FISH_AVOID_STRENGTH_SCALE
                                 : OCTOPUS_FISH_AVOID_STRENGTH;
    steerFishAway(f, cx, cy, s_octopus.x, s_octopus.y + OCTOPUS_CENTER_Y_OFFSET, rx, ry, st, dt);
}
static void steerFishAwayFromSeahorse(Fish& f, float cx, float cy, float dt) {
    if (!s_seahorse.active) return;
    steerFishAway(f, cx, cy, s_seahorse.x + SEAHORSE_CENTER_X_OFFSET,
                  s_seahorse.y + SEAHORSE_CENTER_Y_OFFSET,
                  SEAHORSE_FISH_AVOID_RADIUS_X, SEAHORSE_FISH_AVOID_RADIUS_Y,
                  SEAHORSE_FISH_AVOID_STRENGTH, dt);
}
static void steerFishAwayFromSnail(Fish& f, float cx, float cy, float dt) {
    if (!s_snail.active) return;
    steerFishAway(f, cx, cy, s_snail.x + SNAIL_CENTER_X_OFFSET, s_snail.y + SNAIL_CENTER_Y_OFFSET,
                  SNAIL_FISH_AVOID_RADIUS_X, SNAIL_FISH_AVOID_RADIUS_Y,
                  SNAIL_FISH_AVOID_STRENGTH, dt);
}
static void steerFishAwayFromJellyfish(Fish& f, float cx, float cy, float dt) {
    if (!s_jellyfish.active) return;
    steerFishAway(f, cx, cy, s_jellyfish.x + JELLYFISH_CENTER_X_OFFSET,
                  s_jellyfish.y + JELLYFISH_CENTER_Y_OFFSET,
                  JELLYFISH_FISH_AVOID_RADIUS_X, JELLYFISH_FISH_AVOID_RADIUS_Y,
                  JELLYFISH_FISH_AVOID_STRENGTH, dt);
}
static void keepFishOutside(Fish& f, float creatureCenterX, float creatureCenterY,
                            float radiusX, float radiusY, float blendX, float blendY,
                            float fallbackDy) {
    float fishCenterX = f.x + f.visualWidth * 0.5f;
    float fishCenterY = f.y + FISH_CENTER_Y_OFFSET;
    float dx = fishCenterX - creatureCenterX;
    float dy = fishCenterY - creatureCenterY;
    float sx = dx / radiusX;
    float sy = dy / radiusY;
    float scaledD2 = sx * sx + sy * sy;
    if (scaledD2 >= 1.0f) return;
    if (scaledD2 <= 0.0001f) {
        dx = (f.vx >= 0.0f) ? 1.0f : -1.0f;
        dy = fallbackDy;
        scaledD2 = (dx / radiusX) * (dx / radiusX) + (dy / radiusY) * (dy / radiusY);
    }
    float scale = 1.0f / sqrtf(scaledD2);
    float targetCenterX = creatureCenterX + dx * scale;
    float targetCenterY = creatureCenterY + dy * scale;
    f.x += (targetCenterX - fishCenterX) * blendX;
    f.y += (targetCenterY - fishCenterY) * blendY;
}
static void keepFishOutsideOctopus(Fish& f) {
    if (!s_octopus.active) return;
    float rx = s_octopus.cthulhu ? OCTOPUS_FISH_CLEAR_RADIUS_X * CTHULHU_FISH_CLEAR_RADIUS_SCALE
                                 : OCTOPUS_FISH_CLEAR_RADIUS_X;
    float ry = s_octopus.cthulhu ? OCTOPUS_FISH_CLEAR_RADIUS_Y * CTHULHU_FISH_CLEAR_RADIUS_SCALE
                                 : OCTOPUS_FISH_CLEAR_RADIUS_Y;
    // Sketch fallback dy follows the vy sign (0.35 / -0.35) when the fish
    // sits exactly on the creature centre; pass it through here.
    float fishCenterX = f.x + f.visualWidth * 0.5f;
    float fishCenterY = f.y + FISH_CENTER_Y_OFFSET;
    float dx0 = fishCenterX - s_octopus.x;
    float dy0 = fishCenterY - (s_octopus.y + OCTOPUS_CENTER_Y_OFFSET);
    float d2 = (dx0 / rx) * (dx0 / rx) + (dy0 / ry) * (dy0 / ry);
    float fallbackDy = (d2 <= 0.0001f) ? ((f.vy >= 0.0f) ? 0.35f : -0.35f) : 0.35f;
    keepFishOutside(f, s_octopus.x, s_octopus.y + OCTOPUS_CENTER_Y_OFFSET, rx, ry, 0.55f, 0.55f, fallbackDy);
}
static void keepFishOutsideSeahorse(Fish& f) {
    if (!s_seahorse.active) return;
    float fishCenterX = f.x + f.visualWidth * 0.5f;
    float fishCenterY = f.y + FISH_CENTER_Y_OFFSET;
    float dx0 = fishCenterX - (s_seahorse.x + SEAHORSE_CENTER_X_OFFSET);
    float dy0 = fishCenterY - (s_seahorse.y + SEAHORSE_CENTER_Y_OFFSET);
    float d2 = (dx0 / SEAHORSE_FISH_CLEAR_RADIUS_X) * (dx0 / SEAHORSE_FISH_CLEAR_RADIUS_X) +
               (dy0 / SEAHORSE_FISH_CLEAR_RADIUS_Y) * (dy0 / SEAHORSE_FISH_CLEAR_RADIUS_Y);
    float fallbackDy = (d2 <= 0.0001f) ? ((f.vy >= 0.0f) ? 0.35f : -0.35f) : 0.35f;
    keepFishOutside(f, s_seahorse.x + SEAHORSE_CENTER_X_OFFSET,
                    s_seahorse.y + SEAHORSE_CENTER_Y_OFFSET,
                    SEAHORSE_FISH_CLEAR_RADIUS_X, SEAHORSE_FISH_CLEAR_RADIUS_Y,
                    0.45f, 0.45f, fallbackDy);
}
static void keepFishOutsideSnail(Fish& f) {
    if (!s_snail.active) return;
    // Sketch: x blend 0.35, y blend 0.55, fallback dy -0.45 (spec §4.2 said
    // 0.35 for both -- the sketch wins).
    keepFishOutside(f, s_snail.x + SNAIL_CENTER_X_OFFSET, s_snail.y + SNAIL_CENTER_Y_OFFSET,
                    SNAIL_FISH_CLEAR_RADIUS_X, SNAIL_FISH_CLEAR_RADIUS_Y,
                    0.35f, 0.55f, -0.45f);
}
static void keepFishOutsideJellyfish(Fish& f) {
    if (!s_jellyfish.active) return;
    float fishCenterX = f.x + f.visualWidth * 0.5f;
    float fishCenterY = f.y + FISH_CENTER_Y_OFFSET;
    float dx0 = fishCenterX - (s_jellyfish.x + JELLYFISH_CENTER_X_OFFSET);
    float dy0 = fishCenterY - (s_jellyfish.y + JELLYFISH_CENTER_Y_OFFSET);
    float d2 = (dx0 / JELLYFISH_FISH_CLEAR_RADIUS_X) * (dx0 / JELLYFISH_FISH_CLEAR_RADIUS_X) +
               (dy0 / JELLYFISH_FISH_CLEAR_RADIUS_Y) * (dy0 / JELLYFISH_FISH_CLEAR_RADIUS_Y);
    float fallbackDy = (d2 <= 0.0001f) ? ((f.vy >= 0.0f) ? 0.55f : -0.55f) : 0.55f;
    keepFishOutside(f, s_jellyfish.x + JELLYFISH_CENTER_X_OFFSET,
                    s_jellyfish.y + JELLYFISH_CENTER_Y_OFFSET,
                    JELLYFISH_FISH_CLEAR_RADIUS_X, JELLYFISH_FISH_CLEAR_RADIUS_Y,
                    0.38f, 0.38f, fallbackDy);
}

void aquarium_update_fish(float dt) {
    const float t = aquariumTimeSec();
    int fishCount = activeFishLimit();
    float centerX[MAX_FISH_POOL];
    float centerY[MAX_FISH_POOL];
    for (int i = 0; i < fishCount; ++i) {
        Fish& f = s_fishPool[i];
        if (!f.active) continue;
        centerX[i] = f.x + f.visualWidth * 0.5f;
        centerY[i] = f.y + FISH_CENTER_Y_OFFSET;
    }
    for (int i = 0; i < fishCount; i++) {
        Fish& f = s_fishPool[i];
        if (!f.active) continue;
        // Wander
        f.vx += cosf(f.phase + t * 0.9f) * 0.45f * f.wanderBias * dt;
        f.vy += sinf(f.phase * 1.7f + t * 0.7f) * 0.22f * dt;
        // Schooling (same type within 60 px) + separation
        float avgVX = 0, avgVY = 0, cx = 0, cy = 0;
        int nearCount = 0;
        float repelX = 0.0f;
        float repelY = 0.0f;
        int repelCount = 0;
        float fCenterX = centerX[i];
        float fCenterY = centerY[i];
        for (int j = 0; j < fishCount; j++) {
            if (i == j || !s_fishPool[j].active) continue;
            Fish& n = s_fishPool[j];
            float dx = n.x - f.x;
            float dy = n.y - f.y;
            if (n.type == f.type) {
                float d2 = dx * dx + dy * dy;
                if (d2 < 3600.0f) {
                    avgVX += n.vx;
                    avgVY += n.vy;
                    cx += n.x;
                    cy += n.y;
                    nearCount++;
                }
            }
            float sdx = centerX[j] - fCenterX;
            float sdy = centerY[j] - fCenterY;
            if (sdx > SCREEN_W * 0.5f) sdx -= SCREEN_W;
            if (sdx < -SCREEN_W * 0.5f) sdx += SCREEN_W;
            float sx = sdx / FISH_AVOID_RADIUS_X;
            float sy = sdy / FISH_AVOID_RADIUS_Y;
            float scaledD2 = sx * sx + sy * sy;
            if (scaledD2 > 0.0001f && scaledD2 < 1.0f) {
                float dist = sqrtf(sdx * sdx + sdy * sdy) + 0.0001f;
                float push = 1.0f - scaledD2;
                push *= push;
                repelX -= (sdx / dist) * push;
                repelY -= (sdy / dist) * push;
                repelCount++;
            }
        }
        if (nearCount > 0) {
            avgVX /= nearCount;
            avgVY /= nearCount;
            cx /= nearCount;
            cy /= nearCount;
            f.vx += (avgVX - f.vx) * 0.45f * dt;
            f.vy += (avgVY - f.vy) * 0.25f * dt;
            f.vx += (cx - f.x) * 0.0018f;
            f.vy += (cy - f.y) * 0.0012f;
        }
        // Feed-seeking
        int fi = closestFlakeForFish(f, 140.0f);
        if (fi >= 0) {
            float dx = s_flakes[fi].x - f.x;
            float dy = s_flakes[fi].y - f.y;
            float d = sqrtf(dx * dx + dy * dy) + 0.0001f;
            f.vx += (dx / d) * 0.95f * dt;
            f.vy += (dy / d) * 0.95f * dt;
            if (d < 8.0f) s_flakes[fi].active = false;  // "eat"
        }
        steerFishAwayFromOctopus(f, fCenterX, fCenterY, dt);
        steerFishAwayFromSeahorse(f, fCenterX, fCenterY, dt);
        steerFishAwayFromSnail(f, fCenterX, fCenterY, dt);
        steerFishAwayFromJellyfish(f, fCenterX, fCenterY, dt);
        // Gentle steering separation, not hard collision.
        if (repelCount > 0) {
            f.vx += (repelX / repelCount) * FISH_AVOID_STRENGTH * dt;
            f.vy += (repelY / repelCount) * FISH_AVOID_STRENGTH * dt;
        }
        // Vertical edge avoidance only (horizontal uses wraparound)
        if (f.y < 18) f.vy += 0.8f * dt;
        if (f.y > SEA_LEVEL_Y - 8) f.vy -= 0.8f * dt;
        // Normalise velocity and apply speed
        float mag = sqrtf(f.vx * f.vx + f.vy * f.vy);
        if (mag < 0.0001f) {
            f.vx = 1.0f;
            f.vy = 0.0f;
            mag = 1.0f;
        }
        f.vx /= mag;
        f.vy /= mag;
        float fishSpeed = f.speed + sinf(t * 3.2f + f.phase) * 4.0f;
        f.x += f.vx * fishSpeed * dt;
        f.y += f.vy * fishSpeed * dt;
        keepFishOutsideOctopus(f);
        keepFishOutsideSeahorse(f);
        keepFishOutsideSnail(f);
        keepFishOutsideJellyfish(f);
        // Horizontal wrap (C6: exit as soon as fully out, plus a 4 px margin).
        int w = fishVisualWidth(f);
        float wrapPad = (float)w + 10.0f;
        if (f.x > SCREEN_W + 4.0f) {
            f.x = -wrapPad;
            refreshFishDepth(f);
        }
        if (f.x < -(float)w - 4.0f) {
            f.x = SCREEN_W + 4.0f;
            refreshFishDepth(f);
        }
        f.y = clampVal(f.y, 14.0f, (float)SEA_LEVEL_Y - 6.0f);
    }
}

// ---- Auto-feed ----
static void startAutoFeedSprinkle(uint32_t now) {
    s_autoFeedSprinkleActive = true;
    s_autoFeedSprinkleLeftToRight = (randRangeInt(0, 100) < 50);
    s_autoFeedSprinkleDropped = 0;
    s_autoFeedSprinkleNextMs = now;
    uint32_t duration = (uint32_t)randRangeInt((int)AUTO_FEED_SPRINKLE_MIN_MS,
                                               (int)AUTO_FEED_SPRINKLE_MAX_MS + 1);
    s_autoFeedSprinkleIntervalMs = duration / (AUTO_FEED_SPRINKLE_COUNT - 1);
    if (s_autoFeedSprinkleIntervalMs < 120UL) s_autoFeedSprinkleIntervalMs = 120UL;
}
static void dropNextAutoFeedFlake() {
    float progress = (float)s_autoFeedSprinkleDropped / (float)(AUTO_FEED_SPRINKLE_COUNT - 1);
    if (!s_autoFeedSprinkleLeftToRight) progress = 1.0f - progress;
    float x = 16.0f + progress * ((float)SCREEN_W - 32.0f) + frand(-5.0f, 5.0f);
    float y = frand(8.0f, 22.0f);
    aquarium_spawn_flake(clampVal(x, 10.0f, (float)SCREEN_W - 10.0f), y);
}
static void serviceAutoFeedSprinkle(uint32_t now) {
    if (!s_autoFeedSprinkleActive || !timeReached(now, s_autoFeedSprinkleNextMs)) return;
    dropNextAutoFeedFlake();
    s_autoFeedSprinkleDropped++;
    if (s_autoFeedSprinkleDropped >= AUTO_FEED_SPRINKLE_COUNT) {
        s_autoFeedSprinkleActive = false;
        return;
    }
    s_autoFeedSprinkleNextMs += s_autoFeedSprinkleIntervalMs;
    if (timeReached(now, s_autoFeedSprinkleNextMs)) {
        s_autoFeedSprinkleNextMs = now + s_autoFeedSprinkleIntervalMs;
    }
}
void aquarium_service_auto_feed(uint32_t now_ms) {
    s_aquariumNowMs = now_ms;
    int frequency = normalizeAutoFeedFrequency(g_settings.autoFeedFrequency);
    if (frequency <= 0) {
        s_nextAutoFeedMs = 0;
        s_autoFeedSprinkleActive = false;
        return;
    }
    serviceAutoFeedSprinkle(now_ms);
    if (s_nextAutoFeedMs == 0) {
        s_nextAutoFeedMs = now_ms + autoFeedIntervalMs();
        return;
    }
    if (!timeReached(now_ms, s_nextAutoFeedMs)) return;
    startAutoFeedSprinkle(now_ms);
    serviceAutoFeedSprinkle(now_ms);
    uint32_t interval = autoFeedIntervalMs();
    s_nextAutoFeedMs += interval;
    if (timeReached(now_ms, s_nextAutoFeedMs)) s_nextAutoFeedMs = now_ms + interval;
}

// ---- Creatures: spawn / update ----
// (spawn*AtCenter debug helpers from the sketch are touch-UI only and are
// not ported; the engine only uses the timed spawns below.)
static void scheduleOctopusSpawn(uint32_t now) {
    s_octopus.nextSpawnMs = now + octopusSpawnIntervalMs();
}
static bool shouldSpawnCthulhu() {
    if (g_settings.cthulhuFeedPelletCount >= CTHULHU_FEED_PELLET_THRESHOLD) {
        g_settings.cthulhuFeedPelletCount = 0;
        settings_mark_dirty();
        return true;
    }
    if (randRangeInt(0, 100) < CTHULHU_SPAWN_CHANCE_PERCENT) {
        g_settings.cthulhuFeedPelletCount = 0;
        settings_mark_dirty();
        return true;
    }
    return false;
}
static void spawnOctopus(uint32_t now) {
    bool fromLeft = (randRangeInt(0, 100) < 50);
    s_octopus.active = true;
    s_octopus.cthulhu = shouldSpawnCthulhu();
    s_octopus.vx = fromLeft ? frand(4.5f, 8.0f) : -frand(4.5f, 8.0f);
    s_octopus.x = fromLeft ? -OCTOPUS_EXIT_PAD : (SCREEN_W + OCTOPUS_EXIT_PAD);
    s_octopus.baseY = frand(36.0f, (float)SEA_LEVEL_Y - 48.0f);
    s_octopus.y = s_octopus.baseY;
    s_octopus.phase = frand(0.0f, 6.28318f);
    s_octopus.colorPhase = frand(0.0f, 6.28318f);
    scheduleOctopusSpawn(now);
}
void aquarium_update_octopus(uint32_t now_ms, float dt) {
    s_aquariumNowMs = now_ms;
    if (!s_octopus.active) {
        if (s_octopus.nextSpawnMs == 0) {
            scheduleOctopusSpawn(now_ms);
        } else if (timeReached(now_ms, s_octopus.nextSpawnMs)) {
            spawnOctopus(now_ms);
        }
        return;
    }
    float t = now_ms * 0.001f;
    s_octopus.x += s_octopus.vx * dt;
    s_octopus.y = s_octopus.baseY + sinf(t * 0.45f + s_octopus.phase) * 6.0f;
    if ((s_octopus.vx > 0.0f && s_octopus.x > SCREEN_W + OCTOPUS_EXIT_PAD) ||
        (s_octopus.vx < 0.0f && s_octopus.x < -OCTOPUS_EXIT_PAD)) {
        s_octopus.active = false;
    }
}
static void scheduleSeahorseSpawn(uint32_t now) {
    s_seahorse.nextSpawnMs = now + seahorseSpawnIntervalMs();
}
static void spawnSeahorse(uint32_t now) {
    bool fromLeft = (randRangeInt(0, 100) < 50);
    s_seahorse.active = true;
    s_seahorse.facingRight = fromLeft;
    s_seahorse.vx = fromLeft ? frand(1.6f, 2.9f) * SEAHORSE_SPEED_BOOST
                             : -frand(1.6f, 2.9f) * SEAHORSE_SPEED_BOOST;
    s_seahorse.x = fromLeft ? -SEAHORSE_EXIT_PAD : (SCREEN_W + SEAHORSE_EXIT_PAD);
    s_seahorse.baseY = frand(34.0f, (float)SEA_LEVEL_Y - 56.0f);
    s_seahorse.y = s_seahorse.baseY;
    s_seahorse.phase = frand(0.0f, 6.28318f);
    s_seahorse.finPhase = frand(0.0f, 6.28318f);
    scheduleSeahorseSpawn(now);
}
void aquarium_update_seahorse(uint32_t now_ms, float dt) {
    s_aquariumNowMs = now_ms;
    if (!s_seahorse.active) {
        if (s_seahorse.nextSpawnMs == 0) {
            scheduleSeahorseSpawn(now_ms);
        } else if (timeReached(now_ms, s_seahorse.nextSpawnMs)) {
            spawnSeahorse(now_ms);
        }
        return;
    }
    float t = now_ms * 0.001f;
    float pulse = 1.0f + sinf(t * 0.55f + s_seahorse.phase) * 0.18f;
    s_seahorse.x += s_seahorse.vx * pulse * dt;
    s_seahorse.y = s_seahorse.baseY + sinf(t * 0.82f + s_seahorse.phase) * 4.5f +
                   sinf(t * 2.15f + s_seahorse.phase * 1.7f) * 0.9f;
    if ((s_seahorse.vx > 0.0f && s_seahorse.x > SCREEN_W + SEAHORSE_EXIT_PAD) ||
        (s_seahorse.vx < 0.0f && s_seahorse.x < -SEAHORSE_EXIT_PAD)) {
        s_seahorse.active = false;
    }
}
static void scheduleSnailSpawn(uint32_t now) {
    uint32_t interval = snailSpawnIntervalMs();
    s_snail.nextSpawnMs = (interval > 0) ? now + interval : 0;
}
static void spawnSnail(uint32_t now) {
    bool fromLeft = (randRangeInt(0, 100) < 50);
    s_snail.active = true;
    s_snail.facingRight = fromLeft;
    s_snail.vx = fromLeft ? frand(2.2f, 3.7f) : -frand(2.2f, 3.7f);
    s_snail.x = fromLeft ? -SNAIL_EXIT_PAD : (SCREEN_W + SNAIL_EXIT_PAD);
    s_snail.y = SCREEN_H - 15.0f;
    s_snail.phase = frand(0.0f, 6.28318f);
    scheduleSnailSpawn(now);
}
void aquarium_update_snail(uint32_t now_ms, float dt) {
    s_aquariumNowMs = now_ms;
    if (!s_snail.active) {
        if (normalizeCreatureFrequency(g_settings.snailFrequency) <= 0) {
            s_snail.nextSpawnMs = 0;
            return;
        }
        if (s_snail.nextSpawnMs == 0) {
            scheduleSnailSpawn(now_ms);
        } else if (timeReached(now_ms, s_snail.nextSpawnMs)) {
            spawnSnail(now_ms);
        }
        return;
    }
    float t = now_ms * 0.001f;
    float scoot = 1.0f + sinf(t * 2.2f + s_snail.phase) * 0.18f;
    s_snail.x += s_snail.vx * scoot * dt;
    s_snail.y = SCREEN_H - 15.0f;
    if ((s_snail.vx > 0.0f && s_snail.x > SCREEN_W + SNAIL_EXIT_PAD) ||
        (s_snail.vx < 0.0f && s_snail.x < -SNAIL_EXIT_PAD)) {
        s_snail.active = false;
    }
}
static void scheduleJellyfishSpawn(uint32_t now) {
    uint32_t interval = jellyfishSpawnIntervalMs();
    s_jellyfish.nextSpawnMs = (interval > 0) ? now + interval : 0;
}
static void spawnJellyfish(uint32_t now) {
    bool fromLeft = (randRangeInt(0, 100) < 50);
    s_jellyfish.active = true;
    s_jellyfish.x = fromLeft ? -34.0f : (SCREEN_W + 34.0f);
    s_jellyfish.baseY = SEA_LEVEL_Y * 0.48f;
    s_jellyfish.y = s_jellyfish.baseY;
    s_jellyfish.vx = fromLeft ? frand(2.2f, 4.0f) : -frand(2.2f, 4.0f);
    s_jellyfish.phase = frand(0.0f, 6.28318f);
    scheduleJellyfishSpawn(now);
}
void aquarium_update_jellyfish(uint32_t now_ms, float dt) {
    s_aquariumNowMs = now_ms;
    if (!s_jellyfish.active) {
        if (normalizeCreatureFrequency(g_settings.jellyfishFrequency) <= 0) {
            s_jellyfish.nextSpawnMs = 0;
            return;
        }
        if (s_jellyfish.nextSpawnMs == 0) {
            scheduleJellyfishSpawn(now_ms);
        } else if (timeReached(now_ms, s_jellyfish.nextSpawnMs)) {
            spawnJellyfish(now_ms);
        }
        return;
    }
    float t = now_ms * 0.001f;
    float pulseWave = sinf(t * 1.55f + s_jellyfish.phase);
    float pulse = pulseWave > 0.0f ? pulseWave * pulseWave : 0.0f;
    s_jellyfish.x += (s_jellyfish.vx + sinf(t * 0.38f + s_jellyfish.phase) * 2.0f) * dt;
    s_jellyfish.baseY -= pulse * 3.2f * dt;
    s_jellyfish.baseY += sinf(t * 0.22f + s_jellyfish.phase) * 0.42f * dt;
    s_jellyfish.y = s_jellyfish.baseY + sinf(t * 0.72f + s_jellyfish.phase) * 5.0f - pulse * 2.5f;
    s_jellyfish.y = clampVal(s_jellyfish.y, 24.0f, (float)SEA_LEVEL_Y - 34.0f);
    if (s_jellyfish.x < -34.0f || s_jellyfish.x > SCREEN_W + 34.0f || s_jellyfish.baseY < 10.0f) {
        s_jellyfish.active = false;
    }
}
void aquarium_keep_visitors_separated() {
    if (!s_octopus.active || !s_seahorse.active) return;
    float octoCenterX = s_octopus.x;
    float octoCenterY = s_octopus.y + OCTOPUS_CENTER_Y_OFFSET;
    float horseCenterX = s_seahorse.x + SEAHORSE_CENTER_X_OFFSET;
    float horseCenterY = s_seahorse.y + SEAHORSE_CENTER_Y_OFFSET;
    float dx = horseCenterX - octoCenterX;
    float dy = horseCenterY - octoCenterY;
    float sx = dx / VISITOR_CLEAR_RADIUS_X;
    float sy = dy / VISITOR_CLEAR_RADIUS_Y;
    float scaledD2 = sx * sx + sy * sy;
    if (scaledD2 >= 1.0f) return;
    if (scaledD2 <= 0.0001f) {
        dx = (s_seahorse.vx >= s_octopus.vx) ? 1.0f : -1.0f;
        dy = 0.35f;
        scaledD2 = (dx / VISITOR_CLEAR_RADIUS_X) * (dx / VISITOR_CLEAR_RADIUS_X) +
                   (dy / VISITOR_CLEAR_RADIUS_Y) * (dy / VISITOR_CLEAR_RADIUS_Y);
    }
    float scale = 1.0f / sqrtf(scaledD2);
    float targetHorseCenterX = octoCenterX + dx * scale;
    float targetHorseCenterY = octoCenterY + dy * scale;
    float pushX = (targetHorseCenterX - horseCenterX) * 0.18f;
    float pushY = (targetHorseCenterY - horseCenterY) * 0.22f;
    s_seahorse.x += pushX;
    s_seahorse.baseY = clampVal(s_seahorse.baseY + pushY, 24.0f, (float)SEA_LEVEL_Y - 54.0f);
    s_seahorse.y += pushY;
    s_octopus.x -= pushX * 0.55f;
    s_octopus.baseY = clampVal(s_octopus.baseY - pushY * 0.55f, 28.0f, (float)SEA_LEVEL_Y - 44.0f);
    s_octopus.y -= pushY * 0.55f;
}

// ---- Drawing: seaweed ----
static void seaweedPointAt(float u, float bx, int y0, float bladeHeight, float sway,
                           float tSec, int bladeIndex, float& x, float& y) {
    u = clampVal(u, 0.0f, 1.0f);
    float bodyWave = wrappedSinf(tSec * (1.05f + bladeIndex * 0.025f) * g_settings.seaweedSway +
                                 -u * 5.1f + bladeIndex * 0.72f);
    float ripple = wrappedSinf(tSec * 0.72f * g_settings.seaweedSway + u * 9.0f + bladeIndex * 1.31f);
    float bend = sway * u * (0.20f + u * 0.80f);
    float travel = bodyWave * (1.5f + bladeHeight * 0.055f) * u * u;
    float detail = ripple * 1.2f * u;
    x = bx + bend + travel + detail;
    y = y0 - bladeHeight * u;
}
static void drawSeaweedBranches(Sprite& s, int bladeIndex, float bladeHeight, float sway,
                                float tSec, float bx, int y0) {
    int branchCount = clampVal((int)(bladeHeight / 14.0f), 2, 5);
    for (int b = 0; b < branchCount; ++b) {
        float u = 0.30f + b * 0.14f + ((bladeIndex + b) % 3) * 0.018f;
        if (u > 0.88f) u = 0.88f;
        float px, py;
        seaweedPointAt(u, bx, y0, bladeHeight, sway, tSec, bladeIndex, px, py);
        float side = ((bladeIndex + b) & 1) ? 1.0f : -1.0f;
        float branchLen = 5.5f + ((bladeIndex * 3 + b * 5) % 5);
        float branchWiggle =
            wrappedSinf(tSec * (1.1f + bladeIndex * 0.03f) * g_settings.seaweedSway +
                        bladeIndex + b * 1.7f) * 1.2f;
        int ex = (int)(px + side * (branchLen * 0.58f + fabsf(sway) * 0.05f) + branchWiggle);
        int ey = (int)(py - branchLen * 0.78f);
        uint16_t color = (b & 1) ? TFT_DARKGREEN : TFT_GREEN;
        s.drawLine((int)px, (int)py, ex, ey, color);
    }
}
static void drawSeaweed(Sprite& s, float tSec) {
    static const int roots = 12;
    static bool cached = false;
    static float baseX[roots];
    static float amp[roots];
    static float heightNoise[roots];
    if (!cached) {
        for (int i = 0; i < roots; ++i) {
            baseX[i] = 10 + i * (SCREEN_W - 20.0f) / (roots - 1);
            amp[i] = 5.0f + (i % 4) * 2.0f;
            heightNoise[i] = sinf(i * 2.173f + 0.61f);
        }
        cached = true;
    }
    for (int i = 0; i < roots; i++) {
        float bx = baseX[i];
        float sway = wrappedSinf(tSec * (0.8f + 0.09f * i) * g_settings.seaweedSway + i * 0.7f) * amp[i];
        float heightVariation = 1.0f + g_settings.seaweedLengthRandomness * heightNoise[i];
        float bladeHeight = clampVal(32.0f * g_settings.seaweedLength * heightVariation, 18.0f, 72.0f);
        int y0 = SCREEN_H - 2;
        float prevX = bx;
        float prevY = y0;
        const int segments = 7;
        for (int seg = 1; seg <= segments; ++seg) {
            float u = (float)seg / segments;
            float x, y;
            seaweedPointAt(u, bx, y0, bladeHeight, sway, tSec, i, x, y);
            uint16_t color = (u < 0.38f) ? TFT_DARKGREEN : ((u < 0.76f) ? TFT_GREEN : TFT_GREENYELLOW);
            s.drawLine((int)prevX, (int)prevY, (int)x, (int)y, color);
            if (u < 0.78f) {
                s.drawLine((int)prevX + 1, (int)prevY, (int)x + 1, (int)y, TFT_DARKGREEN);
            }
            prevX = x;
            prevY = y;
        }
        drawSeaweedBranches(s, i, bladeHeight, sway, tSec, bx, y0);
    }
}

// ---- Drawing: flakes / bubbles / fish ----
static void drawFlakes(Sprite& s) {
    s.setTextSize(1);
    s.setTextDatum(MC_DATUM);
    for (int i = 0; i < MAX_FLAKES; i++) {
        if (!s_flakes[i].active) continue;
        s.setTextColor(s_flakes[i].color);
        s.drawString("*", (int)s_flakes[i].x, (int)s_flakes[i].y);
    }
}
static void drawBubbles(Sprite& s) {
    s.setTextSize(1);
    s.setTextDatum(MC_DATUM);
    int bubbleCount = activeBubbleLimit();
    for (int i = 0; i < bubbleCount; i++) {
        if (!s_bubbles[i].active) continue;
        s.setTextColor(s_bubbles[i].color);
        s.drawString("o", (int)s_bubbles[i].x, (int)s_bubbles[i].y);
    }
}
static void drawFish(Sprite& s) {
    s.setTextSize(1);
    s.setTextDatum(TL_DATUM);
    const float t = aquariumTimeSec();
    const float waveBase = t * FISH_SWIM_WAVE_SPEED;
    static const float waveStepSin = sinf(FISH_SWIM_WAVE_SPACING);
    static const float waveStepCos = cosf(FISH_SWIM_WAVE_SPACING);
    int fishCount = activeFishLimit();
    for (int i = 0; i < fishCount; i++) {
        Fish& f = s_fishPool[i];
        if (!f.active) continue;
        const char* txt = fishGlyphDrawing(f);
        const int16_t* glyphOffsets = fishGlyphOffsets(f);
        uint8_t len = fishGlyphLength(f);
        float waveAngle = waveBase + f.phase;
        float wave = sinf(waveAngle);
        float waveCos = cosf(waveAngle);
        s.setTextColor(f.renderColor);
        for (uint8_t c = 0; c < len; ++c) {
            if (txt[c] != ' ') {
                float yOffset = wave * FISH_SWIM_WAVE_AMPLITUDE;
                int charX = (int)f.x + glyphOffsets[c];
                int charY = (int)f.y + (int)(yOffset + ((yOffset >= 0.0f) ? 0.5f : -0.5f));
                s.drawChar(txt[c], charX, charY);
            }
            float nextWave = wave * waveStepCos + waveCos * waveStepSin;
            waveCos = waveCos * waveStepCos - wave * waveStepSin;
            wave = nextWave;
        }
    }
}

// ---- Drawing: creatures ----
static uint16_t octopusColor(float tSec) {
    int r = 205 + (int)(42.0f * sinf(tSec * 0.18f + s_octopus.colorPhase));
    int g = 78 + (int)(38.0f * sinf(tSec * 0.13f + s_octopus.colorPhase + 2.1f));
    int b = 178 + (int)(58.0f * sinf(tSec * 0.16f + s_octopus.colorPhase + 4.2f));
    return rgb565From888i(r, g, b);
}
static uint16_t cthulhuColor(float tSec) {
    int r = 8 + (int)(5.0f * sinf(tSec * 0.10f + s_octopus.colorPhase));
    int g = 82 + (int)(24.0f * sinf(tSec * 0.13f + s_octopus.colorPhase + 1.7f));
    int b = 34 + (int)(10.0f * sinf(tSec * 0.09f + s_octopus.colorPhase + 3.1f));
    return rgb565From888i(r, g, b);
}
static void drawOctopusGlyph(Sprite& s, const char* glyph, int x, int y) {
    if (!glyph || glyph[0] == '\0') return;
    s.drawChar(glyph[0], x, y);
}
static void drawCthulhu(Sprite& s, float t, int cx, int cy) {
    s.setTextColor(cthulhuColor(t));
    s.setTextDatum(MC_DATUM);
    int tentacleFrame = ((int)(t * 3.0f + s_octopus.phase) & 1);
    int headBob = (int)(sinf(t * 1.1f + s_octopus.phase) * 1.4f);
    int tentacleBob = (int)(sinf(t * 1.8f + s_octopus.phase) * 1.6f);
    const char* tentacles = tentacleFrame ? "((()))" : "(()())";
    s.drawString("(;,,;)", cx, cy + headBob);
    s.drawString(tentacles, cx, cy + 15 + tentacleBob);
    s.setTextDatum(TL_DATUM);
}
static void drawOctopus(Sprite& s) {
    if (!s_octopus.active) return;
    float t = aquariumTimeSec();
    int cx = (int)s_octopus.x;
    int cy = (int)s_octopus.y;
    s.setTextSize(1);
    s.setTextDatum(TL_DATUM);
    if (s_octopus.cthulhu) {
        drawCthulhu(s, t, cx, cy);
        return;
    }
    s.setTextColor(octopusColor(t));
    float topWave = sinf(t * 1.25f + s_octopus.phase) * 1.4f;
    drawOctopusGlyph(s, "(", cx - 13, cy + (int)topWave);
    drawOctopusGlyph(s, ".", cx - 3, cy - 5);
    drawOctopusGlyph(s, ".", cx + 7, cy - 5);
    drawOctopusGlyph(s, ")", cx + 16, cy - (int)topWave);
    static const char* tentacleGlyphs[] = {"(", "(", "(", ")", ")", ")"};
    static const int tentacleX[] = {-24, -16, -8, 2, 10, 18};
    for (int i = 0; i < 6; ++i) {
        float wave = sinf(t * 1.75f + s_octopus.phase + i * 0.72f);
        int x = cx + tentacleX[i] + (int)(wave * 1.4f);
        int y = cy + 13 + (int)(wave * 2.2f);
        drawOctopusGlyph(s, tentacleGlyphs[i], x, y);
    }
}
static uint16_t seahorseColor(float tSec) {
    int r = 238 + (int)(12.0f * sinf(tSec * 0.11f + s_seahorse.phase));
    int g = 142 + (int)(18.0f * sinf(tSec * 0.16f + s_seahorse.phase + 1.4f));
    int b = 48 + (int)(12.0f * sinf(tSec * 0.13f + s_seahorse.phase + 2.8f));
    return rgb565From888i(r, g, b);
}
static char mirrorSeahorseGlyph(char glyph) {
    switch (glyph) {
        case '/': return '\\';
        case '\\': return '/';
        case '[': return ']';
        case ']': return '[';
        case '(': return ')';
        case ')': return '(';
        case '<': return '>';
        case '>': return '<';
        default: return glyph;
    }
}
static void drawSeahorse(Sprite& s) {
    if (!s_seahorse.active) return;
    static const char* seahorseLeftRows[] = {
        "  ^^  ",
        " / o) ",
        "[__-/ ",
        "  /|  ",
        " / |  ",
        " \\ |  ",
        "  ( ) ",
        "  \\_/ ",
    };
    static const int SEAHORSE_ART_ROWS = 8;
    static const int SEAHORSE_ART_COLS = 6;
    static const int SEAHORSE_CELL_W = 5;
    static const int SEAHORSE_ROW_H = 6;
    float t = aquariumTimeSec();
    int x = (int)s_seahorse.x;
    int y = (int)s_seahorse.y;
    int sway = (int)(sinf(t * 1.15f + s_seahorse.phase) * 1.2f);
    int finFlutter = (int)(sinf(t * 10.0f + s_seahorse.finPhase) * 1.2f);
    const char* finGlyph = (sinf(t * 12.0f + s_seahorse.finPhase) > 0.0f) ? "~" : "-";
    s.setTextSize(1);
    s.setTextFont(1);
    s.setTextDatum(TL_DATUM);
    s.setTextColor(seahorseColor(t));
    for (int row = 0; row < SEAHORSE_ART_ROWS; ++row) {
        const char* line = seahorseLeftRows[row];
        int len = (int)strlen(line);
        int rowSway = (row >= 1 && row <= 3) ? sway : 0;
        for (int col = 0; col < SEAHORSE_ART_COLS; ++col) {
            char glyph = (col < len) ? line[col] : ' ';
            if (glyph == ' ') continue;
            int drawCol = col;
            if (s_seahorse.facingRight) {
                drawCol = SEAHORSE_ART_COLS - 1 - col;
                glyph = mirrorSeahorseGlyph(glyph);
            }
            s.drawChar(glyph, x + drawCol * SEAHORSE_CELL_W + rowSway, y + row * SEAHORSE_ROW_H);
        }
    }
    s.setTextColor(rgb565From888i(255, 188, 82));
    int finX = s_seahorse.facingRight ? x + 5 + finFlutter : x + 20 + finFlutter;
    s.drawString(finGlyph, finX, y + 24);
    s.setTextFont(2);
}
static uint16_t snailColor(float tSec) {
    int r = 228 + (int)(14.0f * sinf(tSec * 0.16f + s_snail.phase));
    int g = 116 + (int)(16.0f * sinf(tSec * 0.13f + s_snail.phase + 1.3f));
    int b = 34 + (int)(8.0f * sinf(tSec * 0.11f + s_snail.phase + 2.6f));
    return rgb565From888i(r, g, b);
}
static void drawSnail(Sprite& s) {
    if (!s_snail.active) return;
    float t = aquariumTimeSec();
    bool stalkFrame = sinf(t * 1.6f + s_snail.phase) > 0.0f;
    int x = (int)s_snail.x;
    int y = (int)s_snail.y;
    s.setTextSize(1);
    s.setTextFont(2);
    s.setTextDatum(TL_DATUM);
    s.setTextColor(snailColor(t));
    if (s_snail.facingRight) {
        s.drawString("@", x, y);
        s.drawString(stalkFrame ? "/" : "|", x + 11, y);
    } else {
        s.drawString(stalkFrame ? "\\" : "|", x, y);
        s.drawString("@", x + 7, y);
    }
}
static uint16_t jellyfishColor(float tSec) {
    int r = 92 + (int)(20.0f * sinf(tSec * 0.12f + s_jellyfish.phase));
    int g = 188 + (int)(24.0f * sinf(tSec * 0.16f + s_jellyfish.phase + 1.2f));
    int b = 236 + (int)(16.0f * sinf(tSec * 0.10f + s_jellyfish.phase + 2.5f));
    return rgb565From888i(r, g, b);
}
static void drawJellyfish(Sprite& s) {
    if (!s_jellyfish.active) return;
    static const char* jellyRows[2][4] = {
        {" .-. ", "(   )", " \\|/ ", " /~\\ "},
        {" _-_ ", "(   )", "  |  ", " ~ ~ "},
    };
    float t = aquariumTimeSec();
    int frame = ((int)(t * 1.05f + s_jellyfish.phase) & 1);
    int x = (int)s_jellyfish.x;
    int y = (int)s_jellyfish.y;
    int tentacleSway = (int)(sinf(t * 1.45f + s_jellyfish.phase) * 1.4f);
    s.setTextSize(1);
    s.setTextFont(1);
    s.setTextDatum(TL_DATUM);
    s.setTextColor(jellyfishColor(t));
    const char* const* rows = jellyRows[frame];
    s.drawString(rows[0], x, y);
    s.drawString(rows[1], x, y + 7);
    s.drawString(rows[2], x + tentacleSway, y + 15);
    s.drawString(rows[3], x - tentacleSway, y + 23);
    s.setTextFont(2);
}

// ---- Drawing: clocks ----
static void drawAsciiClockBackground(Sprite& s) {
    if (!asciiClockShown()) return;
    char timeText[16];
    formatClockTimeOnly(timeText, sizeof(timeText), false);
    const AsciiClockFont& font = currentAsciiClockFont();
    int artCols = asciiClockTextCols(timeText, font);
    int artPixelW = artCols * ASCII_CLOCK_CHAR_W;
    int x = (SCREEN_W - artPixelW) / 2;
    if (x < 0) x = 0;
    int y = ASCII_CLOCK_Y;
    s.setTextFont(1);
    s.setTextSize(1);
    s.setTextDatum(TL_DATUM);
    s.setTextColor(currentAsciiClockTextColor());
    for (int row = 0; row < font.rowCount; ++row) {
        char rowBuf[96] = "";
        for (size_t i = 0; timeText[i] != '\0'; ++i) {
            if (i > 0) {
                for (int gap = 0; gap < font.glyphGap; ++gap) appendCharSafe(rowBuf, sizeof(rowBuf), ' ');
            }
            appendAsciiClockGlyphRow(rowBuf, sizeof(rowBuf), font, asciiClockGlyphFor(font, timeText[i]), row);
        }
        if (g_settings.clockFlipHorizontal) mirrorClockTextInPlace(rowBuf);
        trimTrailingSpaces(rowBuf);
        if (rowBuf[0] != '\0') s.drawString(rowBuf, x, y + row * ASCII_CLOCK_ROW_H);
    }
    s.setTextFont(2);
}
// Pixel-level horizontal mirror for the small clock, matching the sketch's
// drawMirroredSmallClock: draw the text into a small sprite, then copy it
// back mirrored pixel by pixel. (The text-mirror fallback only swaps
// bracket chars and passes digits through, so "12:34" would read "43:21".)
static const int CLOCK_FLIP_SPRITE_W = 192;
static const int CLOCK_FLIP_SPRITE_H = 20;
static const uint16_t CLOCK_FLIP_TRANSPARENT = 0x0801;  // Dark magenta key colour, outside the clock palette.
static uint16_t s_clockFlipBuf[CLOCK_FLIP_SPRITE_W * CLOCK_FLIP_SPRITE_H];
static Sprite s_clockFlipSprite(s_clockFlipBuf, CLOCK_FLIP_SPRITE_W, CLOCK_FLIP_SPRITE_H);
static bool s_clockFlipSpriteReady = true;  // Static buffer: always available.

static void drawMirroredSmallClock(Sprite& s, const char* line, int y) {
    if (!s_clockFlipSpriteReady) {
        char fallback[32];
        copySafe(fallback, sizeof(fallback), line);
        mirrorClockTextInPlace(fallback);
        s.setTextDatum(TC_DATUM);
        s.drawString(fallback, SCREEN_W / 2, y);
        return;
    }

    s_clockFlipSprite.setTextFont(2);
    s_clockFlipSprite.setTextSize(1);
    s_clockFlipSprite.setTextDatum(TL_DATUM);
    s_clockFlipSprite.fillSprite(CLOCK_FLIP_TRANSPARENT);
    s_clockFlipSprite.setTextColor(currentSmallClockTextColor(), CLOCK_FLIP_TRANSPARENT);
    s_clockFlipSprite.drawString(line, 0, 0);

    int textW = s_clockFlipSprite.textWidth(line);
    if (textW <= 0) return;
    int drawW = clampVal(textW, 1, CLOCK_FLIP_SPRITE_W);
    int destX = (SCREEN_W - drawW) / 2;

    const uint16_t* flip = s_clockFlipSprite.data();
    for (int py = 0; py < CLOCK_FLIP_SPRITE_H; ++py) {
        int destY = y + py;
        if (destY < 0 || destY >= SCREEN_H) continue;
        for (int px = 0; px < drawW; ++px) {
            uint16_t color = flip[py * CLOCK_FLIP_SPRITE_W + px];
            if (color != CLOCK_FLIP_TRANSPARENT) {
                s.drawPixel(destX + drawW - 1 - px, destY, color);
            }
        }
    }
}

static void drawClock(Sprite& s) {
    if (!smallClockShown()) return;
    char line[32];
    formatClockDisplay(line, sizeof(line));
    s.setTextSize(1);
    s.setTextDatum(TC_DATUM);
    s.setTextColor(currentSmallClockTextColor());
    // Sketch: small clock is always centred; position only picks top/bottom.
    int y = (g_settings.clockSmallPosition == 1) ? (SCREEN_H - 18) : 4;
    if (g_settings.clockFlipHorizontal) {
        drawMirroredSmallClock(s, line, y);
    } else {
        s.drawString(line, SCREEN_W / 2, y);
    }
}

// ---- Drawing: HUD ----
static void drawButton(Sprite& s, int x, int y, int w, int h, const char* label, uint16_t fg, uint16_t bg) {
    // Sketch uses fillRoundRect/drawRoundRect; Sprite has neither, so flat
    // rects stand in (same position, size and colours).
    s.fillRect(x, y, w, h, bg);
    s.drawRect(x, y, w, h, fg);
    s.setTextColor(fg, bg);
    s.setTextDatum(MC_DATUM);
    s.drawString(label, x + w / 2, y + h / 2);
}
static void drawHud(Sprite& s) {
    if (!s_hudVisible) return;
    // Corner button geometry from the sketch's UI constants.
    static const int CORNER_BUTTON_W = 28;
    static const int CORNER_BUTTON_H = 20;
    static const int CORNER_BUTTON_Y = 3;
    static const int DEBUG_BUTTON_X = 7;
    static const int BACKLIGHT_BUTTON_X = DEBUG_BUTTON_X + CORNER_BUTTON_W + 4;
    static const int CAPTURE_BUTTON_X = SCREEN_W - 105;
    static const int WIFI_BUTTON_X = SCREEN_W - 70;
    static const int SETTINGS_CORNER_BUTTON_X = SCREEN_W - 35;
    static const int RESPAWN_BUTTON_Y = CORNER_BUTTON_Y + CORNER_BUTTON_H + 4;
    static const int SEAHORSE_TEST_BUTTON_Y = RESPAWN_BUTTON_Y + CORNER_BUTTON_H + 4;
    static const int OCTOPUS_TEST_BUTTON_Y = SEAHORSE_TEST_BUTTON_Y + CORNER_BUTTON_H + 4;
    static const int SNAIL_TEST_BUTTON_Y = OCTOPUS_TEST_BUTTON_Y + CORNER_BUTTON_H + 4;
    static const int CTHULHU_TEST_BUTTON_Y = SNAIL_TEST_BUTTON_Y + CORNER_BUTTON_H + 4;
    static const int JELLYFISH_TEST_BUTTON_Y = CTHULHU_TEST_BUTTON_Y + CORNER_BUTTON_H + 4;
    s.setTextSize(1);
    s.setTextColor(TFT_WHITE, TFT_BLACK);
    s.setTextDatum(TL_DATUM);
    drawButton(s, DEBUG_BUTTON_X, CORNER_BUTTON_Y, CORNER_BUTTON_W, CORNER_BUTTON_H, "D", TFT_WHITE, TFT_DARKGREEN);
    drawButton(s, BACKLIGHT_BUTTON_X, CORNER_BUTTON_Y, CORNER_BUTTON_W, CORNER_BUTTON_H, "B", TFT_WHITE, TFT_DARKGREEN);
    drawButton(s, CAPTURE_BUTTON_X, CORNER_BUTTON_Y, CORNER_BUTTON_W, CORNER_BUTTON_H, "C", TFT_WHITE, TFT_DARKGREEN);
    drawButton(s, WIFI_BUTTON_X, CORNER_BUTTON_Y, CORNER_BUTTON_W, CORNER_BUTTON_H, "W", TFT_WHITE, TFT_DARKGREEN);
    drawButton(s, SETTINGS_CORNER_BUTTON_X, CORNER_BUTTON_Y, CORNER_BUTTON_W, CORNER_BUTTON_H, "S", TFT_WHITE, TFT_DARKGREEN);
    drawButton(s, SETTINGS_CORNER_BUTTON_X, RESPAWN_BUTTON_Y, CORNER_BUTTON_W, CORNER_BUTTON_H, "R", TFT_WHITE, TFT_DARKGREEN);
    drawButton(s, SETTINGS_CORNER_BUTTON_X, SEAHORSE_TEST_BUTTON_Y, CORNER_BUTTON_W, CORNER_BUTTON_H, "H", TFT_WHITE, TFT_DARKGREEN);
    drawButton(s, SETTINGS_CORNER_BUTTON_X, OCTOPUS_TEST_BUTTON_Y, CORNER_BUTTON_W, CORNER_BUTTON_H, "O", TFT_WHITE, TFT_DARKGREEN);
    drawButton(s, SETTINGS_CORNER_BUTTON_X, SNAIL_TEST_BUTTON_Y, CORNER_BUTTON_W, CORNER_BUTTON_H, "N", TFT_WHITE, TFT_DARKGREEN);
    drawButton(s, SETTINGS_CORNER_BUTTON_X, CTHULHU_TEST_BUTTON_Y, CORNER_BUTTON_W, CORNER_BUTTON_H, "C", TFT_WHITE, TFT_DARKGREEN);
    drawButton(s, SETTINGS_CORNER_BUTTON_X, JELLYFISH_TEST_BUTTON_Y, CORNER_BUTTON_W, CORNER_BUTTON_H, "J", TFT_WHITE, TFT_DARKGREEN);
    s.setTextDatum(TL_DATUM);
    s.setTextColor(TFT_WHITE, TFT_BLACK);
    char title[48];
    snprintf(title, sizeof(title), "ASCII Aquarium %s", "v2.39");
    s.drawString(title, 8, 32);
    char line[64];
    int visibleFish = activeFishLimit();
    if (visibleFish == g_settings.fishTargetCount) {
        snprintf(line, sizeof(line), "Fish:%d  FPS:%2.1f", g_settings.fishTargetCount, s_fps);
    } else {
        snprintf(line, sizeof(line), "Fish:%d/%d  FPS:%2.1f", visibleFish, g_settings.fishTargetCount, s_fps);
    }
    s.drawString(line, 8, 32 + 16);
}

// ---- Render: sketch drawSceneLayers order (background, ASCII clock, snail,
// seaweed, bubbles, flakes, fish, jellyfish, octopus, seahorse, small clock,
// HUD). Touch panels are all closed on C6 and SD capture is compiled out.
void aquarium_render() {
    if (!s_canvas) return;
    // FPS accounting over 500 ms windows (loop() equivalent).
    s_frameCount++;
    if (s_aquariumNowMs - s_fpsTimerMs >= 500) {
        s_fps = (s_frameCount * 1000.0f) / (float)(s_aquariumNowMs - s_fpsTimerMs + 1);
        s_frameCount = 0;
        s_fpsTimerMs = s_aquariumNowMs;
    }
    Sprite& s = *s_canvas;
    s.setTextFont(2);
    s.setTextSize(1);
    s.setTextDatum(TL_DATUM);
    float tSec = aquariumTimeSec();
    drawBackground(s);
    drawAsciiClockBackground(s);
    drawSnail(s);
    drawSeaweed(s, tSec);
    drawBubbles(s);
    drawFlakes(s);
    drawFish(s);
    drawJellyfish(s);
    drawOctopus(s);
    drawSeahorse(s);
    drawClock(s);
    drawHud(s);
    s.setTextFont(2);
    s.setTextDatum(TL_DATUM);
}
uint32_t aquarium_fps() { return (uint32_t)s_fps; }

// ---- Init / misc API ----
void aquarium_init(Sprite* canvas) {
    s_canvas = canvas;
    srand((unsigned)esp_random());
    C6_LOG("aquarium init");
    // Mirror the sketch's setup() pool reset.
    for (int i = 0; i < MAX_FLAKES; i++) s_flakes[i].active = false;
    for (int i = 0; i < MAX_BUBBLES; i++) s_bubbles[i].active = false;
    for (int i = 0; i < MAX_FISH_POOL; i++) s_fishPool[i].active = false;
    s_octopus.active = false;
    s_octopus.cthulhu = false;
    s_octopus.nextSpawnMs = 0;
    s_seahorse.active = false;
    s_seahorse.nextSpawnMs = 0;
    s_snail.active = false;
    s_snail.nextSpawnMs = 0;
    s_jellyfish.active = false;
    s_jellyfish.nextSpawnMs = 0;
    s_nextAutoFeedMs = 0;
    s_autoFeedSprinkleActive = false;
    s_lastBackgroundRainbowUpdateMs = 0;
    s_lastLightScheduleServiceMs = 0;
    s_clockLastMinuteMs = 0;
    g_clockTickValid = false;
    g_clkSec = 0;
    s_fpsTimerMs = 0;
    s_frameCount = 0;
    s_fps = 0.0f;
    // Load-time normalisation the sketch does in loadPersistentState():
    // rainbow and Auto Sky are mutually exclusive, Auto Sky needs a
    // gradient style, and the pellet counter caps at 1000.
    if (g_settings.autoSkyEnabled) {
        g_settings.backgroundRainbowEnabled = false;
        if (!backgroundUsesGradientColor()) g_settings.backgroundStyle = 1;  // DITHERED
    }
    if (g_settings.cthulhuFeedPelletCount > CTHULHU_FEED_PELLET_THRESHOLD) {
        g_settings.cthulhuFeedPelletCount = CTHULHU_FEED_PELLET_THRESHOLD;
    }
    // Sketch loadPersistentState() loads the clock from NVS; without this
    // the clock (and Auto Sky) reset to 12:00 on every boot.
    g_clkYear = g_settings.clockYear;
    g_clkMonth = g_settings.clockMonth;
    g_clkDay = g_settings.clockDay;
    g_clkHour = g_settings.clockHour;
    g_clkMin = g_settings.clockMinute;
    g_clkSec = 0;
    aquarium_normalize_clock_date();
    s_backgroundRainbowColor = g_settings.backgroundGradientColor;
    s_autoSkyGradientColor = currentAutoSkyColor();
    s_flowerGeometryDirty = true;
    invalidateBackgroundGradientCache();
    C6_LOG("bg style=%d color=0x%04X rainbow=%d autosky=%d clock=%02d:%02d topColor=0x%04X",
           (int)g_settings.backgroundStyle, g_settings.backgroundGradientColor,
           (int)g_settings.backgroundRainbowEnabled, (int)g_settings.autoSkyEnabled,
           g_clkHour, g_clkMin, activeBackgroundGradientColor());
    if (s_canvas) {
        s_canvas->setTextFont(2);
        initFishMirrors();
        initFishGlyphMetrics();
    } else {
        initFishMirrors();
    }
    applyFishPopulation();
    spreadInitialFishLayout();
    applyBubblePopulation(true);
    C6_LOG("aquarium population fish=%d bubbles=%d", g_settings.fishTargetCount,
           g_settings.bubbleTargetCount);
}
void aquarium_set_display_flip(bool flip) {
    if (g_settings.displayFlip180 == flip) return;
    g_settings.displayFlip180 = flip;
    display_set_flip(flip);
    settings_mark_dirty();
}
