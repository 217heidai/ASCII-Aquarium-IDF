// Snow-covered Christmas tree with falling snow.
// The beam-splitter glass is part of the hardware, so no case/frame is drawn:
// the scene fills the whole panel. The tree is shaded procedurally (layered
// skirts, needle noise, snow on the branch tips) and the warm lamps/star use
// additive glow, so it reads as a lit tree rather than flat triangles.
#include "christmas.h"
#include "page_step.h"
#include "gfx.h"
#include "display.h"  // SCREEN_W / SCREEN_H
#include "c6_log.h"
#include "esp_heap_caps.h"
#include <stdlib.h>
#include <math.h>

static const int kW = SCREEN_W, kH = SCREEN_H;
static const int kCX = kW / 2;

// Content bounds = the full panel. The physical beam-splitter glass does the
// framing, so the sky, snow drift and flakes reach the very edge of the screen.
static const int kViewL = 0, kViewR = kW - 1;
static const int kViewT = 0, kViewB = kH - 1;

// Tree geometry: nine overlapping branch skirts from apex to snow line.
static const int kApexY = 54, kBaseY = 196, kHalfMax = 68;
static const int kLayerCount = 9;
static const float kLayerH = (float)(kBaseY - kApexY) / kLayerCount;
static const int kStarY = kApexY - 16;

static const int kLampCount = 56;
static const int kFlakeCount = 140;

// Colours.
// One period of a sine wave, used instead of sinf() inside the per-pixel tree
// loop (a software sinf on the C6 costs hundreds of cycles per pixel).
static const int8_t kWobble[64] = {
       0,   12,   25,   37,   49,   60,   71,   81,   90,   98,  106,  112,  117,  122,  125,  126,
     127,  126,  125,  122,  117,  112,  106,   98,   90,   81,   71,   60,   49,   37,   25,   12,
       0,  -12,  -25,  -37,  -49,  -60,  -71,  -81,  -90,  -98, -106, -112, -117, -122, -125, -126,
    -127, -126, -125, -122, -117, -112, -106,  -98,  -90,  -81,  -71,  -60,  -49,  -37,  -25,  -12,
};

static const uint16_t kSnow = rgb565(236, 243, 252);
static const uint16_t kGold = rgb565(255, 158, 56);
static const uint16_t kWarmWhite = rgb565(255, 232, 178);
static const uint16_t kRedBall = rgb565(206, 56, 40);
static const uint16_t kGoldBall = rgb565(236, 176, 54);
static const uint16_t kBarkDark = rgb565(58, 38, 28);
static const uint16_t kBarkLight = rgb565(126, 82, 52);

struct Lamp { int16_t x, y; uint8_t kind, phase; };
struct Flake { float x, y, vy; uint8_t depth, phase; };

// All per-page state lives in one allocation, preferably in RTC fast memory
// (LPRAM): on the C6 every RAM-type heap carries MALLOC_CAP_DMA, so plain
// malloc would cost the AP auth/DHCP buffers. Freed on page close.
struct XmasState {
    Lamp lamps[kLampCount];
    Flake flakes[kFlakeCount];
};
static XmasState* s_st = nullptr;

static Sprite* s_canvas = nullptr;
static bool s_active = false;
static bool s_needsReset = false;
static uint32_t s_lastStepMs = 0;
static uint32_t s_frame = 0;

// ---- small helpers -------------------------------------------------------

// Deterministic 2D hash: the tree, ornaments and snow keep the same layout
// across reboots and between the device and the host GIF renderer.
static inline uint8_t hash8(int a, int b) {
    uint32_t h = (uint32_t)a * 374761393u + (uint32_t)b * 668265263u + 0x9E3779B9u;
    h ^= h >> 13;
    h *= 1274126177u;
    h ^= h >> 16;
    return (uint8_t)h;
}

// Scale an RGB565 colour by q8 (0..256).
static inline uint16_t scale565(uint16_t c, int q8) {
    if (q8 < 0) q8 = 0;
    if (q8 > 256) q8 = 256;
    int r = (((c >> 11) & 31) * q8) >> 8;
    int g = (((c >> 5) & 63) * q8) >> 8;
    int b = ((c & 31) * q8) >> 8;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

// Linear blend, t8 = 0..256 (0 -> a, 256 -> b).
static inline uint16_t lerp565(uint16_t ca, uint16_t cb, int t8) {
    if (t8 < 0) t8 = 0;
    if (t8 > 256) t8 = 256;
    int ar = (ca >> 11) & 31, ag = (ca >> 5) & 63, ab = ca & 31;
    int br = (cb >> 11) & 31, bg = (cb >> 5) & 63, bb = cb & 31;
    int r = ar + ((br - ar) * t8 >> 8);
    int g = ag + ((bg - ag) * t8 >> 8);
    int b = ab + ((bb - ab) * t8 >> 8);
    return (uint16_t)((r << 11) | (g << 5) | b);
}

// Additive radial glow with a squared falloff, clipped to the panel.
static void addGlow(uint16_t* buf, int cx, int cy, int r, uint16_t tint, int strength) {
    int r2 = r * r;
    int inv = 65536 / r2;  // fixed-point reciprocal, avoids a divide per pixel
    int tr = (tint >> 11) & 31, tg = (tint >> 5) & 63, tb = tint & 31;
    int x0 = cx - r, x1 = cx + r, y0 = cy - r, y1 = cy + r;
    if (x0 < kViewL) x0 = kViewL;
    if (x1 > kViewR) x1 = kViewR;
    if (y0 < kViewT) y0 = kViewT;
    if (y1 > kViewB) y1 = kViewB;
    for (int y = y0; y <= y1; ++y) {
        int dy2 = (y - cy) * (y - cy);
        uint16_t* row = buf + y * kW;
        for (int x = x0; x <= x1; ++x) {
            int d2 = dy2 + (x - cx) * (x - cx);
            if (d2 >= r2) continue;
            int fall = ((r2 - d2) * 256 * inv) >> 16;  // 0..256
            fall = (fall * fall) >> 8;                 // 0..256
            int q = (strength * fall) >> 8;
            if (!q) continue;
            uint16_t p = row[x];
            int pr = ((p >> 11) & 31) + ((tr * q) >> 8);
            int pg = ((p >> 5) & 63) + ((tg * q) >> 8);
            int pb = (p & 31) + ((tb * q) >> 8);
            if (pr > 31) pr = 31;
            if (pg > 63) pg = 63;
            if (pb > 31) pb = 31;
            row[x] = (uint16_t)((pr << 11) | (pg << 5) | pb);
        }
    }
}

// Half-width of the tree at row y: a cone whose skirts flare out at the
// bottom of each layer, plus a little needle-level wobble on the outline.
static float tree_half(int y) {
    float fy = (float)(y - kApexY) / (kBaseY - kApexY);
    float ly = (float)(y - kApexY) / kLayerH;
    float frac = ly - (int)ly;
    return kHalfMax * fy * (0.78f + 0.22f * frac) * (1.0f + 0.035f * sinf(y * 1.7f));
}

// Upper edge of the snow drift: a soft mound under the tree, lower at the
// sides. Generated offline (not at runtime) for kW=240, kCX=120 by halving
// the old drift: each column is (old_top + 240) / 2, i.e. thickness 46 -> 23
// px at the centre and 31 -> 16 px at the sides. The shape roughly follows
// 217 + 8 * (1 - exp(-((x-120)/90)^2 * 1.6)) but the table is authoritative:
// the analytic form is off by 1 px in two columns, so do not regenerate from
// it. The exposed band between the lowest skirt and the snow shows the trunk.
// Kept in flash rodata: a 960 B int cache in .bss would sit in the DMA-capable
// heap on every page, which this board cannot spare (AP auth/DHCP need that
// headroom).
static const uint8_t kGroundTop[kW] = {
    224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 223, 223,
    223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 222, 222, 222,
    222, 222, 222, 222, 222, 222, 222, 222, 222, 222, 221, 221, 221, 221, 221, 221, 221, 221, 221, 221,
    221, 220, 220, 220, 220, 220, 220, 220, 220, 220, 220, 220, 219, 219, 219, 219, 219, 219, 219, 219,
    219, 219, 218, 218, 218, 218, 218, 218, 218, 218, 218, 218, 218, 218, 218, 217, 217, 217, 217, 217,
    217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217,
    217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217, 217,
    217, 217, 217, 217, 217, 217, 218, 218, 218, 218, 218, 218, 218, 218, 218, 218, 218, 218, 218, 219,
    219, 219, 219, 219, 219, 219, 219, 219, 219, 220, 220, 220, 220, 220, 220, 220, 220, 220, 220, 220,
    221, 221, 221, 221, 221, 221, 221, 221, 221, 221, 221, 222, 222, 222, 222, 222, 222, 222, 222, 222,
    222, 222, 222, 222, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223, 223,
    223, 223, 223, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224, 224
};
// The table is offline-generated for exactly 240 columns; a different panel
// width must not silently zero-fill (or fail to compile) here.
static_assert(kW == 240, "kGroundTop was generated for a 240 px wide panel");
static_assert(kCX == 120, "kGroundTop was generated for a centre at x=120");
static inline int ground_top(int x) {
    if (x < 0) x = 0;
    if (x >= kW) x = kW - 1;
    return kGroundTop[x];
}

// ---- scene layers --------------------------------------------------------

static void draw_background(uint16_t* buf) {
    // Cool night-sky gradient. A very faint, smooth warm bounce keeps the sky
    // from being dead black near the tree without introducing a visible ring.
    for (int y = 0; y < kH; ++y) {
        uint16_t c = lerp565(rgb565(9, 12, 19), rgb565(21, 25, 34), y * 256 / kH);
        uint16_t* row = buf + y * kW;
        for (int x = 0; x < kW; ++x) row[x] = c;
    }
}

static void draw_ground(uint16_t* buf) {
    for (int x = kViewL; x <= kViewR; ++x) {
        int top = ground_top(x);
        int span = kViewB - top + 1;
        for (int y = top; y <= kViewB; ++y) {
            int t = (y - top) * 256 / span;
            // Snow is bright at the crest and falls into a cool blue shadow.
            uint16_t c = lerp565(kSnow, rgb565(84, 100, 124), (t * t) >> 8);
            // A little grain stops the drift from looking like a flat white bar.
            uint8_t n = hash8(x, y) & 7;
            if (n < 2) c = lerp565(c, TFT_WHITE, 16);
            else if (n > 5) c = lerp565(c, rgb565(150, 165, 190), 14);
            // Soften the crest by one pixel so the mound has no hard stair edge.
            if (y == top) c = lerp565(buf[y * kW + x], c, 160);
            buf[y * kW + x] = c;
        }
    }
    // Soft contact shadow where the trunk meets the snow. Depth scales with
    // the drift thickness so a shallow drift does not wear a wide grey band.
    int sy = ground_top(kCX);
    int sh = (kViewB - sy + 1) / 6;
    if (sh < 1) sh = 1;
    for (int y = sy; y < sy + sh && y <= kViewB; ++y) {
        for (int dx = -38; dx <= 38; ++dx) {
            int q = (40 - abs(dx) / 2) * (sh - (y - sy)) / sh;
            if (q <= 0) continue;
            int x = kCX + dx;
            buf[y * kW + x] = lerp565(buf[y * kW + x], rgb565(86, 100, 122), q);
        }
    }
}

// The shallow drift leaves a band between the lowest skirt and the snow line:
// a short, constant-width bark trunk now bridges them. Drawn before the ground
// (snow buries its foot) and before the tree (the lowest skirt hides its top),
// so only the exposed section is visible. Its height is not a fixed number:
// it spans exactly the gap between the lowest skirt and the snow line, so
// moving kBaseY or kGroundTop silently lengthens/shortens it. Integer shading
// + hash grain, no soft float.
static void draw_trunk(uint16_t* buf) {
    const int y0 = kBaseY - 4;              // tucked under the last skirt
    const int y1 = ground_top(kCX) + 2;      // buried in the drift
    const int half = 9;                      // 19 px wide, same width top to bottom
    for (int y = y0; y <= y1 && y <= kViewB; ++y) {
        for (int dx = -half; dx <= half; ++dx) {
            int x = kCX + dx;
            int q = 256 - abs(dx) * 180 / (half + 1);  // cylindrical shading
            uint16_t c = lerp565(kBarkDark, kBarkLight, q);
            uint8_t n = hash8(x, y);
            if ((n & 7) == 0) c = lerp565(c, kBarkLight, 60);
            else if ((n & 7) == 4) c = lerp565(c, kBarkDark, 60);
            buf[y * kW + x] = c;
        }
    }
}

// Everything in this per-pixel loop is integer Q8 fixed point. The ESP32-C6
// has no FPU, so the obvious float version costs ~8 us per pixel (~78 ms per
// frame) in libgcc soft-float calls; measured 78.5 -> 17.7 ms (~4.4x).
static void draw_tree(uint16_t* buf) {
    for (int y = kApexY; y <= kBaseY; ++y) {
        int fy8 = (y - kApexY) * 256 / (kBaseY - kApexY);
        float ly = (float)(y - kApexY) / kLayerH;
        int layer = (int)ly;
        int frac8 = (int)((ly - layer) * 256.0f);
        float half = tree_half(y);  // one sinf per row, not per pixel
        if (half < 0.8f) half = 0.8f;
        int hw = (int)half;
        int half8 = (int)(half * 256.0f);
        if (half8 < 1) half8 = 1;
        // Q16-ish reciprocal, once per row: rad8 = ax * inv >> 8 replaces a
        // per-pixel division by half8.
        int inv = (1 << 24) / half8;
        // Needles: lighter and warmer near the top, deep green at the base.
        uint16_t base = lerp565(rgb565(48, 106, 56), rgb565(16, 54, 32), fy8 * 220 / 256);
        int layerShade = 200 + (56 * frac8 >> 8);  // 0.78 + 0.22*frac
        bool skirtShadow = frac8 > 235;            // frac > 0.92
        uint16_t* row = buf + y * kW;
        for (int dx = -hw; dx <= hw; ++dx) {
            int x = kCX + dx;
            int ax = dx < 0 ? -dx : dx;
            int rad8 = (ax * inv) >> 8;            // |dx|/half, Q8
            int rad2 = (rad8 * rad8) >> 8;         // rad^2, Q8
            // Cylinder-ish shading: bright centre, dark silhouette edges.
            int shade = 256 - (108 * rad2 >> 8);  // 1 - 0.42*rad^2
            int noise = 205 + (hash8(x, y) & 15) * 7;  // 0.80 + n*0.026
            int q = ((shade * layerShade) >> 8) * noise >> 8;
            if (skirtShadow) q = q * 184 >> 8;    // shadow under each skirt
            uint16_t c = scale565(base, q);
            uint8_t h = hash8(x + 911, y + 37);
            // Wobble the snow line slightly so the skirts don't read as
            // perfectly horizontal cake layers. Lookup table, not sinf().
            int skirt8 = frac8 + (kWobble[(x + layer * 7) & 63] * 21 >> 7);
            if (skirt8 > 169 && skirt8 < 235 && (h & 5) == 0) {
                // Snow settled on the skirt, denser towards its lip.
                c = lerp565(c, kSnow, 120 + (int)(h >> 3) * 4);
            } else if (rad8 > 220 && (h & 3) == 0) {
                // Frost on the needle tips (rad > 0.86).
                c = lerp565(c, kSnow, 155);
            }
            row[x] = c;
        }
    }
}

// Ten vertices of a five-point star, for a small scanline fill. Alternating
// outer/inner vertices are 36 degrees apart (a full turn over 10 vertices).
static void star_vertices(int cx, int cy, int r, int v[20]) {
    for (int i = 0; i < 10; ++i) {
        float a = -1.5707963f + i * 0.6283185f;
        float rr = (i % 2 == 0) ? (float)r : r * 0.44f;
        v[2 * i] = cx + (int)roundf(rr * cosf(a));
        v[2 * i + 1] = cy + (int)roundf(rr * sinf(a));
    }
}

// Ray-cast point-in-polygon with integer arithmetic (absolute coordinates).
static bool in_poly(int px, int py, const int v[20]) {
    bool inside = false;
    for (int i = 0, j = 9; i < 10; j = i++) {
        int xi = v[2 * i], yi = v[2 * i + 1];
        int xj = v[2 * j], yj = v[2 * j + 1];
        if (((yi > py) != (yj > py)) &&
            (px < (xj - xi) * (py - yi) / (yj - yi) + xi)) inside = !inside;
    }
    return inside;
}

static void draw_star(uint16_t* buf, uint32_t frame) {
    float pulse = 0.78f + 0.22f * sinf((float)frame * 0.13f);
    addGlow(buf, kCX, kStarY, 20, kGold, (int)(100 * pulse));
    addGlow(buf, kCX, kStarY, 9, kWarmWhite, (int)(118 * pulse));

    int v[20];
    star_vertices(kCX, kStarY, 10, v);
    for (int y = kStarY - 10; y <= kStarY + 10; ++y) {
        for (int x = kCX - 10; x <= kCX + 10; ++x) {
            if (!in_poly(x, y, v)) continue;
            int d2 = (x - kCX) * (x - kCX) + (y - kStarY) * (y - kStarY);
            buf[y * kW + x] = lerp565(rgb565(255, 198, 92), TFT_WHITE, 256 - (d2 * 256 / 100));
        }
    }
    // The five tips sit on scanline boundaries that the ray cast skips. v[]
    // already holds absolute coordinates (star_vertices adds cx/cy), so do not
    // offset them again here.
    for (int i = 0; i < 5; ++i) {
        int x = v[4 * i], y = v[4 * i + 1];
        buf[y * kW + x] = lerp565(kGold, TFT_WHITE, 190);
    }
    // Only faint short vertical rays: a full cross reads as a reticle rather
    // than a glowing star at this size.
    for (int d = 11; d < 17; ++d) {
        int q = (17 - d) * 8;
        uint16_t* p = &buf[(kStarY - d) * kW + kCX];
        *p = lerp565(*p, kWarmWhite, q);
        p = &buf[(kStarY + d) * kW + kCX];
        *p = lerp565(*p, kWarmWhite, q);
    }
}

static void draw_lamps(uint16_t* buf, uint32_t frame) {
    for (int i = 0; i < kLampCount; ++i) {
        const Lamp& L = s_st->lamps[i];
        float tw = 0.58f + 0.42f * sinf(L.phase * 0.049f +
                                        (float)frame * (0.06f + (L.phase & 7) * 0.006f));
        int x = L.x, y = L.y;
        uint16_t* row = buf + y * kW;
        if (L.kind < 2) {
            uint16_t tint = L.kind == 0 ? kGold : kWarmWhite;
            addGlow(buf, x, y, L.kind == 0 ? 6 : 5, tint, (int)(112 * tw));
            // The white-hot core plus the cross below keeps the halo from
            // turning yellow-green where it lands on dark green needles.
            row[x] = lerp565(row[x], kWarmWhite, (int)(230 * tw));
            // A one-pixel cross keeps the tiny lamp from disappearing.
            row[x - 1] = lerp565(row[x - 1], tint, (int)(120 * tw));
            row[x + 1] = lerp565(row[x + 1], tint, (int)(120 * tw));
            buf[(y - 1) * kW + x] = lerp565(buf[(y - 1) * kW + x], tint, (int)(120 * tw));
            buf[(y + 1) * kW + x] = lerp565(buf[(y + 1) * kW + x], tint, (int)(120 * tw));
        } else {
            uint16_t ball = L.kind == 2 ? kRedBall : kGoldBall;
            addGlow(buf, x, y, 4, ball, (int)(30 * tw));
            buf[(y - 1) * kW + x] = scale565(ball, 170);
            row[x - 1] = scale565(ball, 190);
            row[x] = ball;
            row[x + 1] = scale565(ball, 190);
            buf[(y + 1) * kW + x] = scale565(ball, 150);
            row[x - 1] = lerp565(row[x - 1], TFT_WHITE, 90);  // gloss highlight
        }
    }
}

// ---- state ---------------------------------------------------------------

static void spawn_lamps() {
    for (int i = 0; i < kLampCount; ++i) {
        // Spread lamps evenly over the nine skirts so they never clump into
        // a few bright bands.
        int layer = 1 + (i % (kLayerCount - 1));
        int y = kApexY + (int)((layer + 0.20f + (hash8(i, 11) / 255.0f) * 0.65f) * kLayerH);
        if (y > kBaseY - 3) y = kBaseY - 3;
        int r = (hash8(i, 23) % 200) - 100;
        int x = kCX + (int)(r / 100.0f * tree_half(y) * 0.84f);
        uint8_t k = hash8(i, 41) % 10;
        Lamp& L = s_st->lamps[i];
        L.x = (int16_t)x;
        L.y = (int16_t)y;
        L.kind = (uint8_t)(k < 6 ? 0 : (k < 8 ? 1 : (k < 9 ? 2 : 3)));
        L.phase = hash8(i, 57);
    }
}

static void respawn_flake(Flake& f, bool anywhere) {
    // Mix the frame counter into the hash: otherwise a flake would keep
    // re-entering at the same column and the snow would look like fixed
    // vertical tracks.
    int seed = (int)f.phase + (int)s_frame;
    f.x = (float)(kViewL + 2 + (hash8(seed, 3) % (kViewR - kViewL - 3)));
    f.y = anywhere ? (float)(kViewT + 2 + (hash8((int)f.phase, 5) % (kViewB - kViewT - 3)))
                   : (float)(kViewT + 1 + (hash8(seed, 9) & 7));
}

static void spawn_flakes() {
    for (int i = 0; i < kFlakeCount; ++i) {
        Flake& f = s_st->flakes[i];
        f.phase = (uint8_t)(hash8(i, 71) & 255);
        f.depth = (uint8_t)(hash8(i, 83) % 3);
        // Roughly 12 / 20 / 28 px per second by depth (at the 50 ms GIF tick).
        // Fourth easing: exactly -25% from the previous 16/27/38 (all three
        // coefficients scaled by 0.75). A near flake now takes ~7.0 s to
        // cross the panel; the frame-rate fix keeps it smooth rather than the
        // stutter of the early slow version.
        f.vy = 0.49f + f.depth * 0.41f + (hash8(i, 97) & 15) * 0.015f;
        respawn_flake(f, true);
    }
}

static void reset_all() {
    spawn_lamps();
    spawn_flakes();
    s_frame = 0;
}

static void update_flakes(uint32_t dt_ms) {
    // Time-based, not frame-based: if a frame is late the snow does not slow
    // down with it. 50 ms is the reference tick (the host GIF renderer).
    float k = page_dt_scale(dt_ms);
    for (int i = 0; i < kFlakeCount; ++i) {
        Flake& f = s_st->flakes[i];
        f.y += f.vy * k;
        if (f.y >= ground_top((int)f.x)) respawn_flake(f, false);
    }
}

// depth 0/1 fall behind the tree, depth 2 (largest, brightest) in front.
static void draw_flakes(uint16_t* buf, int lo, int hi) {
    for (int i = 0; i < kFlakeCount; ++i) {
        const Flake& f = s_st->flakes[i];
        if (f.depth < lo || f.depth > hi) continue;
        int x = (int)f.x, y = (int)f.y;
        int q = f.depth == 0 ? 110 : (f.depth == 1 ? 190 : 250);
        uint16_t* p = &buf[y * kW + x];
        *p = lerp565(*p, TFT_WHITE, q);
        if (f.depth == 2) {
            buf[y * kW + x + 1] = lerp565(buf[y * kW + x + 1], TFT_WHITE, 110);
            buf[(y + 1) * kW + x] = lerp565(buf[(y + 1) * kW + x], TFT_WHITE, 110);
            // No motion-blur trail: after the last speed easing f.vy is small
            // enough that slow snow reads clearly without one.
        }
    }
}

// ---- public API ----------------------------------------------------------

void christmas_init(Sprite* canvas) { s_canvas = canvas; }

void christmas_set_active(bool active) {
    if (active == s_active) return;
    s_active = active;
    if (active) s_needsReset = true;
    else {
        heap_caps_free(s_st);
        s_st = nullptr;
    }
    C6_LOG("christmas %s", active ? "on" : "off");
}

bool christmas_is_active() { return s_active; }

bool christmas_step(uint32_t now_ms) {
    if (!s_canvas || !s_active) return false;
    // Retry each frame, like fireworks_step: a short LPRAM shortage on a
    // page switch must not leave the page permanently blank.
    if (!s_st) {
        s_st = (XmasState*)heap_caps_malloc_prefer(
            sizeof(XmasState), 2,
            (uint32_t)MALLOC_CAP_RTCRAM, (uint32_t)MALLOC_CAP_8BIT);
        if (!s_st) return false;
    }
    if (s_needsReset) {
        reset_all();
        s_lastStepMs = 0;
        s_needsReset = false;
    }
    uint32_t dt = 0;
    if (!page_step_gate(s_lastStepMs, now_ms, kPageStepMs, dt)) return false;

    uint16_t* buf = s_canvas->data();
    draw_background(buf);
    draw_flakes(buf, 0, 1);
    draw_trunk(buf);
    draw_ground(buf);
    draw_tree(buf);
    draw_star(buf, s_frame);
    update_flakes(dt);
    draw_lamps(buf, s_frame);
    // Light bouncing off the snow at the foot of the tree (and up the trunk).
    // Centre it above the snow line with a radius that fits inside the panel:
    // a glow centred on ground_top() lost its lower half to the clip.
    addGlow(buf, kCX, ground_top(kCX) - 8, 30, kGold, 48);
    draw_flakes(buf, 2, 2);
    s_frame++;
    return true;
}
