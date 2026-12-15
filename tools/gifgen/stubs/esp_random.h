// Host stub: deterministic-ish seed, mirrors esp_random()'s uint32_t result.
#pragma once
#include <stdint.h>
#include <stdlib.h>
static inline uint32_t esp_random(void) {
    return ((uint32_t)rand() << 16) ^ (uint32_t)rand();
}
