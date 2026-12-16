// 3D cube animation page (idea_anim anim 3), split from ideaanim.cpp.
// Algorithm after HoloCubic_AIO's idea_anim/ui_animation.cpp (GPL-3.0),
// reimplemented against the project's Sprite API. AIO uses double and
// recomputes cos/sin per vertex; float is ~2x cheaper in soft-float and
// cos/sin are computed once per frame. Explicit rotation formulas replace
// AIO's 3x3 matrix multiply (same result).
#include "cube.h"
#include "page_step.h"
#include "gfx.h"
#include "display.h"  // SCREEN_W / SCREEN_H
#include "c6_log.h"
#include <stdlib.h>
#include <math.h>

static const float kCubeVerts[8][3] = {
    {-50, -50, -50}, {50, -50, -50}, {50, 50, -50}, {-50, 50, -50},
    {-50, -50, 50}, {50, -50, 50}, {50, 50, 50}, {-50, 50, 50},
};

static Sprite* s_canvas = nullptr;
static bool s_active = false;
static bool s_needsReset = false;
static uint32_t s_lastStepMs = 0;
static float s_cubeAngle = 0.5f;
static float s_cube2d[8][2];

static void cube_draw(float k) {
    float c = cosf(s_cubeAngle), sn = sinf(s_cubeAngle);
    for (int i = 0; i < 8; i++) {
        float x = kCubeVerts[i][0], y = kCubeVerts[i][1], z = kCubeVerts[i][2];
        float y1 = y * c - z * sn, z1 = y * sn + z * c;   // rotateX
        float x2 = x * c + z1 * sn;  // rotateY (z after Y is dropped by the ortho projection)
        float x3 = x2 * c - y1 * sn, y3 = x2 * sn + y1 * c;  // rotateZ
        s_cube2d[i][0] = x3;
        s_cube2d[i][1] = y3;
    }
    s_cubeAngle += 0.1f * k;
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

void cube_init(Sprite* canvas) { s_canvas = canvas; }

void cube_set_active(bool active) {
    if (active == s_active) return;
    s_active = active;
    if (active) s_needsReset = true;
    C6_LOG("cube %s", active ? "on" : "off");
}

bool cube_is_active() { return s_active; }

bool cube_step(uint32_t now_ms) {
    if (!s_canvas || !s_active) return false;
    if (s_needsReset) {
        s_cubeAngle = 0.5f;
        s_lastStepMs = 0;
        s_needsReset = false;
    }
    uint32_t dt_ms = 0;
    if (!page_step_gate(s_lastStepMs, now_ms, kPageStepMs, dt_ms)) return false;
    float k = page_dt_scale(dt_ms);
    Sprite& s = *s_canvas;
    s.fillSprite(TFT_BLACK);
    cube_draw(k);
    return true;
}
