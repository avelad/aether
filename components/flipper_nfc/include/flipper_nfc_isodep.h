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
    uint8_t sequence;
} flipper_isodep_t;
/* Chained PCD/PICC I-blocks, WTX and bounded retransmission. PCD fragments use
 * the minimum FSC=16, so they fit every compliant card without guessing ATS.
 * The reader advertises FSD=256, no CID/NAD. CRC is handled by frame(). */
#ifdef __cplusplus
extern "C" {
#endif

bool flipper_isodep_exchange(void *context,const uint8_t *tx,size_t size,
                             uint8_t *rx,size_t capacity,size_t *got);

#ifdef __cplusplus
}
#endif

/* ISO-DEP NFC-A target, shared by the DESFire and Type 4 NDEF applications. */
typedef struct {
    uint8_t command[64], reply[258], last[64];
    size_t command_size, reply_size, reply_at, last_size, frame_limit;
    uint8_t sequence;
} flipper_isodep_target_t;
typedef size_t (*flipper_isodep_command_t)(void *context,const uint8_t *cmd,size_t length,
                                           uint8_t *reply);
size_t flipper_isodep_target_frame(flipper_isodep_target_t *target,const uint8_t *rx,size_t length,
    uint8_t response[64],flipper_isodep_command_t command,void (*reset)(void *),void *context);
