// Host stubs for the few ESP-side symbols aquarium.cpp / weather.cpp reach.
// Keeps the real project sources compilable on the host unchanged.
#include "settings.h"
#include "display.h"
#include <stdint.h>

// settings.cpp pulls in NVS/esp_timer; the defaults in the struct are all
// the renderer needs, so provide the two symbols aquarium.cpp uses.
Settings g_settings;
void settings_mark_dirty() {}

void display_set_flip(bool) {}
void display_set_mirror_x(bool) {}
void display_set_backlight_duty(int) {}
void display_present() {}
bool display_poll_boot_press(uint32_t) { return false; }

// No STA on the host, so weather_service() never starts the fetch task and
// the page keeps its initial labels.
bool wifi_sta_connected() { return false; }

// Virtual microsecond clock driven by the renderer (LVGL tick / spaceman).
int64_t g_hostNowUs = 0;
int64_t esp_timer_get_time(void) { return g_hostNowUs; }
