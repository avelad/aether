/* Furi random, shimmed to ESP-IDF's hardware RNG. */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void furi_hal_random_fill_buf(uint8_t* buf, uint32_t len);
uint32_t furi_hal_random_get(void);

#ifdef __cplusplus
}
#endif
