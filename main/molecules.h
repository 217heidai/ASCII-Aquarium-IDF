// Molecules animation page, split from ideaanim.cpp (AIO idea_anim anim 2):
// 10 bouncing dots, lines link pairs closer than 80 px.
#pragma once

#include <stdint.h>

class Sprite;

void molecules_init(Sprite* canvas);
void molecules_set_active(bool active);
bool molecules_is_active();
bool molecules_step(uint32_t now_ms);
