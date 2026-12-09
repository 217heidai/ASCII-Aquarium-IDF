// Aquarium engine: fish, creatures, background, seaweed, clock, HUD,
// light schedule. Ported from the Arduino sketch; see port-spec.md.
#pragma once

#include <stdint.h>
#include "gfx.h"
#include "settings.h"
#include "display.h"

// ---- Clock state (shared by the engine, the light schedule and the web UI) ----
// Current clock (manual/NTP driven). Seconds advance by updateClock().
extern int g_clkYear, g_clkMonth, g_clkDay, g_clkHour, g_clkMin, g_clkSec;
extern bool g_clockTickValid;  // true once the clock has ticked at least once

// ---- Engine entry points (called from app_main in the sketch's loop order) ----
void aquarium_init(Sprite* canvas);   // setup pools, mirrors, metrics, populations
void aquarium_update_clock(uint32_t now_ms);  // updateClock (1 Hz tick)
void aquarium_service_light_schedule(uint32_t now_ms);
void aquarium_service_auto_sky(uint32_t now_ms);
void aquarium_service_background_rainbow(uint32_t now_ms);
void aquarium_service_auto_feed(uint32_t now_ms);
void aquarium_update_flakes(float dt);
void aquarium_update_bubbles(float dt);
void aquarium_update_fish(float dt);
void aquarium_update_octopus(uint32_t now_ms, float dt);
void aquarium_update_seahorse(uint32_t now_ms, float dt);
void aquarium_update_snail(uint32_t now_ms, float dt);
void aquarium_update_jellyfish(uint32_t now_ms, float dt);
void aquarium_keep_visitors_separated();
void aquarium_render();  // renderFrame: draws the whole scene into the canvas
// Feed a pellet at (x, y) — BOOT button and the web /feed endpoint.
void aquarium_spawn_flake(float x, float y);
// Apply a display flip change (panel mirror is handled by the display layer).
void aquarium_set_display_flip(bool flip);

// ---- Lighting (backlight + ambient; ambient is a no-op on C6) ----
void aquarium_apply_lighting();          // applyLightingOutputs
void aquarium_apply_lcd_backlight();     // applyLcdBacklight
void aquarium_attach_lighting();         // attachLightingPin / initLightingHardware
void aquarium_cycle_background_style();  // backgroundCycleIndex (web /cycle-bg)
uint32_t aquarium_fps();                 // last measured frame rate (for HUD)

// ---- Clock helpers (used by the web UI) ----
void aquarium_reset_clock_tick();
void aquarium_add_clock_minute(int delta);
void aquarium_set_clock_time(int hour, int minute);
bool aquarium_is_leap_year(int year);
int aquarium_days_in_month(int year, int month);
void aquarium_normalize_clock_date();
