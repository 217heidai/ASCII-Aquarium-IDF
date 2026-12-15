// Fireworks (cyber) page: rockets rise from the bottom, burst into neon
// particles that fall under gravity and fade. Particle algorithm after
// Adafruit Industries' fireworks demo (Limor Fried/Ladyada, MIT license).
#pragma once

#include <stdint.h>

class Sprite;

void fireworks_init(Sprite* canvas);
void fireworks_set_active(bool active);
bool fireworks_is_active();
bool fireworks_step(uint32_t now_ms);
