/*
 * DroneID's channel code: LTE's turbo code with one block size, its rate
 * matching, a fixed scrambling sequence and a CRC24A. Soft bits are positive
 * for 0. Static buffers: one task.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define DR_SOFT  7200 /* soft bits of a frame */
#define DR_BLOCK 173  /* bytes under the CRC24A */

typedef enum {
    DR_CODE_BAD,   /* the CRC never passed */
    DR_CODE_ZEROS, /* the frame of an all-zero block, which any CRC passes */
    DR_CODE_OK,
} dr_code_t;

dr_code_t dr_decode(const float soft[DR_SOFT], uint8_t block[DR_BLOCK]);

uint16_t dr_crc16(const uint8_t *p, int n);
