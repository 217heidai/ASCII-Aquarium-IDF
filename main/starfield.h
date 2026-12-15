// Starfield animation page, split from ideaanim.cpp (AIO idea_anim anim 1):
// 100 stars fly out from the centre, growing as they approach the edges.
#pragma once

#include <stdint.h>

class Sprite;

void starfield_init(Sprite* canvas);
void starfield_set_active(bool active);
bool starfield_is_active();
bool starfield_step(uint32_t now_ms);
