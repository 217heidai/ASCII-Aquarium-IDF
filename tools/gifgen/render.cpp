// Offline frame renderer for one animation page. Compiles the project's own
// gfx.cpp + <page>.cpp on the host and appends the Sprite canvas as raw
// RGB565 after every step, so the GIF shows exactly what the board draws.
//
//   clang++ ... -DPAGE=starfield -DPAGE_HEADER='"starfield.h"' render.cpp ...
#include "display.h"  // SCREEN_W / SCREEN_H (host stubs shadow ESP headers)
#include "gfx.h"
#include PAGE_HEADER
#include <cstdio>
#include <cstdlib>
#include <cstdint>

#define JOIN(a, b) a##b
#define JOIN2(a, b) JOIN(a, b)
#define P(suffix) JOIN2(PAGE, suffix)

// aquarium.cpp owns the clock on the device (aquarium_update_clock() runs on
// every main-loop frame), but it isn't linked into the single-page renderer.
int g_clkHour = 10, g_clkMin = 52, g_clkSec = 0;

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: render <frames> <output.rgb>\n");
        return 2;
    }
    const int want = atoi(argv[1]);
    FILE* out = fopen(argv[2], "wb");
    if (!out) { perror(argv[2]); return 1; }

    static uint16_t buf[SCREEN_W * SCREEN_H];
    Sprite canvas(buf, SCREEN_W, SCREEN_H);
    P(_init)(&canvas);
    P(_set_active)(true);

    // Each page gates its own step on kStepMs (50 ms, or 100 ms for code
    // rain); drive now_ms in 50 ms ticks and keep only frames that stepped.
    uint32_t now = 0;
    int made = 0;
    for (int tick = 0; made < want && tick < want * 20; ++tick) {
        now += 50;
        g_clkSec = (int)((now / 1000) % 60);  // 1 Hz, like aquarium_update_clock()
        if (!P(_step)(now)) continue;
        fwrite(canvas.data(), sizeof(uint16_t), SCREEN_W * SCREEN_H, out);
        made++;
    }
    fclose(out);
    P(_set_active)(false);
    printf("%d\n", made);
    return made == want ? 0 : 1;
}
