// Boids flocking page. Algorithm after xanderchinxyz/OpenGhost
// (boids.py, MIT), reimplemented against the project's Sprite API.
// The spatial grid is a static head/next linked list (no allocation);
// the colour lookup is computed per boid instead of a 256-entry
// table. One deviation from the Python: alignment steers both dx and
// dy toward the neighbours' mean velocity; the Python only applied it
// to dx (avg_dy was computed but never used).
#include "boids.h"
#include "page_step.h"
#include "gfx.h"
#include "display.h"  // SCREEN_W / SCREEN_H
#include "c6_log.h"
#include <stdlib.h>
#include <math.h>

static const int kNumBoids = 70;
// Rescaled from the Python 720 px values (factor 1/3).
static const int kMargin = 50;
static const float kVisualRange = 17.0f;  // 50 -> 17
static const float kVisualRangeSq = kVisualRange * kVisualRange;
static const float kMinDistance = 7.0f;   // 20 -> 7
static const float kMinDistanceSq = kMinDistance * kMinDistance;
static const float kSpeedLimit = 3.3f;    // 10 -> 3.3
static const float kBoundFactor = 0.33f;  // 1 -> 1/3, same ratio to speed
static const float kCenterFactor = 0.01f;
static const float kAvoidanceFactor = 0.2f;
static const float kVelocityFactor = 0.2f;
static const int kCircleR = 2;  // ~4 px diameter (Python 10 px at 720)

// Spatial grid: cell = visual range, 240/17 = 15 cells per side.
// Static head/next lists, rebuilt every step, no allocation.
static const int kCell = 17;
static const int kGridW = (SCREEN_W + kCell - 1) / kCell;  // 15
static const int kGridH = (SCREEN_H + kCell - 1) / kCell;  // 15
static int s_gridHead[kGridW * kGridH];
static int s_gridNext[kNumBoids];

static Sprite* s_canvas = nullptr;
static bool s_active = false;
static bool s_needsReset = false;
static uint32_t s_lastStepMs = 0;

struct Boid { float x, y, dx, dy; };
static Boid s_boids[kNumBoids];

static void boids_reset() {
    for (int i = 0; i < kNumBoids; i++) {
        s_boids[i].x = (float)(kMargin / 2 + rand() % (SCREEN_W - kMargin));
        s_boids[i].y = (float)(kMargin / 2 + rand() % (SCREEN_H - kMargin));
        s_boids[i].dx = (float)rand() / RAND_MAX * 2.0f - 1.0f;
        s_boids[i].dy = (float)rand() / RAND_MAX * 2.0f - 1.0f;
    }
}

// Speed colour (Python lookup, computed directly): slow green,
// fast red, yellow in between.
static uint16_t speed_color(float speed) {
    float n = speed / kSpeedLimit;
    if (n > 1.0f) n = 1.0f;
    uint8_t r, g;
    if (n < 0.5f) {
        r = (uint8_t)(n * 2.0f * 255.0f);
        g = 255;
    } else {
        r = 255;
        g = (uint8_t)((1.0f - n) * 2.0f * 255.0f);
    }
    return rgb565(r, g, 0);
}

void boids_init(Sprite* canvas) {
    s_canvas = canvas;
}

void boids_set_active(bool active) {
    if (active == s_active) return;
    s_active = active;
    if (active) s_needsReset = true;
    C6_LOG("boids %s", active ? "on" : "off");
}

bool boids_is_active() { return s_active; }

bool boids_step(uint32_t now_ms) {
    if (!s_canvas || !s_active) return false;
    if (s_needsReset) {
        boids_reset();
        s_lastStepMs = 0;
        s_needsReset = false;
    }
    uint32_t dt_ms = 0;
    if (!page_step_gate(s_lastStepMs, now_ms, kPageStepMs, dt_ms)) return false;
    float k = page_dt_scale(dt_ms);

    // Build the grid: head of each cell's boid list (-1 = empty).
    for (int i = 0; i < kGridW * kGridH; i++) s_gridHead[i] = -1;
    for (int i = 0; i < kNumBoids; i++) {
        int cx = (int)(s_boids[i].x / kCell);
        int cy = (int)(s_boids[i].y / kCell);
        if (cx < 0) cx = 0; else if (cx >= kGridW) cx = kGridW - 1;
        if (cy < 0) cy = 0; else if (cy >= kGridH) cy = kGridH - 1;
        int cell = cy * kGridW + cx;
        s_gridNext[i] = s_gridHead[cell];
        s_gridHead[cell] = i;
    }

    Sprite& s = *s_canvas;
    s.fillSprite(TFT_BLACK);
    for (int i = 0; i < kNumBoids; i++) {
        Boid& b = s_boids[i];
        float centerX = 0, centerY = 0;
        int cohesionN = 0;
        float avgDx = 0, avgDy = 0;
        int alignN = 0;
        float avoidX = 0, avoidY = 0;
        int cx = (int)(b.x / kCell);
        int cy = (int)(b.y / kCell);
        if (cx < 0) cx = 0; else if (cx >= kGridW) cx = kGridW - 1;
        if (cy < 0) cy = 0; else if (cy >= kGridH) cy = kGridH - 1;
        // Neighbours in the 3x3 cells around this boid (Python
        // iter_neighbor_indices).
        for (int oy = -1; oy <= 1; oy++) {
            for (int ox = -1; ox <= 1; ox++) {
                int nx = cx + ox, ny = cy + oy;
                if (nx < 0 || nx >= kGridW || ny < 0 || ny >= kGridH) continue;
                for (int j = s_gridHead[ny * kGridW + nx]; j != -1; j = s_gridNext[j]) {
                    if (j == i) continue;
                    Boid& o = s_boids[j];
                    float dx = b.x - o.x, dy = b.y - o.y;
                    float distSq = dx * dx + dy * dy;
                    if (distSq < kMinDistanceSq) {
                        avoidX += dx;
                        avoidY += dy;
                    }
                    if (distSq < kVisualRangeSq) {
                        centerX += o.x; centerY += o.y; cohesionN++;
                        avgDx += o.dx; avgDy += o.dy; alignN++;
                    }
                }
            }
        }
        b.dx += avoidX * kAvoidanceFactor * k;
        b.dy += avoidY * kAvoidanceFactor * k;
        if (cohesionN > 0) {
            b.dx += (centerX / cohesionN - b.x) * kCenterFactor * k;
            b.dy += (centerY / cohesionN - b.y) * kCenterFactor * k;
        }
        if (alignN > 0) {
            b.dx += (avgDx / alignN - b.dx) * kVelocityFactor * k;
            b.dy += (avgDy / alignN - b.dy) * kVelocityFactor * k;
        }
        // Limit speed, keep in bounds, move (Python order).
        float speed = sqrtf(b.dx * b.dx + b.dy * b.dy);
        if (speed > kSpeedLimit) {
            b.dx = b.dx / speed * kSpeedLimit;
            b.dy = b.dy / speed * kSpeedLimit;
        }
        if (b.x < kMargin) b.dx += kBoundFactor * k;
        else if (b.x > SCREEN_W - kMargin) b.dx -= kBoundFactor * k;
        if (b.y < kMargin) b.dy += kBoundFactor * k;
        else if (b.y > SCREEN_H - kMargin) b.dy -= kBoundFactor * k;
        b.x += b.dx * k;
        b.y += b.dy * k;
        speed = sqrtf(b.dx * b.dx + b.dy * b.dy);
        s.fillCircle((int)b.x, (int)b.y, kCircleR, speed_color(speed));
    }
    return true;
}
