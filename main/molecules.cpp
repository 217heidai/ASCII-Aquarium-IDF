// Molecules + bonds animation page (idea_anim anim 2), split from
// ideaanim.cpp. Algorithm after HoloCubic_AIO's idea_anim/ui_animation.cpp
// (GPL-3.0), reimplemented against the project's Sprite API. 10 dots
// bounce, lines link pairs closer than 80 px. The per-frame clear makes
// AIO's Bond registry unnecessary, so pairs are drawn directly.
#include "molecules.h"
#include "gfx.h"
#include "display.h"  // SCREEN_W / SCREEN_H
#include "c6_log.h"
#include <stdlib.h>
#include <math.h>

static const uint32_t kStepMs = 50;  // ~20 fps
static const int kMolCount = 10;
static const int kMolRadius = 8;
static const int kBondMaxDist = 80;

static Sprite* s_canvas = nullptr;
static bool s_active = false;
static bool s_needsReset = false;
static uint32_t s_lastStepMs = 0;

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

void molecules_init(Sprite* canvas) { s_canvas = canvas; }

void molecules_set_active(bool active) {
    if (active == s_active) return;
    s_active = active;
    if (active) s_needsReset = true;
    C6_LOG("molecules %s", active ? "on" : "off");
}

bool molecules_is_active() { return s_active; }

bool molecules_step(uint32_t now_ms) {
    if (!s_canvas || !s_active) return false;
    if (s_needsReset) {
        for (int i = 0; i < kMolCount; i++) mol_reset(s_mols[i]);
        s_lastStepMs = 0;
        s_needsReset = false;
    }
    if (s_lastStepMs != 0 && now_ms - s_lastStepMs < kStepMs) return false;
    s_lastStepMs = now_ms;
    Sprite& s = *s_canvas;
    s.fillSprite(TFT_BLACK);
    for (int i = 0; i < kMolCount; i++) mol_step(s_mols[i]);
    bonds_draw();
    return true;
}
