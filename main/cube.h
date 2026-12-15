// 3D cube animation page, split from ideaanim.cpp (AIO idea_anim anim 3):
// 8 vertices rotated by X/Y/Z and projected orthographically.
#pragma once

#include <stdint.h>

class Sprite;

void cube_init(Sprite* canvas);
void cube_set_active(bool active);
bool cube_is_active();
bool cube_step(uint32_t now_ms);
