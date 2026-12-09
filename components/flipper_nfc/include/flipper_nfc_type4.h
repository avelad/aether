#pragma once
#include "flipper_nfc_file.h"
/* Transport exchanges ISO-DEP application bytes, without PCB or CRC bytes. */
typedef bool (*flipper_type4_exchange_t)(
    void *context, const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t capacity, size_t *rx_len);
/* The holder's fields and checks, and the DG2 portrait as stored on the
 * chip (JPEG or JPEG 2000), malloc'd for the caller to decode and free. */
typedef struct {
    nfc_passport_t fields;
    uint8_t *image;
    size_t image_size;
} flipper_passport_capture_t;
typedef struct {
    flipper_type4_exchange_t exchange;
    void *context;
    const volatile bool *stop;
    volatile unsigned *progress;
    const nfc_content_request_t *request;
    void (*random)(void *context, uint8_t *bytes, size_t size);
    void *random_context;
    flipper_passport_capture_t *passport;
} flipper_type4_io_t;
/* Read DESFire applications/files, NFC Forum Type-4A/B NDEF or an explicitly
 * selected ISO file. Provided credentials authenticate DESFire read sessions;
 * unread content is marked incomplete in the native Flipper document. */
#ifdef __cplusplus
extern "C" {
#endif

bool flipper_passport_mrz_check(const uint8_t *part, size_t count, bool digits);
bool flipper_type4_is_desfire(const flipper_type4_io_t *io);
bool flipper_type4_write_desfire(const flipper_type4_io_t *io);
bool flipper_type4_read(const flipper_type4_io_t *io, const void *iso14443_4a_data, board_nfc_tag_t *tag,
    uint8_t *document, size_t capacity, size_t *size);
bool flipper_type4_read_b(const flipper_type4_io_t *io, const board_nfc_tag_t *identity, board_nfc_tag_t *tag,
    uint8_t *document, size_t capacity, size_t *size);
bool flipper_nfc_type4_run(const volatile bool *stop, volatile unsigned *progress, board_nfc_tag_t *tag,
    uint8_t *document, size_t capacity, size_t *size);
bool flipper_nfc_content_run(const board_nfc_tag_t *expected, const nfc_content_request_t *request,
    const volatile bool *stop, volatile unsigned *progress, board_nfc_tag_t *tag, uint8_t *document,
    size_t capacity, size_t *size, flipper_passport_capture_t *passport);

#ifdef __cplusplus
}
#endif
