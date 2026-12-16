// Aquarium on ESP-IDF + LVGL 9. Entry point.
// Loop order mirrors the Arduino sketch's loop() (see port-spec.md §8.5).
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_flash.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "nvs_flash.h"

#include "settings.h"
#include "display.h"
#include "aquarium.h"
#include "coderain.h"
#include "clock.h"
#include "starfield.h"
#include "molecules.h"
#include "cube.h"
#include "heartbeat.h"
#include "lorenz.h"
#include "boids.h"
#include "fireworks.h"
#include "christmas.h"
#include "weather.h"
#include "wifi_portal.h"
#include "c6_log.h"
#include "page_step.h"  // kPageMaxDtMs, shared dt ceiling

static uint32_t now_ms() {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

extern "C" void app_main(void) {
    C6_LOG("aquarium starting (ESP-IDF + LVGL 9)");
    // Flash chip ID (for the QIO check): e.g. 0xEF4018 = Winbond W25Q128.
    uint32_t flashId = 0;
    if (esp_flash_read_id(esp_flash_default_chip, &flashId) == ESP_OK) {
        C6_LOG("flash id=0x%06X", (unsigned)flashId);
    }

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    } else {
        ESP_ERROR_CHECK(err);
    }

    settings_load();
    // WiFi before display: esp_wifi_init takes DMA heap first, else LVGL
    // leaves too little and the AP never completes association ("m f auth").
    wifi_portal_start();
    Sprite* canvas = display_init();
    aquarium_attach_lighting();
    aquarium_init(canvas);
    coderain_init(canvas);
    clock_init(canvas);
    starfield_init(canvas);
    molecules_init(canvas);
    cube_init(canvas);
    heartbeat_init(canvas);
    lorenz_init(canvas);
    boids_init(canvas);
    fireworks_init(canvas);
    christmas_init(canvas);
    weather_init();
    C6_LOG("heap after weather_init: dma=%u largest=%u default=%u largest=%u",
           heap_caps_get_free_size(MALLOC_CAP_DMA),
           heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
           heap_caps_get_free_size(MALLOC_CAP_DEFAULT),
           heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT));

    C6_LOG("setup done");

    uint32_t lastFrameMs = now_ms();
    while (true) {
        uint32_t frameStart = now_ms();
        float dt = (frameStart - lastFrameMs) / 1000.0f;
        lastFrameMs = frameStart;
        if (dt <= 0.0f) dt = 0.001f;
        // Same ceiling as page_step_gate(): both clamp a long stall to 50 ms,
        // though the two dt values have different baselines (this one is
        // per-frame, the gate's is per-step).
        const float kMaxDt = (float)kPageMaxDtMs / 1000.0f;
        if (dt > kMaxDt) dt = kMaxDt;

        // WiFi / web / time services
        wifi_service(frameStart);
        wifi_portal_service();
        aquarium_update_clock(frameStart);
        settings_service(frameStart);

        // Lighting / background services
        aquarium_service_light_schedule(frameStart);
        aquarium_service_auto_sky(frameStart);
        aquarium_service_background_rainbow(frameStart);
        aquarium_service_auto_feed(frameStart);

        // Weather label updates (fetch task only sets a dirty flag;
        // the labels are applied here, in the main task).
        weather_service();

        // Simulation updates + render run only on the aquarium page. On the
        // other pages the fish pause (clock/services/wifi keep running).
        if (!weather_is_active()) {
            if (coderain_is_active()) {
                // Code rain: step at 100 ms; redraw + present only on a
                // step, under the same LVGL lock as the aquarium render
                // (the canvas is shared with the flush task).
                lvgl_port_lock(0);
                if (coderain_step(frameStart)) display_present();
                lvgl_port_unlock();
            } else if (clock_is_active()) {
                // Clock face: every frame, same lock rule.
                lvgl_port_lock(0);
                if (clock_step(frameStart)) display_present();
                lvgl_port_unlock();
            } else if (starfield_is_active()) {
                lvgl_port_lock(0);
                if (starfield_step(frameStart)) display_present();
                lvgl_port_unlock();
            } else if (molecules_is_active()) {
                lvgl_port_lock(0);
                if (molecules_step(frameStart)) display_present();
                lvgl_port_unlock();
            } else if (cube_is_active()) {
                lvgl_port_lock(0);
                if (cube_step(frameStart)) display_present();
                lvgl_port_unlock();
            } else if (heartbeat_is_active()) {
                // Dynamic heart: every frame, same lock rule.
                lvgl_port_lock(0);
                if (heartbeat_step(frameStart)) display_present();
                lvgl_port_unlock();
            } else if (lorenz_is_active()) {
                // Lorenz attractor: every frame, same lock rule.
                lvgl_port_lock(0);
                if (lorenz_step(frameStart)) display_present();
                lvgl_port_unlock();
            } else if (boids_is_active()) {
                // Boids flocking: every frame, same lock rule.
                lvgl_port_lock(0);
                if (boids_step(frameStart)) display_present();
                lvgl_port_unlock();
            } else if (fireworks_is_active()) {
                lvgl_port_lock(0);
                if (fireworks_step(frameStart)) display_present();
                lvgl_port_unlock();
            } else if (christmas_is_active()) {
                lvgl_port_lock(0);
                if (christmas_step(frameStart)) display_present();
                lvgl_port_unlock();
            } else {
                aquarium_update_flakes(dt);
                aquarium_update_bubbles(dt);
                aquarium_update_fish(dt);
                aquarium_update_octopus(frameStart, dt);
                aquarium_update_seahorse(frameStart, dt);
                aquarium_update_snail(frameStart, dt);
                aquarium_update_jellyfish(frameStart, dt);
                aquarium_keep_visitors_separated();

                // Render + present. The canvas buffer is shared with the LVGL
                // task, which flushes it to the panel in 20-line chunks. The
                // render writes the buffer with no lock, and the LVGL task
                // (higher priority) can flush mid-render, so the panel shows
                // a half-old/half-new frame: the constant flicker. Hold the
                // lock across the render so the flush always reads a complete
                // frame (the lock is recursive, so display_present()'s nested
                // lock is safe; the next render blocks until the flush done).
                lvgl_port_lock(0);
                aquarium_render();
                display_present();
                lvgl_port_unlock();
            }
        }

        // BOOT button cycles the README page order; feed via /feed.
        // Same LVGL lock as setDevicePage(): both call *_set_active(), which
        // free the fireworks/christmas page state, and weather_toggle()
        // flips s_active. The lock is recursive, so weather_toggle's own
        // nested lock is fine.
        if (display_poll_boot_press(frameStart)) {
            lvgl_port_lock(0);
            if (weather_is_active()) {
                weather_toggle();           // weather off
                coderain_set_active(true);  // rain on
            } else if (coderain_is_active()) {
                coderain_set_active(false); // rain off
                clock_set_active(true);     // clock on
            } else if (clock_is_active()) {
                clock_set_active(false);
                starfield_set_active(true);
            } else if (starfield_is_active()) {
                starfield_set_active(false);
                molecules_set_active(true);
            } else if (molecules_is_active()) {
                molecules_set_active(false);
                cube_set_active(true);
            } else if (cube_is_active()) {
                cube_set_active(false);
                heartbeat_set_active(true); // heart on
            } else if (heartbeat_is_active()) {
                heartbeat_set_active(false); // heart off
                lorenz_set_active(true);     // lorenz on
            } else if (lorenz_is_active()) {
                lorenz_set_active(false);    // lorenz off
                boids_set_active(true);      // boids on
            } else if (boids_is_active()) {
                boids_set_active(false);        // boids off
                fireworks_set_active(true);     // fireworks on
            } else if (fireworks_is_active()) {
                fireworks_set_active(false);    // fireworks off
                christmas_set_active(true);     // christmas on
            } else if (christmas_is_active()) {
                christmas_set_active(false);    // christmas off -> aquarium
            } else {
                weather_toggle();           // weather on
            }
            lvgl_port_unlock();
        }

        // Frame pacing: target ~33 fps. A full-screen flush is 115 KB of
        // SPI DMA (~12 ms at 80 MHz). Floor the delay at
        // 1 tick (1 ms at 1000 Hz, so pdMS_TO_TICKS is exact): a slow frame
        // must not spin the loop and starve IDLE.
        uint32_t elapsed = now_ms() - frameStart;
        TickType_t delayTicks = pdMS_TO_TICKS(elapsed < 30 ? 30 - elapsed : 1);
        vTaskDelay(delayTicks ? delayTicks : 1);
    }
}
