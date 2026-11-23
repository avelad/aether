/* Content operation credentials and explicit file selection. Secrets are operation-local. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef enum {
    NFC_DESFIRE_DES,
    NFC_DESFIRE_2K3DES,
    NFC_DESFIRE_3K3DES,
    NFC_DESFIRE_AES,
    NFC_DESFIRE_AES_EV2
} nfc_desfire_cipher_t;
typedef struct {
    uint8_t application[3], number;
    nfc_desfire_cipher_t cipher;
    uint8_t bytes[24];
} nfc_desfire_key_t;
#define NFC_DESFIRE_KEYS_MAX  16u
#define NFC_DESFIRE_WRITE_MAX 128u
#define NFC_ISO_PIN_MAX       32u
#define NFC_ISO_DIRECTORY_FID 0x2f00u
#define NFC_ISO_BAC_MRZ_SIZE  24u
typedef struct {
    uint8_t key_count;
    nfc_desfire_key_t keys[NFC_DESFIRE_KEYS_MAX];
    uint8_t iso_aid[16], iso_aid_length;
    uint16_t iso_file;
    bool iso_directory, iso_pace;
    uint8_t iso_pace_can[6];
    uint8_t iso_bac_mrz[NFC_ISO_BAC_MRZ_SIZE];
    uint8_t iso_pin_ref, iso_pin_length, iso_pin[NFC_ISO_PIN_MAX];
    uint8_t write_file, write_length;
    uint32_t write_offset;
    uint8_t write_data[NFC_DESFIRE_WRITE_MAX];
} nfc_content_request_t;

/* Live passport result. The caller owns the RGB565 buffer after taking it. */
#define NFC_PASSPORT_PHOTO_WIDTH  128u
#define NFC_PASSPORT_PHOTO_HEIGHT 160u
typedef struct {
    char given[40], surname[40], nationality[4], number[10], birth[9], expiry[9];
    uint8_t *pixels;
    size_t bytes;
    uint32_t width, height;
} nfc_passport_t;
