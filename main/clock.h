// Clock-face animation page, split from ideaanim.cpp (AIO idea_anim anim 0).
// The 32-frame enter animation scales the face 120 -> 100 px, grows the
// hands 0 -> full length and rotates them into the live clock position;
// afterwards the dial stays fixed and the hands follow the shared clock
// state (hour / minute / second).
#pragma once

#include <stdint.h>

class Sprite;

void clock_init(Sprite* canvas);
void clock_set_active(bool active);
bool clock_is_active();
bool clock_step(uint32_t now_ms);
