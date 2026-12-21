/*
 * Wireless M-Bus (EN 13757-4) frames from the bytes a packet receiver took
 * after the 0x543D sync word, for the radios without a wM-Bus modem (the
 * SX1262 and the CC1101). Pure C, host-tested (test/host/test_os_rf.c).
 *
 * After the sync, a C1 frame starts 0x54 0xCD (format A) or 0x54 0x3D
 * (format B) and then its bytes as they are; a T1 frame is 3-of-6 coded from
 * the first bit, high nibble first. 0x54 0xCD and 0x54 0x3D are not 3-of-6,
 * so one receiver at 100 kbps takes both modes. Layouts and the CRC are
 * rtl-wmbus's (t1_c1_packet_decoder.h, mode_t_util.h).
 *
 * The result is what the LR2021's modem hands over: the frame from its C
 * field, without L and the CRCs, and a bit per block whose CRC failed.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t mode;     /* OS_RF_WMBUS_T1 or OS_RF_WMBUS_C1 */
    uint8_t format_b; /* C1 frame format B */
    uint16_t len;     /* bytes written to out: L for format A */
    /* Bit n: block n's CRC failed, or the packet ended before it (its bytes
     * are then 0). Format A: block 0 is L..type, then 16 bytes a block.
     * Format B: block 0 is the first 126 bytes with L, block 1 the rest. */
    uint32_t crc_bad;
} os_rf_wmbus_frame_t;

/* CRC-16/EN-13757: polynomial 0x3D65, initial 0, inverted, MSB first. */
uint16_t os_rf_wmbus_crc(const uint8_t *data, size_t n);

/* Decodes the n bytes that followed the sync word. accept: a bit (1 << mode)
 * per os_rf_wmbus_mode_t to take. False when it is neither mode, its L is
 * impossible, or block 0's CRC fails: a 16-bit sync word starts packets on
 * noise several times a second, and those end here. */
bool os_rf_wmbus_decode(const uint8_t *raw, size_t n, uint32_t accept, uint8_t *out, size_t cap,
    os_rf_wmbus_frame_t *f);

#ifdef __cplusplus
}
#endif
