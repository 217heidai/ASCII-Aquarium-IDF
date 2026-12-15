// Clock-face animation page (idea_anim anim 0), split from ideaanim.cpp.
// Algorithm after HoloCubic_AIO's idea_anim/ui_animation.cpp (GPL-3.0),
// reimplemented against the project's Sprite API. The screen is cleared
// to black every step.
#include "clock.h"
#include "gfx.h"
#include "display.h"  // SCREEN_W / SCREEN_H
#include "c6_log.h"
#include <math.h>

static const uint32_t kStepMs = 50;  // ~20 fps
static const int kClockX = 120, kClockY = 120;
static const int kClockRadius = 100, kClockAnimRadius = 120;
static const int kClockFrames = 32;

static Sprite* s_canvas = nullptr;
static bool s_active = false;
static bool s_needsReset = false;
static uint32_t s_lastStepMs = 0;
static int s_clockFrame = 0;

static void clock_draw(float t) {
    Sprite& s = *s_canvas;
    int r = (int)(kClockAnimRadius + (kClockRadius - kClockAnimRadius) * t);
    s.drawCircle(kClockX, kClockY, r, rgb565(0, 175, 235));
    float ha = 2.0f * t, ma = 4.0f * t, sa = 6.0f * t;
    float hl = 40.0f * t, ml = 70.0f * t, sl = 90.0f * t;
    s.drawLine(kClockX, kClockY,
               kClockX + (int)(hl * cosf(ha)), kClockY + (int)(hl * sinf(ha)), TFT_WHITE);
    s.drawLine(kClockX, kClockY,
               kClockX + (int)(ml * cosf(ma)), kClockY + (int)(ml * sinf(ma)), TFT_WHITE);
    s.drawLine(kClockX, kClockY,
               kClockX + (int)(sl * cosf(sa)), kClockY + (int)(sl * sinf(sa)), rgb565(237, 125, 124));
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
    float t = s_clockFrame < kClockFrames ? (float)s_clockFrame / kClockFrames : 1.0f;
    clock_draw(t);
    // Loop the intro: as a standalone page there is no carousel to move on.
    if (s_clockFrame < kClockFrames) s_clockFrame++;
    else s_clockFrame = 0;
    return true;
}
