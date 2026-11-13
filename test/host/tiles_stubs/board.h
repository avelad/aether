#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
bool board_sd_mounted(void);
bool board_jpeg_decode_rgb565(const void *jpeg, size_t len, uint8_t **out, size_t *out_len,
                              uint32_t *w, uint32_t *h);
