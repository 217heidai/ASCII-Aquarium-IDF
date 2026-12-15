// Clock-face animation page, split from ideaanim.cpp (AIO idea_anim anim 0).
// A decorative dial: the enter animation scales the face 120 -> 100 px and
// grows the hands 0 -> full length over 32 frames, then the face is static.
#pragma once

#include <stdint.h>

class Sprite;

void clock_init(Sprite* canvas);
void clock_set_active(bool active);
bool clock_is_active();
bool clock_step(uint32_t now_ms);
