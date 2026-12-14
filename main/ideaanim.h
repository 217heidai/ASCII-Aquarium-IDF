// Creative animations page (idea_anim), ported from HoloCubic_AIO's
// idea_anim app (GPL-3.0). Four procedural animations drawn into the
// shared canvas: clock intro, starfield, molecules + bonds, 3D cube.
// Reimplemented against the project's Sprite API: GuiLite (4,422 lines)
// is not ported, and AIO's 8-bit screen buffer is not used. No network,
// no task, no heap: all state is static. The four animations auto-cycle
// every 8 s (BOOT short press cycles pages, so no gesture is left to
// switch animations by hand). BOOT cycles aquarium -> weather ->
// code rain -> creative -> heart -> lorenz -> boids -> aquarium.
#pragma once

#include <stdint.h>

class Sprite;

// One-time init: bind the shared canvas. Call once from app_main,
// after display_init().
void ideaanim_init(Sprite* canvas);
// Show/hide the creative page. Activating restarts at the clock
// animation. The fish render overwrites the canvas when it is off.
void ideaanim_set_active(bool active);
bool ideaanim_is_active();
// Advance the animation if 50 ms elapsed since the last step and draw
// it into the canvas. Returns true when the canvas changed (caller then
// presents). Call from the main loop, under the LVGL lock (same rule as
// the aquarium render: the canvas is shared with the flush task).
bool ideaanim_step(uint32_t now_ms);
