// Code rain (Matrix digital rain) page. Algorithm after Eric Nam's
// DigitalRainAnimation (public domain), as used by HoloCubic_AIO's
// codeRain app: 20 columns of falling ASCII characters, head bright
// white, trail fading from bright to dark green. Reimplemented here
// against the project's Sprite API.
#include "coderain.h"
#include "gfx.h"
#include "display.h"  // SCREEN_W / SCREEN_H
#include "c6_log.h"
#include <stdlib.h>

// AIO's geometry (TFT_eSPI font size 2: 12 px wide, ~14 px tall).
// Our Sprite font 1 (GLCD 5x7) at text size 2 is the same cell:
// 6*2 = 12 px advance, 8*2 = 16 px tall.
static const int kLineWidth = 12;
static const int kLetterHeight = 16;
static const int kNumLines = SCREEN_W / kLineWidth;  // 20
static const int kLenMin = 3;
static const int kLenMax = 20;
static const int kSpeedMin = 3;   // px per step
static const int kSpeedMax = 15;  // px per step
static const uint32_t kStepMs = 100;

static const uint16_t kHeadColor = 0xFFFF;  // white
static const uint16_t kTextColor = 0x07E0;  // green
static const uint16_t kBgColor = 0x0000;    // black

static Sprite* s_canvas = nullptr;
static bool s_active = false;
static bool s_needsReset = false;
static uint32_t s_lastStepMs = 0;
static int s_len[kNumLines];
static int s_pos[kNumLines];
static int s_speed[kNumLines];

static int randRange(int lo, int hi) { return lo + rand() % (hi - lo + 1); }

static void line_reset(int i) {
    s_len[i] = randRange(kLenMin, kLenMax);
    s_pos[i] = -s_len[i] * 20;  // start off-screen above
    s_speed[i] = randRange(kSpeedMin, kSpeedMax);
}

static void rain_reset() {
    if (!s_canvas) return;
    s_canvas->fillSprite(kBgColor);
    for (int i = 0; i < kNumLines; i++) {
        s_len[i] = randRange(kLenMin, kLenMax);
        s_pos[i] = -s_len[i] * 20 - kLetterHeight;
        s_speed[i] = randRange(kSpeedMin, kSpeedMax);
    }
    s_lastStepMs = 0;
}

static void line_draw(int i) {
    Sprite& s = *s_canvas;
    int x = i * kLineWidth;
    // Clear the whole column, then redraw the trail (head at the
    // bottom, tail fading upward). Same layout as the reference:
    // char j sits at pos + (j-1)*letterHeight, head one cell below.
    s.fillRect(x, 0, kLineWidth, SCREEN_H, kBgColor);
    int y = s_pos[i] - kLetterHeight;
    for (int j = 0; j < s_len[i]; j++) {
        int colorVal = 10 + (245 * j) / s_len[i];
        uint16_t c = scaleRgb565(kTextColor, colorVal / 255.0f);
        s.setTextColor(c, kBgColor);
        s.drawChar((char)randRange(64, 126), x, y, 1);
        y += kLetterHeight;
    }
    s.setTextColor(kHeadColor, kBgColor);
    s.drawChar((char)randRange(64, 126), x, y, 1);
}

void coderain_init(Sprite* canvas) {
    s_canvas = canvas;
}

void coderain_set_active(bool active) {
    if (active == s_active) return;
    s_active = active;
    if (active) s_needsReset = true;
    C6_LOG("code rain %s", active ? "on" : "off");
}

bool coderain_is_active() { return s_active; }

bool coderain_step(uint32_t now_ms) {
    if (!s_canvas || !s_active) return false;
    if (s_needsReset) {
        rain_reset();
        s_needsReset = false;
    }
    if (s_lastStepMs != 0 && now_ms - s_lastStepMs < kStepMs) return false;
    s_lastStepMs = now_ms;
    Sprite& s = *s_canvas;
    s.setTextFont(1);
    s.setTextSize(2);
    s.setTextDatum(TL_DATUM);
    for (int i = 0; i < kNumLines; i++) {
        line_draw(i);
        s_pos[i] += s_speed[i];
        if (s_pos[i] >= SCREEN_H) line_reset(i);
    }
    return true;
}
