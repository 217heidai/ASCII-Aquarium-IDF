// Host stub: RTCRAM-preferring allocations fall back to plain malloc.
#pragma once
#include <stdlib.h>
#define MALLOC_CAP_RTCRAM (1u << 0)
#define MALLOC_CAP_8BIT   (1u << 1)
#define MALLOC_CAP_DMA    (1u << 2)
#define MALLOC_CAP_DEFAULT (1u << 3)
static inline void* heap_caps_malloc_prefer(size_t size, size_t n, ...) {
    (void)n;
    return malloc(size);
}
static inline void* heap_caps_malloc(size_t size, size_t caps) {
    (void)caps;
    return malloc(size);
}
static inline void heap_caps_free(void* p) { free(p); }
static inline uint32_t heap_caps_get_free_size(size_t caps) { (void)caps; return 0; }
static inline uint32_t heap_caps_get_largest_free_block(size_t caps) {
    (void)caps; return 0;
}
