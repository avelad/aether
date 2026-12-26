/* The status bar's list of radios in use: nothing here looks at it. */
#pragma once
#include <stdbool.h>
#define OS_CHIP_LORA 0
static inline void os_chip_claim(int chip, const char *owner, bool background)
{
    (void)chip, (void)owner, (void)background;
}
static inline void os_chip_release(int chip, const char *owner)
{
    (void)chip, (void)owner;
}
