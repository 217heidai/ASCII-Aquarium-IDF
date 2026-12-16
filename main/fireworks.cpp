// Fireworks (cyber) page. Particle algorithm after Adafruit Industries'
// fireworks demo by Limor Fried/Ladyada (MIT license) —
// https://github.com/codepope/fireworks-esp32 — reimplemented against the
// project's Sprite API. Adds a rocket launch phase, gravity, per-particle
// trail (willow), multi-colour bursts, twinkle and secondary break bursts;
// the per-frame fillSprite black clear replaces the demo's erase step.
#include "fireworks.h"
#include "page_step.h"
#include "gfx.h"
#include "display.h"  // SCREEN_W / SCREEN_H
#include "c6_log.h"
#include "esp_heap_caps.h"
#include <stdlib.h>
#include <math.h>

static const int kMaxParticles = 320;
static const int kMaxRockets = 3;
static const int kExplodeParticles = 64;      // per primary burst
static const int kSecondaryParticles = 14;    // per secondary break
static const int kBreakPercent = 22;          // % of primaries that re-break
static const float kGravity = 0.05f;          // px/frame^2
static const float kFade = 0.02f;             // life lost per frame (~2 s)
static const float kBreakAt = 0.5f;           // life fraction that triggers re-break
static const float kTrailLen = 3.5f;          // trail length, in frames
static const float kRocketSpeed = -4.5f;      // px/frame upward
static const int kRocketTail = 8;             // rocket trail length, px
static const uint32_t kLaunchMinMs = 400;
static const uint32_t kLaunchMaxMs = 900;

static Sprite* s_canvas = nullptr;
static bool s_active = false;
static bool s_needsReset = false;
static uint32_t s_lastStepMs = 0;
static uint32_t s_nextLaunchMs = 0;

struct Particle {
    float x, y, vx, vy;
    float life;
    uint16_t color;
    bool secondary;   // true = already a secondary-break fragment
    bool willBreak;   // true = primary will re-break at mid-life
};
// Prefer RTC fast memory (LPRAM): on the C6 every RAM-type heap carries
// MALLOC_CAP_DMA, so MALLOC_CAP_8BIT / plain malloc still eat the DMA that
// AP auth/DHCP need. RTCRAM is the only type without the DMA cap. Falls
// back to normal RAM when LPRAM is short.
static Particle* s_particles = nullptr;  // allocated on activate, freed on deactivate

struct Rocket { float x, y, vy; float targetY; uint16_t color; bool active; };
static Rocket s_rockets[kMaxRockets];

// Warm palette, red-leaning: gold / orange / orange-red / bright red /
// pure red / crimson / pink.
static const uint16_t kPalette[] = {
    rgb565(255, 220, 40), rgb565(255, 150, 0), rgb565(255, 70, 20),
    rgb565(255, 20, 20), rgb565(230, 0, 0), rgb565(190, 0, 40),
    rgb565(255, 90, 140),
};
static const int kPaletteCount = sizeof(kPalette) / sizeof(kPalette[0]);

static uint16_t randomColor() { return kPalette[rand() % kPaletteCount]; }
static float frand(float a, float b) { return a + (b - a) * ((float)rand() / RAND_MAX); }

// Round-robin particle allocator. If the pool is full, recycle the dimmest
// slot instead of dropping the burst: dropping truncated the ring mid-way,
// leaving a visible fan-shaped gap in the explosion. Only nearly-spent
// particles (life < kRecycleLife) are eligible, so fresh bursts are safe.
static const float kRecycleLife = 0.35f;
static int s_pcursor = 0;
static Particle* allocParticle() {
    int victim = -1;
    float lowest = kRecycleLife;
    for (int n = 0; n < kMaxParticles; n++) {
        int i = (s_pcursor + n) % kMaxParticles;
        if (s_particles[i].life <= 0.0f) {
            s_pcursor = (i + 1) % kMaxParticles;
            return &s_particles[i];
        }
        if (s_particles[i].life < lowest) {
            lowest = s_particles[i].life;
            victim = i;
        }
    }
    if (victim < 0) return nullptr;
    s_pcursor = (victim + 1) % kMaxParticles;
    return &s_particles[victim];
}

static void reset_all() {
    for (int i = 0; i < kMaxParticles; i++) s_particles[i].life = 0.0f;
    for (int i = 0; i < kMaxRockets; i++) s_rockets[i].active = false;
    s_pcursor = 0;
    s_nextLaunchMs = 0;
}

static void launch_rocket() {
    for (int i = 0; i < kMaxRockets; i++) {
        if (!s_rockets[i].active) {
            Rocket& r = s_rockets[i];
            r.x = (float)(rand() % (SCREEN_W - 40)) + 20.0f;
            r.y = (float)SCREEN_H - 1;
            r.vy = kRocketSpeed + frand(-0.6f, 0.0f);
            r.targetY = frand(30.0f, 130.0f);
            r.color = randomColor();
            r.active = true;
            return;
        }
    }
}

// Primary burst: ring of particles, each its own colour.
static void explode(float x, float y) {
    float base = frand(0.0f, 2.0f * 3.14159265f);
    float dg = 2.0f * 3.14159265f / kExplodeParticles;
    for (int i = 0; i < kExplodeParticles; i++) {
        Particle* p = allocParticle();
        if (!p) return;
        float ang = base + dg * (float)i;
        float speed = frand(1.6f, 4.4f);
        p->x = x;
        p->y = y;
        p->vx = cosf(ang) * speed;
        p->vy = sinf(ang) * speed;
        p->life = 1.0f;
        p->color = randomColor();
        p->secondary = false;
        p->willBreak = (rand() % 100) < kBreakPercent;
    }
}

// Secondary break: a smaller orange burst of fragments.
static void secondary_burst(float x, float y) {
    float base = frand(0.0f, 2.0f * 3.14159265f);
    float dg = 2.0f * 3.14159265f / kSecondaryParticles;
    for (int i = 0; i < kSecondaryParticles; i++) {
        Particle* p = allocParticle();
        if (!p) return;
        float ang = base + dg * (float)i;
        float speed = frand(0.6f, 2.0f);
        p->x = x;
        p->y = y;
        p->vx = cosf(ang) * speed;
        p->vy = sinf(ang) * speed;
        p->life = 0.6f;
        p->color = rgb565(255, 140, 0);  // orange secondary burst
        p->secondary = true;
        p->willBreak = false;
    }
}

static void draw_rocket(Sprite& s, const Rocket& r) {
    int x = (int)r.x;
    for (int k = 0; k < kRocketTail; k++) {
        int y = (int)r.y + k;  // trail hangs below the head (it moves up)
        if (y >= SCREEN_H) break;
        // Bigger and brighter: a 3x3 dot per step instead of a single pixel.
        s.fillCircle(x, y, 1, k == 0 ? TFT_WHITE : scaleRgb565(r.color, 1.0f - 0.08f * k));
    }
}

static void step_particles(float dtScale) {
    Sprite& s = *s_canvas;
    for (int i = 0; i < kMaxParticles; i++) {
        Particle& p = s_particles[i];
        if (p.life <= 0.0f) continue;

        // Secondary break: a primary re-bursts at mid-life.
        if (p.willBreak && p.life < kBreakAt) {
            secondary_burst(p.x, p.y);
            p.life = 0.0f;
            continue;
        }

        p.vy += kGravity * dtScale;
        p.x += p.vx * dtScale;
        p.y += p.vy * dtScale;
        p.life -= kFade * dtScale;
        if (p.life <= 0.0f) continue;
        if (p.x < 0.0f || p.x >= SCREEN_W || p.y < 0.0f || p.y >= SCREEN_H) {
            p.life = 0.0f;
            continue;
        }

        // Gamma brightness (^0.25): keeps particles bright even longer,
        // compensating the beam splitter's dimming; sqrt-sqrt is far cheaper
        // than powf on soft-float.
        float br = sqrtf(sqrtf(p.life));

        // Head: a big dot at full brightness.
        s.fillCircle((int)p.x, (int)p.y, 2, scaleRgb565(p.color, br));

        // Tapered tail: three steps getting thinner and dimmer, running
        // from the head back along the velocity vector.
        float seg = kTrailLen / 3.0f * dtScale;
        s.fillCircle((int)(p.x - p.vx * seg), (int)(p.y - p.vy * seg), 1,
                     scaleRgb565(p.color, br * 0.95f));
        s.fillCircle((int)(p.x - p.vx * seg * 2.0f), (int)(p.y - p.vy * seg * 2.0f), 1,
                     scaleRgb565(p.color, br * 0.7f));
        s.drawPixel((int)(p.x - p.vx * seg * 3.0f), (int)(p.y - p.vy * seg * 3.0f),
                    scaleRgb565(p.color, br * 0.5f));
    }
}

void fireworks_init(Sprite* canvas) { s_canvas = canvas; }

void fireworks_set_active(bool active) {
    if (active == s_active) return;
    s_active = active;
    if (active) s_needsReset = true;
    else {
        heap_caps_free(s_particles);
        s_particles = nullptr;
    }
    C6_LOG("fireworks %s", active ? "on" : "off");
}

bool fireworks_is_active() { return s_active; }

bool fireworks_step(uint32_t now_ms) {
    if (!s_canvas || !s_active) return false;
    // Retry each frame: a short memory shortage on a direct page switch
    // must not leave the page permanently blank.
    if (!s_particles) {
        s_particles = (Particle*)heap_caps_malloc_prefer(
            kMaxParticles * sizeof(Particle), 2,
            (uint32_t)MALLOC_CAP_RTCRAM, (uint32_t)MALLOC_CAP_8BIT);
        if (!s_particles) return false;
    }
    if (s_needsReset) {
        reset_all();
        s_lastStepMs = 0;
        s_needsReset = false;
    }
    uint32_t dt_ms = 0;
    if (!page_step_gate(s_lastStepMs, now_ms, kPageStepMs, dt_ms)) return false;
    float k = page_dt_scale(dt_ms);

    // Unsigned difference, so the 49.7-day ms wrap does not stall launches.
    if (s_nextLaunchMs == 0 || (int32_t)(now_ms - s_nextLaunchMs) >= 0) {
        launch_rocket();
        s_nextLaunchMs = now_ms + kLaunchMinMs + rand() % (kLaunchMaxMs - kLaunchMinMs);
    }

    Sprite& s = *s_canvas;
    s.fillSprite(TFT_BLACK);
    for (int i = 0; i < kMaxRockets; i++) {
        Rocket& r = s_rockets[i];
        if (!r.active) continue;
        r.y += r.vy * k;
        if (r.y <= r.targetY) {
            explode(r.x, r.y);
            r.active = false;
        } else {
            draw_rocket(s, r);
        }
    }
    step_particles(k);
    return true;
}
