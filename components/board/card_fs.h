/*
 * card_fs — recognises an exFAT card, which FatFs is built without and
 * reports like a card with nothing on it. Pure C, tested on the host.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CARD_FS_SECTOR 512

/* Reads one 512-byte sector. False when the card did not give it. */
typedef bool (*card_fs_read_t)(void *arg, uint32_t sector, uint8_t *out);

/* Whether the card holds an exFAT volume: on the whole card, or in one of the
 * first four partitions of its MBR or GPT. `buf` is CARD_FS_SECTOR bytes of
 * scratch. Reads seven sectors at most. */
bool card_fs_is_exfat(card_fs_read_t read, void *arg, uint8_t *buf);

/* A first sector that card_fs_is_exfat() takes for exFAT, with nothing else in
 * it. Written before formatting, whose last step replaces it, so a format cut
 * half way leaves a card that can still be told and formatted again. */
void card_fs_exfat_mark(uint8_t *sector);

#ifdef __cplusplus
}
#endif
