// Christmas tree page: a shaded green tree with glossy ornaments, twinkling
// lights, a gold star and falling snow. Drawn every frame into the canvas.
#pragma once

#include <stdint.h>

class Sprite;

void christmas_init(Sprite* canvas);
void christmas_set_active(bool active);
bool christmas_is_active();
bool christmas_step(uint32_t now_ms);
