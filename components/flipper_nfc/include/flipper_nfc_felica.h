/* FeliCa Lite-S memory and bounded NFC-F exchanges, independent of the RF driver. */
#pragma once
#include "board.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NFC_F_BLOCKS 28u
#define NFC_F_BLOCK_BYTES 16u
#define NFC_F_RECORD_BYTES 18u
#define NFC_F_DUMP_BYTES (NFC_F_BLOCKS * NFC_F_RECORD_BYTES)
#define NFC_F_KEY_SLOT 22u
#define NFC_F_TRANSIT_BLOCKS 20u
#define NFC_F_JAPAN_SYSTEM 0x0003u
#define NFC_F_OCTOPUS_SYSTEM 0x8008u

bool flipper_felica_lite_s(const board_nfc_tag_t *tag);
uint8_t flipper_felica_address(unsigned slot);
bool flipper_felica_block_read(const uint8_t *dump, unsigned slot);
unsigned flipper_felica_count(const uint8_t *dump);
bool flipper_felica_emulatable(const board_nfc_tag_t *tag, const uint8_t *dump, size_t length);

typedef bool (*flipper_felica_exchange_t)(void *context, const uint8_t *tx, size_t tx_length,
                                          uint8_t *rx, size_t capacity, size_t *rx_length);
uint16_t flipper_felica_transit_service(uint16_t system);
size_t flipper_felica_transit_capture(board_nfc_tag_t *tag,uint8_t *dump,size_t capacity,
    flipper_felica_exchange_t exchange,void *context,const volatile bool *stop);
/* Frames include the NFC-F length byte and exclude CRC. Optional credentials
 * are an exact card key and a fresh, random 16-byte challenge. */
bool flipper_felica_capture(board_nfc_tag_t *tag, uint8_t dump[NFC_F_DUMP_BYTES],
                            const uint8_t *key, const uint8_t *challenge,
                            flipper_felica_exchange_t exchange, void *context,
                            const volatile bool *stop, volatile unsigned *progress);

typedef struct {
    const board_nfc_tag_t *tag;
    uint8_t memory[NFC_F_DUMP_BYTES];
    uint8_t challenge[16], session_key[16];
    bool challenge_set, authenticated;
} flipper_felica_card_t;
void flipper_felica_reset_session(flipper_felica_card_t *card);
/* Returns the reply length, or zero for a malformed/unaddressed command.
 * Only virtual memory and authentication state can be modified. */
size_t flipper_felica_respond(flipper_felica_card_t *card, const uint8_t *frame,
                              size_t length, uint8_t *reply, size_t capacity);
#ifdef __cplusplus
}
#endif
