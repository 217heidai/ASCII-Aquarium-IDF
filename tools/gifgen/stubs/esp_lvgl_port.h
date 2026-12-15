// Host stub: LVGL runs on one thread in the renderer, so the port lock is
// a no-op (weather_create_page() / weather_service() call it unconditionally).
#pragma once
#include <stdint.h>
static inline bool lvgl_port_lock(int timeout_ms) { (void)timeout_ms; return true; }
static inline void lvgl_port_unlock() {}
