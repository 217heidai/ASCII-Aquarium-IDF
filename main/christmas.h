// Christmas tree page: a shaded, snow-frosted tree with glossy ornaments,
// glowing warm lamps, a gold star, a shallow snow drift, a short exposed
// trunk and falling snow. The
// beam-splitter glass is hardware, so no frame is drawn; the scene fills the
// canvas. Redrawn every frame.
#pragma once

#include <stdint.h>

class Sprite;

void christmas_init(Sprite* canvas);
void christmas_set_active(bool active);
bool christmas_is_active();
bool christmas_step(uint32_t now_ms);
