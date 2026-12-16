// Dynamic heart page (heartbeat_). Physics after HoloCubic_AIO's
// LHLXW/heartbeat_ app (GPL-3.0), reimplemented against the project's
// Sprite API. Particles outside the heart outline are pulled to the
// centre; inside, every pair pushes/pulls on a spring (rest length 120).
// AIO's per-frame update is in place (particle i feels already-moved
// particles j < i), kept as-is.
#include "heartbeat.h"
#include "page_step.h"
#include "gfx.h"
#include "display.h"  // SCREEN_W / SCREEN_H
#include "c6_log.h"
#include <stdlib.h>
#include <math.h>

// AIO used 81 particles; 81^2 pair interactions per frame is too much
// for soft-float (the C6 has no FPU). 45 particles -> 45^2 pairs.
static const int kTotal = 45;
static const float kViscosity = 0.95f;
static const float kCenterX = 120.0f, kCenterY = 120.0f;

static Sprite* s_canvas = nullptr;
static bool s_active = false;
static bool s_needsReset = false;
static uint32_t s_lastStepMs = 0;

struct Particle {
    float x, y, vx, vy, mass;
    uint16_t color;
    int r;
};
static Particle s_p[kTotal];

// AIO randomColorHSV(330, 45+359, 80, 100, 90, 100): pink/red.
// HSV -> RGB565; only called at init (once per particle).
static uint16_t hsvPink() {
    float h = (float)rand() / RAND_MAX * (404.0f - 330.0f) + 330.0f;
    if (h > 360.0f) h -= 360.0f;
    float s = (float)rand() / RAND_MAX * 20.0f + 80.0f;
    float v = (float)rand() / RAND_MAX * 10.0f + 90.0f;
    float s01 = s / 100.0f, v01 = v / 100.0f;
    float c = v01 * s01;
    float x = c * (1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f));
    float m = v01 - c;
    float r, g, b;
    if (h < 60) { r = c; g = x; b = 0; }
    else if (h < 120) { r = x; g = c; b = 0; }
    else if (h < 180) { r = 0; g = c; b = x; }
    else if (h < 240) { r = 0; g = x; b = c; }
    else if (h < 300) { r = x; g = 0; b = c; }
    else { r = c; g = 0; b = x; }
    return rgb565((uint8_t)((r + m) * 255), (uint8_t)((g + m) * 255), (uint8_t)((b + m) * 255));
}

static void particles_reset() {
    for (int i = 0; i < kTotal; i++) {
        s_p[i].x = (float)rand() / RAND_MAX * SCREEN_W;
        s_p[i].y = (float)rand() / RAND_MAX * SCREEN_H;
        s_p[i].vx = 0;
        s_p[i].vy = 0;
        s_p[i].mass = (float)rand() / RAND_MAX * 0.03f + 0.005f;
        s_p[i].color = hsvPink();
        s_p[i].r = (int)(250.0f * s_p[i].mass);
    }
}

void heartbeat_init(Sprite* canvas) {
    s_canvas = canvas;
}

void heartbeat_set_active(bool active) {
    if (active == s_active) return;
    s_active = active;
    if (active) s_needsReset = true;
    C6_LOG("heart %s", active ? "on" : "off");
}

bool heartbeat_is_active() { return s_active; }

bool heartbeat_step(uint32_t now_ms) {
    if (!s_canvas || !s_active) return false;
    if (s_needsReset) {
        particles_reset();
        s_lastStepMs = 0;
        s_needsReset = false;
    }
    uint32_t dt_ms = 0;
    if (!page_step_gate(s_lastStepMs, now_ms, kPageStepMs, dt_ms)) return false;
    float k = page_dt_scale(dt_ms);
    Sprite& s = *s_canvas;
    s.fillSprite(TFT_BLACK);
    for (int i = 0; i < kTotal; i++) {
        float accX = 0, accY = 0;
        bool usePairs = true;
        float dxL = kCenterX - s_p[i].x;
        float dyL = kCenterY - s_p[i].y;
        float polarR = sqrtf(dxL * dxL + dyL * dyL);
        float polarT = atan2f(dyL, dxL);
        // Heart outline (AIO polar equation): outside -> pull to centre,
        // and skip the pair forces for this particle this frame.
        if (polarR > 80.0f / sqrtf(1.0f - fabsf(cosf(polarT)) * sinf(polarT))) {
            accX += 0.4f * dxL;
            accY += 0.4f * dyL;
            usePairs = false;
        }
        if (usePairs) {
            for (int j = 0; j < kTotal; j++) {
                if (i == j) continue;
                float x = s_p[j].x - s_p[i].x;
                float y = s_p[j].y - s_p[i].y;
                float dis = sqrtf(x * x + y * y);
                if (dis < 1.0f) dis = 1.0f;
                float force = (dis - 120.0f) * s_p[j].mass / dis;
                accX += force * x;
                accY += force * y;
            }
        }
        // Linearised viscosity: powf(kViscosity, k) is too expensive on soft-float.
        float visc = 1.0f - (1.0f - kViscosity) * k;
        s_p[i].vx = s_p[i].vx * visc + accX * s_p[i].mass * k;
        s_p[i].vy = s_p[i].vy * visc + accY * s_p[i].mass * k;
        s_p[i].x += s_p[i].vx * k;
        s_p[i].y += s_p[i].vy * k;
        s.fillCircle((int)s_p[i].x, (int)s_p[i].y, s_p[i].r, s_p[i].color);
    }
    return true;
}
