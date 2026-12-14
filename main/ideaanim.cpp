// Creative animations page (idea_anim). Algorithms after HoloCubic_AIO's
// idea_anim/ui_animation.cpp (GPL-3.0), reimplemented against the
// project's Sprite API. The screen is cleared to black every step (as
// AIO does), so no erase-footprint code is needed: AIO's Bond registry
// and the erase draws in the hand/star code exist only to undo the
// previous frame, which the clear already does.
#include "ideaanim.h"
#include "gfx.h"
#include "display.h"  // SCREEN_W / SCREEN_H
#include "c6_log.h"
#include <stdlib.h>
#include <math.h>

static const uint32_t kStepMs = 50;    // ~20 fps, as AIO's delay(20)
static const uint32_t kAnimMs = 8000;  // auto-cycle: 8 s per animation

static Sprite* s_canvas = nullptr;
static bool s_active = false;
static bool s_needsReset = false;
static uint32_t s_lastStepMs = 0;
static int s_anim = 0;  // 0 clock, 1 stars, 2 molecules, 3 cube
static uint32_t s_animStartMs = 0;

// AIO's randomColor(): (rand byte << 11 | rand byte << 5 | rand byte) is
// a uniform random RGB565 value (5/6/5 bits from the low bits).
static uint16_t randRgb565() { return (uint16_t)rand(); }

// ---- Clock (AIO anim 0): decorative face, centre (120,120). Enter
// animation grows the scale 120 -> 100 px and the hands 0 -> full
// length, angles 0 -> 2/4/6 rad, over 32 frames; then the face is static.
static const int kClockX = 120, kClockY = 120;
static const int kClockRadius = 100, kClockAnimRadius = 120;
static const int kClockFrames = 32;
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

// ---- Starfield (AIO anim 1): 100 stars fly out from the centre.
static const int kStarCount = 100;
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

// ---- Molecules + bonds (AIO anim 2): 10 dots bounce, lines link pairs
// closer than 80 px. AIO's Bond registry only exists to erase old lines;
// the per-frame clear makes it unnecessary, so pairs are drawn directly.
static const int kMolCount = 10;
static const int kMolRadius = 8;
static const int kBondMaxDist = 80;
struct Molecule { float x, y, vx, vy; uint16_t color; };
static Molecule s_mols[kMolCount];

static void mol_reset(Molecule& m) {
    m.x = (float)(rand() % SCREEN_W);
    m.y = (float)(rand() % SCREEN_H);
    m.vx = 2.0f * ((rand() % 2) ? 1.0f : -1.0f);
    m.vy = 2.0f * ((rand() % 2) ? 1.0f : -1.0f);
    m.color = randRgb565();
}

static void mol_step(Molecule& m) {
    if (m.x <= 0 || m.x >= SCREEN_W) { m.vx = -m.vx; m.color = randRgb565(); }
    if (m.y < 0 || m.y >= SCREEN_H) { m.vy = -m.vy; m.color = randRgb565(); }
    m.x += m.vx;
    m.y += m.vy;
    s_canvas->fillCircle((int)m.x, (int)m.y, kMolRadius, m.color);
}

static void bonds_draw() {
    Sprite& s = *s_canvas;
    uint16_t c = rgb565(0, 162, 232);  // AIO bond blue
    for (int i = 0; i < kMolCount; i++) {
        for (int j = i + 1; j < kMolCount; j++) {
            float dx = s_mols[j].x - s_mols[i].x;
            float dy = s_mols[j].y - s_mols[i].y;
            if (sqrtf(dx * dx + dy * dy) < kBondMaxDist)
                s.drawLine((int)s_mols[i].x, (int)s_mols[i].y,
                           (int)s_mols[j].x, (int)s_mols[j].y, c);
        }
    }
}

// ---- 3D cube (AIO anim 3): 8 vertices rotated by X/Y/Z. AIO uses
// double and recomputes cos/sin per vertex; float is ~2x cheaper in
// soft-float and visually identical, and cos/sin are computed once per
// frame (same angle for all vertices). Explicit rotation formulas
// replace AIO's 3x3 matrix multiply (same result).
static const float kCubeVerts[8][3] = {
    {-50, -50, -50}, {50, -50, -50}, {50, 50, -50}, {-50, 50, -50},
    {-50, -50, 50}, {50, -50, 50}, {50, 50, 50}, {-50, 50, 50},
};
static float s_cubeAngle = 0.5f;
static float s_cube2d[8][2];

static void cube_step() {
    float c = cosf(s_cubeAngle), sn = sinf(s_cubeAngle);
    for (int i = 0; i < 8; i++) {
        float x = kCubeVerts[i][0], y = kCubeVerts[i][1], z = kCubeVerts[i][2];
        float y1 = y * c - z * sn, z1 = y * sn + z * c;   // rotateX
        float x2 = x * c + z1 * sn;  // rotateY (z after Y is dropped by the ortho projection)
        float x3 = x2 * c - y1 * sn, y3 = x2 * sn + y1 * c;  // rotateZ
        s_cube2d[i][0] = x3;
        s_cube2d[i][1] = y3;
    }
    s_cubeAngle += 0.1f;
    Sprite& s = *s_canvas;
    for (int i = 0; i < 4; i++) {
        int x0 = 120 + (int)s_cube2d[i][0], y0 = 120 + (int)s_cube2d[i][1];
        int x1 = 120 + (int)s_cube2d[(i + 1) % 4][0], y1 = 120 + (int)s_cube2d[(i + 1) % 4][1];
        int x4 = 120 + (int)s_cube2d[i + 4][0], y4 = 120 + (int)s_cube2d[i + 4][1];
        int x5 = 120 + (int)s_cube2d[(i + 1) % 4 + 4][0], y5 = 120 + (int)s_cube2d[(i + 1) % 4 + 4][1];
        s.drawLine(x0, y0, x1, y1, randRgb565());
        s.drawLine(x4, y4, x5, y5, randRgb565());
        s.drawLine(x0, y0, x4, y4, randRgb565());
    }
}

static void anim_reset(int anim) {
    if (anim == 0) {
        s_clockFrame = 0;
    } else if (anim == 1) {
        for (int i = 0; i < kStarCount; i++) star_reset(s_stars[i]);
    } else if (anim == 2) {
        for (int i = 0; i < kMolCount; i++) mol_reset(s_mols[i]);
    } else {
        s_cubeAngle = 0.5f;
    }
}

void ideaanim_init(Sprite* canvas) {
    s_canvas = canvas;
}

void ideaanim_set_active(bool active) {
    if (active == s_active) return;
    s_active = active;
    if (active) s_needsReset = true;
    C6_LOG("creative %s", active ? "on" : "off");
}

bool ideaanim_is_active() { return s_active; }

bool ideaanim_step(uint32_t now_ms) {
    if (!s_canvas || !s_active) return false;
    if (s_needsReset) {
        s_anim = 0;
        s_animStartMs = now_ms;
        s_lastStepMs = 0;
        anim_reset(0);
        s_needsReset = false;
    }
    if (s_lastStepMs != 0 && now_ms - s_lastStepMs < kStepMs) return false;
    s_lastStepMs = now_ms;
    if (now_ms - s_animStartMs >= kAnimMs) {
        s_anim = (s_anim + 1) % 4;
        s_animStartMs = now_ms;
        anim_reset(s_anim);
    }
    Sprite& s = *s_canvas;
    s.fillSprite(TFT_BLACK);
    if (s_anim == 0) {
        float t = s_clockFrame < kClockFrames ? (float)s_clockFrame / kClockFrames : 1.0f;
        clock_draw(t);
        if (s_clockFrame < kClockFrames) s_clockFrame++;
    } else if (s_anim == 1) {
        for (int i = 0; i < kStarCount; i++) star_step(s_stars[i]);
    } else if (s_anim == 2) {
        for (int i = 0; i < kMolCount; i++) mol_step(s_mols[i]);
        bonds_draw();
    } else {
        cube_step();
    }
    return true;
}
