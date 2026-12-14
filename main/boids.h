// Boids flocking page, ported from xanderchinxyz/OpenGhost
// (boids.py, MIT). Reimplemented against the project's Sprite API:
// ~70 boids follow the three flocking rules (separation, cohesion,
// alignment) with a static spatial grid for neighbour lookup, and are
// drawn as speed-coloured circles into the shared canvas. No network,
// no task, no heap: all state is static. Parameters are the Python
// ones rescaled from 720 px to 240 px (visual range 50->17, min
// distance 20->7, speed limit 10->3.3). BOOT cycles aquarium ->
// weather -> code rain -> creative -> heart -> lorenz -> boids ->
// aquarium.
#pragma once

#include <stdint.h>

class Sprite;

// One-time init: bind the shared canvas. Call once from app_main,
// after display_init().
void boids_init(Sprite* canvas);
// Show/hide the boids page. Activating re-randomises the flock.
// The fish render overwrites the canvas when it is off.
void boids_set_active(bool active);
bool boids_is_active();
// Advance the flock if 50 ms elapsed since the last step and draw it
// into the canvas. Returns true when the canvas changed (caller then
// presents). Call from the main loop, under the LVGL lock (same rule
// as the aquarium render: the canvas is shared with the flush task).
bool boids_step(uint32_t now_ms);
