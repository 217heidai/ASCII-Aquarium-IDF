// Weather page (HoloCubic weather app GUI ported from AIO, GPL-3.0;
// layout, weather-code map, air-quality derivation and image assets
// follow AIO's weather_gui.c / weather.cpp / weather_image.h).
// A second LVGL page showing Amap live weather for today only (no
// forecast), part of the BOOT cycle / web page API. Fetches plain HTTP from
// restapi.amap.com (no TLS) in a background task so the aquarium
// animation never blocks.
#pragma once

#include <stdint.h>

// Create the LVGL weather page (hidden). Call once from app_main,
// after display_init(). The fetch task is NOT started here: it starts
// from weather_service() only when the weather page opens while STA is
// connected (the fetch's DNS/HTTP allocations still draw DMA during
// association, where the canvas leaves little headroom; by the time the
// page opens, AP DHCP is long done). Its stack lives in RTCRAM.
void weather_init();
// Create only the LVGL weather page (hidden), without the fetch task.
void weather_create_page();
// Start only the fetch task, without creating the LVGL page.
void weather_start_task();
// Show/hide the weather page (BOOT cycle and setDevicePage).
void weather_toggle();
// True while the weather page is shown (aquarium sim/render paused).
bool weather_is_active();
// Apply pending label updates from the fetch task. Call once per frame
// from the main loop (the only task that touches LVGL). The fetch task
// never calls LVGL itself: it only updates data + a dirty flag, because
// its 5 s LVGL lock cycle starved the AP DHCP server (no-weather test
// passed, full firmware failed). See weather.cpp.
void weather_service();
