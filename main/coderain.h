// Code rain page (Matrix digital rain), ported from HoloCubic_AIO's
// codeRain app. The animation algorithm follows Eric Nam's
// DigitalRainAnimation (public domain); the AIO wrapper itself is
// GPL-3.0, so this is a fresh implementation against the project's
// Sprite API, not a copy of AIO's code. No network, no task, no heap:
// 20 falling columns drawn into the shared canvas, stepped every 100 ms.
// BOOT cycles aquarium -> weather -> code rain -> aquarium.
#pragma once

#include <stdint.h>

class Sprite;

// One-time init: bind the shared canvas. Call once from app_main,
// after display_init().
void coderain_init(Sprite* canvas);
// Show/hide the rain page. Activating marks the rain for reset (black
// screen + fresh random columns) on the next step. The fish render
// overwrites the canvas when the rain is turned off, and the weather
// page covers it when active.
void coderain_set_active(bool active);
bool coderain_is_active();
// Advance the rain if 100 ms elapsed since the last step and draw it
// into the canvas. Returns true when the canvas changed (caller then
// presents). Call from the main loop, under the LVGL lock (same rule
// as the aquarium render: the canvas is shared with the flush task).
bool coderain_step(uint32_t now_ms);
