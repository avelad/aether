/* A clock for the Cell Scanner's tests. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
static inline bool os_time_is_set(void)
{
    return true;
}
static inline int64_t os_time_now(void)
{
    return 1800000000;
}
