/* Native Flipper NFC format, version 4. No hardware or LVGL dependency. */
#pragma once
#include "board.h"
#define FLIPPER_NFC_FILE_MAX (128u * 1024u)
#define FLIPPER_NFC_PAYLOAD_MAX (64u * 1024u)
#ifdef __cplusplus
extern "C" {
#endif

bool flipper_nfc_file_decode(const uint8_t *text, size_t size, board_nfc_tag_t *tag,
                             uint8_t *data, size_t capacity, size_t *length);
bool flipper_nfc_file_encode(const board_nfc_tag_t *tag, const uint8_t *data,
                             size_t length, uint8_t **text, size_t *size);
/* A native DESFire/Type-4 document stays structured in the payload. */
bool flipper_nfc_file_structured(const board_nfc_tag_t *tag);
/* Public T-mobilitat serial in the ISO14443-4A historical bytes, or zero. */
uint32_t flipper_nfc_tmobilitat_serial(const uint8_t *history,size_t size);
bool flipper_nfc_tmoney_ats(const uint8_t *history,size_t size);
bool flipper_nfc_file_tmoney_balance(const uint8_t *text,size_t size,uint32_t *balance);
/* Visit the AIDs and optional display labels captured from ISO 7816 EF.DIR. */
typedef void (*flipper_nfc_iso_app_cb)(const uint8_t *aid,size_t aid_size,
                                      const uint8_t *label,size_t label_size,void *context);
bool flipper_nfc_file_iso_directory(const uint8_t *text,size_t size,
                                   flipper_nfc_iso_app_cb callback,void *context);
typedef struct {
    char lds[5], unicode[7];
    uint16_t data_groups;
} flipper_nfc_lds_t;
bool flipper_nfc_file_lds(const uint8_t *text,size_t size,flipper_nfc_lds_t *info);
bool flipper_nfc_file_has_application(const uint8_t *text,size_t size,const uint8_t aid[3]);
/* Returns an owned copy of a native Type-4 NDEF payload. */
uint8_t *flipper_nfc_file_ndef(const uint8_t *text,size_t size,size_t *length);
typedef struct {
    bool ndef,readable,iso7816,standard,backup;
    uint8_t iso_aid[16],iso_aid_length;
    uint8_t application[3];
    uint16_t file;
    uint8_t record; /* ISO record number, or zero for byte-addressed content. */
    uint32_t declared,captured,offset;
    uint8_t data[64];
    size_t length;
} flipper_nfc_content_t;
bool flipper_nfc_file_content(const uint8_t *text,size_t size,unsigned page,
                              flipper_nfc_content_t *content,unsigned *pages);
/* Visit all 64-byte content parts after one native parse. The callback may
 * return false to stop, for example when its bounded cache cannot grow. */
typedef bool (*flipper_nfc_content_cb)(const flipper_nfc_content_t *content,void *context);
bool flipper_nfc_file_content_each(const uint8_t *text,size_t size,
                                  flipper_nfc_content_cb callback,void *context);
bool flipper_nfc_st25tb_info(const uint8_t uid[8],uint8_t *type,uint16_t *blocks);

/* Restore only the normal EEPROM range, beginning at block 7. */
bool flipper_nfc_st25tb_restore(const board_nfc_tag_t *tag,size_t length);
bool flipper_nfc_st25tb_unlocked(uint8_t type,unsigned block,const uint8_t otp[4]);

#ifdef __cplusplus
}
#endif
