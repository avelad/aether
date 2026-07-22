#pragma once
#include <stdlib.h>
/* The host has gigabytes and never fails these, which is exactly why the
 * simulator cannot tell us anything about memory pressure. */
#define MALLOC_CAP_DEFAULT 0
#define MALLOC_CAP_SPIRAM  0
#define MALLOC_CAP_INTERNAL 0
#define MALLOC_CAP_DMA     0
#define MALLOC_CAP_8BIT    0
static inline void *heap_caps_malloc(size_t sz, uint32_t caps) { (void)caps; return malloc(sz); }
static inline void *heap_caps_calloc(size_t n, size_t sz, uint32_t caps) { (void)caps; return calloc(n, sz); }
static inline void heap_caps_free(void *p) { free(p); }
