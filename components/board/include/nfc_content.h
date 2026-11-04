/* Read credentials and explicit ISO 7816 selection. Secrets are operation-local. */
#pragma once
#include <stdint.h>
#include <stddef.h>
typedef enum {NFC_DESFIRE_DES,NFC_DESFIRE_2K3DES,NFC_DESFIRE_3K3DES,NFC_DESFIRE_AES} nfc_desfire_cipher_t;
typedef struct {
    uint8_t application[3],number;
    nfc_desfire_cipher_t cipher;
    uint8_t bytes[24];
} nfc_desfire_key_t;
#define NFC_DESFIRE_KEYS_MAX 16u
typedef struct {
    uint8_t key_count;
    nfc_desfire_key_t keys[NFC_DESFIRE_KEYS_MAX];
    uint8_t iso_aid[16],iso_aid_length;
    uint16_t iso_file;
} nfc_content_request_t;
