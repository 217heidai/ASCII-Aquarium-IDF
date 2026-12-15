// Clock page (idea_anim anim 0), split from ideaanim.cpp.
// Algorithm after HoloCubic_AIO's idea_anim/ui_animation.cpp (GPL-3.0),
// reimplemented against the project's Sprite API. The 32-frame enter
// animation plays once, growing the hands while rotating them into the live
// clock position; afterwards the dial stays fixed and only the hands move.
#include "clock.h"
#include "gfx.h"
#include "display.h"   // SCREEN_W / SCREEN_H
#include "aquarium.h"  // g_clkHour / g_clkMin / g_clkSec
#include "c6_log.h"
#include <math.h>

static const uint32_t kStepMs = 50;  // ~20 fps
static const int kClockX = 120, kClockY = 120;
static const int kClockRadius = 100, kClockAnimRadius = 120;
static const int kClockFrames = 32;
static const float kHalfPi = 1.57079633f;
static const float kTwoPi = 6.28318531f;

static Sprite* s_canvas = nullptr;
static bool s_active = false;
static bool s_needsReset = false;
static uint32_t s_lastStepMs = 0;
static int s_clockFrame = 0;

static void draw_hand(Sprite& s, float angle, float len, uint16_t color) {
    s.drawLine(kClockX, kClockY,
               kClockX + (int)(len * cosf(angle)),
               kClockY + (int)(len * sinf(angle)), color);
}

static void clock_draw(float t) {
    Sprite& s = *s_canvas;
    const int r = (int)(kClockAnimRadius + (kClockRadius - kClockAnimRadius) * t);
    s.drawCircle(kClockX, kClockY, r, rgb565(0, 175, 235));

    // -Y is 12 o'clock; angles run clockwise. aquarium_update_clock() runs
    // every main-loop frame on any page, so these are always live.
    const float hour = (float)(g_clkHour % 12) + (float)g_clkMin / 60.0f;
    const float liveH = -kHalfPi + kTwoPi * hour / 12.0f;
    const float liveM = -kHalfPi + kTwoPi * ((float)g_clkMin + (float)g_clkSec / 60.0f) / 60.0f;
    const float liveS = -kHalfPi + kTwoPi * (float)g_clkSec / 60.0f;

    // The intro keeps AIO's hour/minute sweep (2/4 rad), shifted so its last
    // frame lands exactly on the live angles: the hands grow and rotate into
    // the real clock instead of jumping to it when the animation ends.
    // The second hand uses 3 rad (~172 deg): AIO's 6 rad is nearly a full
    // turn, leaving only ~16 deg of visible sweep.
    const float ease = 1.0f - t;
    draw_hand(s, liveH - 2.0f * ease, 40.0f * t, TFT_WHITE);
    draw_hand(s, liveM - 4.0f * ease, 70.0f * t, TFT_WHITE);
    draw_hand(s, liveS - 3.0f * ease, 90.0f * t, rgb565(237, 125, 124));
}

void clock_init(Sprite* canvas) { s_canvas = canvas; }

void clock_set_active(bool active) {
    if (active == s_active) return;
    s_active = active;
    if (active) s_needsReset = true;
    C6_LOG("clock %s", active ? "on" : "off");
}

bool clock_is_active() { return s_active; }

bool clock_step(uint32_t now_ms) {
    if (!s_canvas || !s_active) return false;
    if (s_needsReset) {
        s_clockFrame = 0;
        s_lastStepMs = 0;
        s_needsReset = false;
    }
    if (s_lastStepMs != 0 && now_ms - s_lastStepMs < kStepMs) return false;
    s_lastStepMs = now_ms;

    Sprite& s = *s_canvas;
    s.fillSprite(TFT_BLACK);
    // t clamps at 1: the intro plays once, then the face stays fixed and
    // clock_draw() uses the live hand angles. Redraw every step so the
    // offline GIF renderer still gets one frame per 50 ms tick.
    const float t = s_clockFrame < kClockFrames
                        ? (float)s_clockFrame / (float)kClockFrames : 1.0f;
    clock_draw(t);
    if (s_clockFrame < kClockFrames) s_clockFrame++;
    return true;
}
