#pragma once
#include "flipper_nfc_type4.h"

typedef struct {
    uint8_t enc[16], mac[16], ssc[16];
    bool aes;
} PassportSession;

bool flipper_passport_apdu(const flipper_type4_io_t *io, const uint8_t *tx, size_t tx_size, uint8_t *rx,
    size_t capacity, size_t *size);
bool flipper_passport_aes(
    const uint8_t key[16], bool encrypt, uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t size);
bool flipper_passport_cmac(const uint8_t key[16], const uint8_t *data, size_t size, uint8_t mac[8]);
/* Largest command data flipper_passport_secure() wraps. */
#define FLIPPER_PASSPORT_SECURE_MAX 96u
bool flipper_passport_secure(const flipper_type4_io_t *io, PassportSession *session, const uint8_t header[4],
    const uint8_t *data, size_t data_size, bool le_present, uint8_t le, uint8_t *out, uint8_t length);
bool flipper_pace_authenticate(const flipper_type4_io_t *io, PassportSession *session);
bool flipper_passport_read_binary(
    const flipper_type4_io_t *io, PassportSession *session, uint16_t offset, uint8_t *out, uint8_t length);
bool flipper_passport_dg1(const uint8_t *data, size_t size, nfc_passport_t *fields);
bool flipper_passport_dg2(const uint8_t *data, size_t size, const uint8_t **jpeg, size_t *length);
