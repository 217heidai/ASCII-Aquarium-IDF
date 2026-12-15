// Offline renderer for the LVGL weather page. Compiles the project's own
// weather.cpp, weather_img.c and fonts against LVGL built for the host,
// then captures the display flush as raw RGB565 frames.
//
// The page, fonts, icons and layout are the real firmware sources; only the
// ESP-side services are stubbed (no STA, no fetch task). weather_service()
// still drives the clock, the scrolling text and the spaceman frames.
#include "lvgl.h"
#include "weather.h"
#include "display.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>

extern int64_t g_hostNowUs;

// Clock state lives in aquarium.cpp on the device; the renderer advances it.
// (Only linked into the weather renderer, so no duplicate symbols.)
int g_clkYear = 2026, g_clkMonth = 12, g_clkDay = 15;
int g_clkHour = 10, g_clkMin = 52, g_clkSec = 0;

static uint16_t g_frame[SCREEN_W * SCREEN_H];

static void flush_cb(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map) {
    const int32_t w = area->x2 - area->x1 + 1;
    const int32_t h = area->y2 - area->y1 + 1;
    for (int32_t y = 0; y < h; ++y) {
        // LVGL's buffer stride is the full display width, even for a partial
        // (dirty-area) flush.
        memcpy(&g_frame[(area->y1 + y) * SCREEN_W + area->x1],
               px_map + (size_t)y * SCREEN_W * 2, (size_t)w * 2);
    }
    lv_display_flush_ready(disp);
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: render_weather <frames> <output.rgb>\n");
        return 2;
    }
    const int want = atoi(argv[1]);
    FILE* out = fopen(argv[2], "wb");
    if (!out) { perror(argv[2]); return 1; }

    lv_init();
    static uint16_t lvbuf[SCREEN_W * SCREEN_H];
    lv_display_t* disp = lv_display_create(SCREEN_W, SCREEN_H);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(disp, lvbuf, nullptr, sizeof(lvbuf),
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(disp, flush_cb);

    weather_create_page();  // hidden by default
    weather_toggle();       // show it, exactly like setDevicePage()

    // No STA on the host, so the fetch task never starts and s_uiDirty stays
    // false: the page keeps weather_create_page()'s initial labels.
    for (int i = 0; i < want; ++i) {
        g_hostNowUs += 50000;              // 50 ms per emitted frame
        lv_tick_inc(50);
        if (i % 20 == 19) g_clkSec++;      // 1 Hz at 20 fps
        weather_service();
        lv_timer_handler();                // drives label scroll / bar anim
        lv_obj_invalidate(lv_scr_act());
        lv_refr_now(disp);
        fwrite(g_frame, sizeof(uint16_t), SCREEN_W * SCREEN_H, out);
    }
    fclose(out);
    printf("%d\n", want);
    return 0;
}
