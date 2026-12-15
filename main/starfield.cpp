// Starfield animation page (idea_anim anim 1), split from ideaanim.cpp.
// Algorithm after HoloCubic_AIO's idea_anim/ui_animation.cpp (GPL-3.0),
// reimplemented against the project's Sprite API. 100 stars fly out from
// the centre; the screen is cleared to black every step.
#include "starfield.h"
#include "gfx.h"
#include "display.h"  // SCREEN_W / SCREEN_H
#include "c6_log.h"
#include <stdlib.h>

static const uint32_t kStepMs = 50;  // ~20 fps
static const int kStarCount = 100;

static Sprite* s_canvas = nullptr;
static bool s_active = false;
static bool s_needsReset = false;
static uint32_t s_lastStepMs = 0;

struct Star { int sx, sy, x, y; float size; int xf, yf; };
static Star s_stars[kStarCount];

static void star_reset(Star& st) {
    st.sx = rand() % SCREEN_W;
    st.sy = rand() % SCREEN_H;
    st.x = st.sx; st.y = st.sy;
    st.size = 2.0f;
    st.xf = SCREEN_W; st.yf = SCREEN_H;
}

static void star_step(Star& st) {
    st.xf -= 6;
    st.yf -= 6;
    st.size += st.size / 20.0f;
    if (st.xf < 1 || st.yf < 1) { star_reset(st); return; }
    if (st.sx > SCREEN_W / 2 && st.sy > SCREEN_H / 2) {
        st.x = SCREEN_W / 2 + SCREEN_W * (st.sx - SCREEN_W / 2) / st.xf;
        st.y = SCREEN_H / 2 + SCREEN_H * (st.sy - SCREEN_H / 2) / st.yf;
    } else if (st.sx <= SCREEN_W / 2 && st.sy > SCREEN_H / 2) {
        st.x = SCREEN_W / 2 - SCREEN_W * (SCREEN_W / 2 - st.sx) / st.xf;
        st.y = SCREEN_H / 2 + SCREEN_H * (st.sy - SCREEN_H / 2) / st.yf;
    } else if (st.sx > SCREEN_W / 2 && st.sy <= SCREEN_H / 2) {
        st.x = SCREEN_W / 2 + SCREEN_W * (st.sx - SCREEN_W / 2) / st.xf;
        st.y = SCREEN_H / 2 - SCREEN_H * (SCREEN_H / 2 - st.sy) / st.yf;
    } else {
        st.x = SCREEN_W / 2 - SCREEN_W * (SCREEN_W / 2 - st.sx) / st.xf;
        st.y = SCREEN_H / 2 - SCREEN_H * (SCREEN_H / 2 - st.sy) / st.yf;
    }
    if (st.x < 0 || st.x >= SCREEN_W || st.y < 0 || st.y >= SCREEN_H) { star_reset(st); return; }
    s_canvas->fillCircle(st.x, st.y, (int)st.size, randRgb565());
}

void starfield_init(Sprite* canvas) { s_canvas = canvas; }

void starfield_set_active(bool active) {
    if (active == s_active) return;
    s_active = active;
    if (active) s_needsReset = true;
    C6_LOG("starfield %s", active ? "on" : "off");
}

bool starfield_is_active() { return s_active; }

bool starfield_step(uint32_t now_ms) {
    if (!s_canvas || !s_active) return false;
    if (s_needsReset) {
        for (int i = 0; i < kStarCount; i++) star_reset(s_stars[i]);
        s_lastStepMs = 0;
        s_needsReset = false;
    }
    if (s_lastStepMs != 0 && now_ms - s_lastStepMs < kStepMs) return false;
    s_lastStepMs = now_ms;
    Sprite& s = *s_canvas;
    s.fillSprite(TFT_BLACK);
    for (int i = 0; i < kStarCount; i++) star_step(s_stars[i]);
    return true;
}
