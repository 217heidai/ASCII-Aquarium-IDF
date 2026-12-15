// Host stub: the renderer supplies a virtual microsecond clock.
#pragma once
#include <stdint.h>
int64_t esp_timer_get_time(void);
