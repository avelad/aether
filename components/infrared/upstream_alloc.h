#pragma once
#include <stddef.h>
/* Flipper's malloc returns zeroed memory. Use the existing shared allocator. */
void *flipper_core_alloc(size_t size);
