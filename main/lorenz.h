// Lorenz attractor page, ported from xanderchinxyz/OpenGhost
// (lorenz_attractor.py, MIT). Reimplemented against the project's
// Sprite API: the Lorenz system is integrated in float, the trail is
// a circular buffer of int16 fixed-point points (x100), and the trail
// is recentered, rotated (X 30 deg, Y auto-rotating) and drawn as a
// white polyline into the shared canvas. No network, no task, no heap:
// all state is static. The original kept 3000 float points (36 KB);
// this port keeps 1000 fixed-point points (~6 KB) so it fits the
// ~28 KB default heap left after display init. BOOT cycles aquarium
// -> weather -> code rain -> creative -> heart -> lorenz -> boids ->
// aquarium.
#pragma once

#include <stdint.h>

class Sprite;

// One-time init: bind the shared canvas. Call once from app_main,
// after display_init().
void lorenz_init(Sprite* canvas);
// Show/hide the Lorenz page. Activating restarts the attractor from
// the seed point. The fish render overwrites the canvas when it is off.
void lorenz_set_active(bool active);
bool lorenz_is_active();
// Advance the integration if 50 ms elapsed since the last step and
// draw the trail into the canvas. Returns true when the canvas
// changed (caller then presents). Call from the main loop, under the
// LVGL lock (same rule as the aquarium render: the canvas is shared
// with the flush task).
bool lorenz_step(uint32_t now_ms);
