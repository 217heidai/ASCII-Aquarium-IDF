// Shared pacing for the animation pages.
//
// The main loop targets a 30 ms frame, and each page calls page_step_gate()
// to get the elapsed time since its last drawn frame. The old per-page
// kStepMs = 50 was wider than the loop tick, so most pages only stepped every
// other frame (~16 fps) even though the panel could do ~33 fps. kPageStepMs is
// below the loop's 30 ms target pacing so every frame steps, and
// page_dt_scale() converts dt into the 50 ms "design tick" used by the
// offline GIF renderer: per-frame constants scaled by it keep the same speed
// on the board and in docs/animations/*.gif.
#pragma once
#include <stdint.h>

static const uint32_t kPageStepMs = 25;        // <= 30 ms loop pacing
static const uint32_t kPageDesignTickMs = 50;  // render.cpp's tick
// Same ceiling as the main loop's float dt clamp, so aquarium and the gated
// pages advance by the same amount after a stall. With dt <= 50 ms the scale
// factor k is at most 1: explicit integrators never take a step larger than
// the original per-frame constants.
static const uint32_t kPageMaxDtMs = 50;

// Returns true when the page should draw this frame; dt_ms is the (clamped)
// time since the last drawn frame. lastMs == 0 means "just reset".
static inline bool page_step_gate(uint32_t& lastMs, uint32_t now_ms,
                                  uint32_t minMs, uint32_t& dt_ms) {
    uint32_t dt = (lastMs != 0) ? (uint32_t)(now_ms - lastMs) : kPageDesignTickMs;
    if (lastMs != 0 && dt < minMs) return false;
    lastMs = now_ms;
    if (dt > kPageMaxDtMs) dt = kPageMaxDtMs;  // don't teleport after a stall
    dt_ms = dt;
    return true;
}

// Gate-only overload for pages with a fixed cadence that do not use dt
// (code rain's deliberate 10 fps).
static inline bool page_step_gate(uint32_t& lastMs, uint32_t now_ms, uint32_t minMs) {
    uint32_t dt;
    return page_step_gate(lastMs, now_ms, minMs, dt);
}

// Scale factor for one frame's worth of per-tick constants.
static inline float page_dt_scale(uint32_t dt_ms) {
    return (float)dt_ms / (float)kPageDesignTickMs;
}
