#pragma once
#include "flipper_nfc_file.h"
/* Transport exchanges ISO-DEP application bytes, without PCB or CRC bytes. */
typedef bool (*flipper_type4_exchange_t)(void *context,const uint8_t *tx,size_t tx_len,
                                        uint8_t *rx,size_t capacity,size_t *rx_len);
typedef struct {
    flipper_type4_exchange_t exchange;
    void *context;
    const volatile bool *stop;
    volatile unsigned *progress;
} flipper_type4_io_t;
/* Read public DESFire applications/files or NFC Forum Type-4 NDEF. The result
 * is a native Flipper .nfc document; protected data is marked incomplete. */
#ifdef __cplusplus
extern "C" {
#endif

bool flipper_type4_read(const flipper_type4_io_t *io,const void *iso14443_4a_data,
                        board_nfc_tag_t *tag,uint8_t *document,size_t capacity,size_t *size);
bool flipper_nfc_type4_run(const volatile bool *stop,volatile unsigned *progress,
                          board_nfc_tag_t *tag,uint8_t *document,size_t capacity,size_t *size);

#ifdef __cplusplus
}
#endif
