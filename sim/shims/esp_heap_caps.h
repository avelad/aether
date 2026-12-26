#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
/* The host has gigabytes and never fails these, which is exactly why the
 * simulator cannot tell us anything about memory pressure. */
#define MALLOC_CAP_DEFAULT  0
#define MALLOC_CAP_SPIRAM   0
#define MALLOC_CAP_INTERNAL 0
#define MALLOC_CAP_DMA      0
#define MALLOC_CAP_8BIT     0
#define MALLOC_CAP_SIMD     0
static inline void *heap_caps_malloc(size_t sz, uint32_t caps)
{
    (void)caps;
    return malloc(sz);
}
static inline void *heap_caps_realloc(void *p, size_t sz, uint32_t caps)
{
    (void)caps;
    return realloc(p, sz);
}
/* The host has no such distinction; anything non-zero keeps callers honest. */
static inline size_t heap_caps_get_free_size(uint32_t caps)
{
    (void)caps;
    return (size_t)1 << 20;
}
static inline void *heap_caps_aligned_calloc(size_t align, size_t n, size_t sz, uint32_t caps)
{
    (void)caps;
    void *p = NULL;
    const size_t total = n * sz;
    if (posix_memalign(&p, align < sizeof(void *) ? sizeof(void *) : align, total) != 0) {
        return NULL;
    }
    memset(p, 0, total);
    return p;
}
static inline void *heap_caps_calloc(size_t n, size_t sz, uint32_t caps)
{
    (void)caps;
    return calloc(n, sz);
}
static inline void heap_caps_free(void *p)
{
    free(p);
}
