// Dynamic heart page (heartbeat_), ported from HoloCubic_AIO's
// LHLXW/heartbeat_ app (GPL-3.0). 45 charged particles form a beating
// heart: particles outside the heart outline are pulled to the centre,
// inside they push/pull each other on springs. Reimplemented against
// the project's Sprite API: AIO's 57.6 KB 8-bit buffer is not used (it
// truncated 16-bit colours to 8 bits), and the MPU6050 tilt input is
// absent on this board (acceleration is always 0). No network, no task,
// no heap: particle state is static. AIO used 81 particles (81^2 pair
// interactions per frame); cut to 45 for soft-float (the C6 has no FPU).
// BOOT cycles aquarium -> weather -> code rain -> creative -> heart ->
// lorenz -> boids -> aquarium.
#pragma once

#include <stdint.h>

class Sprite;

// One-time init: bind the shared canvas. Call once from app_main,
// after display_init().
void heartbeat_init(Sprite* canvas);
// Show/hide the heart page. Activating re-randomises the particles.
// The fish render overwrites the canvas when it is off.
void heartbeat_set_active(bool active);
bool heartbeat_is_active();
// Advance the physics if 50 ms elapsed since the last step and draw it
// into the canvas. Returns true when the canvas changed (caller then
// presents). Call from the main loop, under the LVGL lock (same rule as
// the aquarium render: the canvas is shared with the flush task).
bool heartbeat_step(uint32_t now_ms);
