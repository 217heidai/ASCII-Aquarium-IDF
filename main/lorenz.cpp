// Lorenz attractor page. Algorithm after xanderchinxyz/OpenGhost
// (lorenz_attractor.py, MIT), reimplemented against the project's
// Sprite API. The original draws 3000 float points per frame and
// recenters by summing them all; this port keeps a 1000-point
// circular buffer of int16 fixed-point (x100) points and a running
// centroid sum, and computes cos/sin once per frame (same pattern as
// the cube page in cube.cpp).
#include "lorenz.h"
#include "page_step.h"
#include "gfx.h"
#include "display.h"  // SCREEN_W / SCREEN_H
#include "c6_log.h"
#include <math.h>

// Trail budget: 1000 points x 3 x int16 = 6000 B static (not heap).
static const int kTrailMax = 1000;
// Integrate 5 points per step so the trail grows visibly and fills
// in ~10 s; the shape is already recognisable after a few seconds.
static const int kIntegratePerStep = 5;
// Lorenz constants (original): a=10, b=28, c=8/3, dt=0.01.
static const float kA = 10.0f, kB = 28.0f, kC = 8.0f / 3.0f, kDt = 0.01f;
// Fixed X rotation (original rotate_x(30 deg)); Y rotates 0.01 rad/step.
static const float kCosX = 0.8660254f, kSinX = 0.5f;  // cos/sin(30 deg)
// Scale the centred attractor to the 240 px screen (original scale 6
// on an 800 px canvas = 1.8 here; 2.5 fills the screen better).
static const float kScale = 2.5f;
// Screen centre, shifted left by 1/12 of the width like the original
// (translate WIDTH/2 - WIDTH/12): 120 - 20 = 100.
static const int kCenterX = 100, kCenterY = 120;

static Sprite* s_canvas = nullptr;
static bool s_active = false;
static bool s_needsReset = false;
static uint32_t s_lastStepMs = 0;

static float s_x = 0.01f, s_y = 0.0f, s_z = 0.0f;  // Lorenz state
static float s_angle = 0.0f;  // Y rotation, +0.01 rad per step

struct TrailPoint { int16_t x, y, z; };  // fixed-point x100
static TrailPoint s_trail[kTrailMax];
static int s_head = 0;   // next write slot
static int s_count = 0;  // points stored (0..kTrailMax)
static int32_t s_sumX = 0, s_sumY = 0, s_sumZ = 0;  // running centroid sum (x100)

static void trail_reset() {
    s_x = 0.01f; s_y = 0.0f; s_z = 0.0f;
    s_angle = 0.0f;
    s_head = 0; s_count = 0;
    s_sumX = 0; s_sumY = 0; s_sumZ = 0;
}

static void trail_push(float x, float y, float z) {
    int16_t fx = (int16_t)(x * 100.0f);
    int16_t fy = (int16_t)(y * 100.0f);
    int16_t fz = (int16_t)(z * 100.0f);
    if (s_count == kTrailMax) {
        // Buffer full: drop the oldest point from the running sum.
        TrailPoint& old = s_trail[s_head];
        s_sumX -= old.x; s_sumY -= old.y; s_sumZ -= old.z;
    } else {
        s_count++;
    }
    s_trail[s_head] = {fx, fy, fz};
    s_sumX += fx; s_sumY += fy; s_sumZ += fz;
    s_head = (s_head + 1) % kTrailMax;
}

void lorenz_init(Sprite* canvas) {
    s_canvas = canvas;
}

void lorenz_set_active(bool active) {
    if (active == s_active) return;
    s_active = active;
    if (active) s_needsReset = true;
    C6_LOG("lorenz %s", active ? "on" : "off");
}

bool lorenz_is_active() { return s_active; }

bool lorenz_step(uint32_t now_ms) {
    if (!s_canvas || !s_active) return false;
    if (s_needsReset) {
        trail_reset();
        s_lastStepMs = 0;
        s_needsReset = false;
    }
    uint32_t dt_ms = 0;
    if (!page_step_gate(s_lastStepMs, now_ms, kPageStepMs, dt_ms)) return false;
    float k = page_dt_scale(dt_ms);

    // Integrate the Lorenz system (original equations, dt=0.01).
    int integrate = (int)(kIntegratePerStep * k + 0.5f);
    if (integrate < 1) integrate = 1;
    for (int i = 0; i < integrate; i++) {
        float dx = kA * (s_y - s_x) * kDt;
        float dy = (s_x * (kB - s_z) - s_y) * kDt;
        float dz = (s_x * s_y - kC * s_z) * kDt;
        s_x += dx; s_y += dy; s_z += dz;
        trail_push(s_x, s_y, s_z);
    }
    s_angle += 0.01f * k;

    // Rotate once per frame (same pattern as the cube page).
    float cy = cosf(s_angle), sy = sinf(s_angle);
    float cx = (float)s_sumX / (100.0f * s_count);
    float cyy = (float)s_sumY / (100.0f * s_count);
    float cz = (float)s_sumZ / (100.0f * s_count);

    Sprite& s = *s_canvas;
    s.fillSprite(TFT_BLACK);
    // Draw the trail oldest -> newest as a white polyline.
    int prevX = 0, prevY = 0;
    bool havePrev = false;
    int idx = (s_head - s_count + kTrailMax) % kTrailMax;  // oldest point
    for (int i = 0; i < s_count; i++) {
        TrailPoint& p = s_trail[idx];
        float x = (float)p.x / 100.0f - cx;
        float y = (float)p.y / 100.0f - cyy;
        float z = (float)p.z / 100.0f - cz;
        // rotateX(30 deg), then rotateY(angle); orthographic projection.
        float y1 = y * kCosX - z * kSinX;
        float z1 = y * kSinX + z * kCosX;
        float x2 = x * cy + z1 * sy;
        int px = kCenterX + (int)(x2 * kScale);
        int py = kCenterY + (int)(y1 * kScale);
        if (havePrev) s.drawLine(prevX, prevY, px, py, TFT_WHITE);
        prevX = px; prevY = py; havePrev = true;
        idx = (idx + 1) % kTrailMax;
    }
    return true;
}
