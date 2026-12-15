// Christmas tree page, ported from Bodmer's "A seasonal (Xmas) TFT sketch"
// (Arduino forum, Dec 2016). Draws the same six-layer triangle tree with a
// dark-grey trunk and rainbow lights on each layer's three corners, plus a
// gold star, background stars and falling snow.
#include "christmas.h"
#include "gfx.h"
#include "display.h"  // SCREEN_W / SCREEN_H
#include "c6_log.h"
#include "esp_heap_caps.h"
#include <stdlib.h>
#include <math.h>

static const uint32_t kStepMs = 50;  // ~20 fps
static const int kTreeCx = 120;      // w/2

static const uint16_t kSky = TFT_BLACK;                 // pure black
static const uint16_t kLeafTop = rgb565(0, 180, 75);    // bright green
static const uint16_t kLeafBottom = rgb565(0, 55, 22);  // dark green
static const uint16_t kTrunk = TFT_DARKGREY;
static const uint16_t kStarColor = rgb565(255, 220, 0);

// Bodmer's 6 layers, for a 240x240 screen: layer n (n=2..7) has apex
// (w/2, n*30-40) and base corners (w/2 +- n*15, n*30).
struct Layer { int top, bottom, half; };
static const Layer kLayers[6] = {
    {20, 60, 30}, {50, 90, 45}, {80, 120, 60},
    {110, 150, 75}, {140, 180, 90}, {170, 210, 105},
};

// Lights sit on each layer's apex + two base corners (18), plus one more.
static const int kLightCount = 19;
struct Light { int x, y; uint16_t color; float phase; };

// Falling snow.
static const int kSnowCount = 60;
struct Snow { float x, y, vy; };

// Fixed background stars in the sky.
static const int kBgStarCount = 20;
struct BgStar { int x, y; uint8_t dim; };

// All per-page state lives in one allocation, preferably in RTC fast memory
// (LPRAM): on the C6 every RAM-type heap carries MALLOC_CAP_DMA, so plain
// malloc would cost the AP auth/DHCP buffers. Freed on page close.
struct XmasState {
    Light lights[kLightCount];
    Snow snow[kSnowCount];
    BgStar bgStars[kBgStarCount];
};
static XmasState* s_st = nullptr;

static Sprite* s_canvas = nullptr;
static bool s_active = false;
static bool s_needsReset = false;
static uint32_t s_lastStepMs = 0;
static uint32_t s_frame = 0;

static float frand(float a, float b) { return a + (b - a) * ((float)rand() / RAND_MAX); }

// Bodmer's rainbow(): value 0..127 maps to a spectrum blue -> green -> red.
static uint16_t rainbow(int value) {
    int red = 0, green = 0, blue = 0;
    int quadrant = value / 32;
    if (quadrant == 0) { blue = 31; green = 2 * (value % 32); red = 0; }
    else if (quadrant == 1) { blue = 31 - (value % 32); green = 63; red = 0; }
    else if (quadrant == 2) { blue = 0; green = 63; red = value % 32; }
    else { blue = 0; green = 63 - 2 * (value % 32); red = 31; }
    return (uint16_t)((red << 11) + (green << 5) + blue);
}

static uint16_t lerp565(uint16_t a, uint16_t b, float t) {
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    int ar = (a >> 11) & 0x1F, ag = (a >> 5) & 0x3F, ab = a & 0x1F;
    int br = (b >> 11) & 0x1F, bg = (b >> 5) & 0x3F, bb = b & 0x1F;
    return (uint16_t)((((ar + (int)((br - ar) * t)) << 11) |
                       ((ag + (int)((bg - ag) * t)) << 5) |
                       (ab + (int)((bb - ab) * t))));
}

// Filled isosceles triangle with apex (kTreeCx, top) and base at `bottom`.
static void fillLayer(Sprite& s, const Layer& L) {
    for (int y = L.top; y <= L.bottom; y++) {
        int h = L.half * (y - L.top) / (L.bottom - L.top);
        float t = (float)(y - L.top) / (L.bottom - L.top);
        s.drawFastHLine(kTreeCx - h, y, h * 2 + 1, lerp565(kLeafTop, kLeafBottom, t));
    }
}

// Five-point star outline.
static void drawStar(Sprite& s, int cx, int cy, int r, uint16_t color) {
    int ox[5], oy[5], ix[5], iy[5];
    for (int i = 0; i < 5; i++) {
        float a = -1.5707963f + i * 1.2566371f;
        ox[i] = cx + (int)(r * cosf(a));
        oy[i] = cy + (int)(r * sinf(a));
        float b = a + 0.6283185f;
        ix[i] = cx + (int)(r * 0.45f * cosf(b));
        iy[i] = cy + (int)(r * 0.45f * sinf(b));
    }
    for (int i = 0; i < 5; i++) {
        s.drawLine(ox[i], oy[i], ix[i], iy[i], color);
        s.drawLine(ix[i], iy[i], ox[(i + 1) % 5], oy[(i + 1) % 5], color);
    }
}

static void spawn_lights() {
    int n = 0;
    for (int i = 0; i < 6; i++) {
        const Layer& L = kLayers[i];
        s_st->lights[n++] = {kTreeCx, L.top, rainbow(n * 128 / kLightCount), frand(0.0f, 6.28318f)};
        s_st->lights[n++] = {kTreeCx - L.half, L.bottom, rainbow(n * 128 / kLightCount), frand(0.0f, 6.28318f)};
        s_st->lights[n++] = {kTreeCx + L.half, L.bottom, rainbow(n * 128 / kLightCount), frand(0.0f, 6.28318f)};
    }
    s_st->lights[n++] = {kTreeCx, 210, rainbow(n * 128 / kLightCount), frand(0.0f, 6.28318f)};
}

static void spawn_snow() {
    for (int i = 0; i < kSnowCount; i++) {
        s_st->snow[i].x = frand(0.0f, (float)SCREEN_W);
        s_st->snow[i].y = frand(0.0f, (float)SCREEN_H);
        s_st->snow[i].vy = frand(0.4f, 1.2f);
    }
}

static void spawn_bgstars() {
    for (int i = 0; i < kBgStarCount; i++) {
        s_st->bgStars[i].x = rand() % SCREEN_W;
        s_st->bgStars[i].y = rand() % 150;
        s_st->bgStars[i].dim = rand() % 3;
    }
}

static void reset_all() {
    spawn_lights();
    spawn_snow();
    spawn_bgstars();
    s_frame = 0;
}

static void draw_tree(Sprite& s) {
    // Bodmer's trunk: fillRect(w/2 - w/20, h - h/6, w/10, h/6) -> (108,200,24,40).
    s.fillRect(108, 200, 24, 40, kTrunk);
    for (int i = 0; i < 6; i++) fillLayer(s, kLayers[i]);
}

static void draw_lights(Sprite& s) {
    for (int i = 0; i < kLightCount; i++) {
        Light& l = s_st->lights[i];
        float tw = 0.5f + 0.5f * sinf(l.phase + (float)s_frame * 0.22f);
        s.fillCircle(l.x, l.y, 3, scaleRgb565(l.color, 0.4f + 0.6f * tw));
        l.phase += frand(0.02f, 0.08f);
    }
}

static void draw_snow(Sprite& s) {
    for (int i = 0; i < kSnowCount; i++) {
        Snow& sn = s_st->snow[i];
        sn.y += sn.vy;
        if (sn.y > SCREEN_H) {
            sn.y = -1.0f;
            sn.x = frand(0.0f, (float)SCREEN_W);
        }
        s.fillCircle((int)sn.x, (int)sn.y, 1, scaleRgb565(TFT_WHITE, 0.7f));
    }
}

static void draw_sky(Sprite& s) {
    for (int i = 0; i < kBgStarCount; i++) {
        BgStar& st = s_st->bgStars[i];
        uint16_t c = st.dim == 0 ? TFT_WHITE : (st.dim == 1 ? TFT_LIGHTGREY : TFT_DARKGREY);
        s.drawPixel(st.x, st.y, c);
    }
}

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
    if (s_lastStepMs != 0 && now_ms - s_lastStepMs < kStepMs) return false;
    s_lastStepMs = now_ms;

    Sprite& s = *s_canvas;
    s.fillSprite(kSky);
    draw_sky(s);
    draw_tree(s);
    // Gold star above the apex, blinking.
    float starB = 0.6f + 0.4f * sinf((float)s_frame * 0.15f);
    drawStar(s, kTreeCx, 14, 9, scaleRgb565(kStarColor, starB));
    draw_lights(s);
    draw_snow(s);
    s_frame++;
    return true;
}
