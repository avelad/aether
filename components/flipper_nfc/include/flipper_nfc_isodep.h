#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef bool (*flipper_isodep_frame_t)(void *context,const uint8_t *tx,size_t size,
    uint8_t *rx,size_t capacity,size_t *got,uint32_t wait_fc);
typedef struct {
    flipper_isodep_frame_t frame;
    void *context;
    const volatile bool *stop;
    uint32_t fwt_fc;
    uint8_t tx_sequence,rx_sequence;
} flipper_isodep_t;
/* One short PCD I-block; chained PICC I-blocks, WTX and bounded retransmission.
 * The reader advertises FSD=256, no CID/NAD. CRC is handled by frame(). */
#ifdef __cplusplus
extern "C" {
#endif

bool flipper_isodep_exchange(void *context,const uint8_t *tx,size_t size,
                             uint8_t *rx,size_t capacity,size_t *got);

#ifdef __cplusplus
}
#endif
