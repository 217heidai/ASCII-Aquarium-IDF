// Offline renderer for the aquarium page: the project's own gfx.cpp +
// aquarium.cpp, driven in the exact order of app_main's main loop. Appends
// the Sprite canvas as raw RGB565 after every rendered frame.
//
//   clang++ ... render_aquarium.cpp gfx.cpp aquarium.cpp esp_stubs.cpp -o ...
#include "display.h"
#include "gfx.h"
#include "aquarium.h"
#include <cstdio>
#include <cstdlib>
#include <cstdint>

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: render_aquarium <frames> <output.rgb>\n");
        return 2;
    }
    const int want = atoi(argv[1]);
    FILE* out = fopen(argv[2], "wb");
    if (!out) { perror(argv[2]); return 1; }

    srand(20261215);  // stable host seed (device uses esp_random())
    static uint16_t buf[SCREEN_W * SCREEN_H];
    Sprite canvas(buf, SCREEN_W, SCREEN_H);
    aquarium_init(&canvas);

    // 50 ms per emitted frame keeps GIF time == simulated time: the sim
    // integrates by dt, so sampling at 20 fps instead of the board's 30
    // does not change how fast the fish move.
    uint32_t now = 0;
    const float dt = 0.05f;
    for (int i = 0; i < want; ++i) {
        now += 50;
        aquarium_update_clock(now);
        aquarium_service_light_schedule(now);
        aquarium_service_auto_sky(now);
        aquarium_service_background_rainbow(now);
        aquarium_service_auto_feed(now);
        aquarium_update_flakes(dt);
        aquarium_update_bubbles(dt);
        aquarium_update_fish(dt);
        aquarium_update_octopus(now, dt);
        aquarium_update_seahorse(now, dt);
        aquarium_update_snail(now, dt);
        aquarium_update_jellyfish(now, dt);
        aquarium_keep_visitors_separated();
        aquarium_render();
        fwrite(canvas.data(), sizeof(uint16_t), SCREEN_W * SCREEN_H, out);
    }
    fclose(out);
    printf("%d\n", want);
    return 0;
}
