// Aquarium on ESP-IDF + LVGL 9. Entry point.
// Loop order mirrors the Arduino sketch's loop() (see port-spec.md §8.5).
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "settings.h"
#include "display.h"
#include "aquarium.h"
#include "wifi_portal.h"
#include "c6_log.h"

static uint32_t now_ms() {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

extern "C" void app_main(void) {
    C6_LOG("aquarium starting (ESP-IDF + LVGL 9)");

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    } else {
        ESP_ERROR_CHECK(err);
    }

    settings_load();
    Sprite* canvas = display_init();
    aquarium_attach_lighting();
    aquarium_init(canvas);
    wifi_portal_start();

    C6_LOG("setup done");

    uint32_t lastFrameMs = now_ms();
    while (true) {
        uint32_t frameStart = now_ms();
        float dt = (frameStart - lastFrameMs) / 1000.0f;
        lastFrameMs = frameStart;
        if (dt <= 0.0f) dt = 0.001f;
        if (dt > 0.05f) dt = 0.05f;  // clamp a long stall to 50 ms (sketch)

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

        // Simulation updates
        aquarium_update_flakes(dt);
        aquarium_update_bubbles(dt);
        aquarium_update_fish(dt);
        aquarium_update_octopus(frameStart, dt);
        aquarium_update_seahorse(frameStart, dt);
        aquarium_update_snail(frameStart, dt);
        aquarium_update_jellyfish(frameStart, dt);
        aquarium_keep_visitors_separated();

        // Render + present
        aquarium_render();
        display_present();

        // BOOT button feeds a pellet
        if (display_poll_boot_press(frameStart)) {
            aquarium_spawn_flake(SCREEN_W / 2.0f, 8);
            C6_LOG("BOOT feed");
        }

        // Frame pacing: target ~30 fps. Floor the delay at 1 tick:
        // pdMS_TO_TICKS() is 0 below 10 ms at 100 Hz and vTaskDelay(0)
        // never blocks, so a slow frame spun the loop and starved IDLE.
        uint32_t elapsed = now_ms() - frameStart;
        TickType_t delayTicks = pdMS_TO_TICKS(elapsed < 33 ? 33 - elapsed : 1);
        vTaskDelay(delayTicks ? delayTicks : 1);
    }
}
