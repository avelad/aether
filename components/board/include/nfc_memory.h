/* Pure NFC geometry checks shared by the reader, listener and file loader. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct { uint16_t pages, user_end; } nfc_t2t_geometry_t;
/* NXP NTAG213/215/216 data sheet: GET_VERSION and memory organization tables.
 * https://www.nxp.com/docs/en/data-sheet/NTAG213_215_216.pdf
 * user_end is exclusive; lock/config/password pages must never be restored. */
static inline bool nfc_t2t_geometry(const uint8_t version[8], nfc_t2t_geometry_t *out)
{
    static const uint8_t prefix[6] = {0, 4, 4, 2, 1, 0};
    if (memcmp(version, prefix, sizeof prefix) || version[7] != 3) return false;
    switch (version[6]) {
    case 0x0f: *out = (nfc_t2t_geometry_t){45, 40}; return true;
    case 0x11: *out = (nfc_t2t_geometry_t){135, 130}; return true;
    case 0x13: *out = (nfc_t2t_geometry_t){231, 226}; return true;
    default: return false;
    }
}
/* ISO15693 Get System Information: response flags, info flags, UID, optional
 * DSFID/AFI, then memory size (block count minus one, block size minus one). */
static inline bool nfc_v_geometry(const uint8_t *rx, size_t len,
                                  uint16_t *blocks, uint8_t *block_size)
{
    if (len < 10 || (rx[0] & 1) || !(rx[1] & 4) || (rx[1] & 0xf0)) return false;
    size_t pos = 10 + ((rx[1] & 1) ? 1 : 0) + ((rx[1] & 2) ? 1 : 0);
    if (len < pos + 2 + ((rx[1] & 8) ? 1u : 0u)) return false;
    if (rx[pos + 1] & 0xe0) return false;
    *blocks = (uint16_t)rx[pos] + 1;
    *block_size = (rx[pos + 1] & 31) + 1;
    return true;
}
static inline bool nfc_a_uid_valid(uint8_t len) { return len == 4 || len == 7 || len == 10; }

/* NXP Classic memory maps: Mini=5x4 blocks, 1K=16x4, 4K=32x4+8x16. */
#define NFC_CLASSIC_MAX_BLOCKS 256
#define NFC_CLASSIC_MAX_SECTORS 40
#define NFC_CLASSIC_MAP_WORDS 4
static inline unsigned nfc_classic_sectors(unsigned blocks)
{ return blocks == 20 ? 5 : blocks == 64 ? 16 : blocks == 256 ? 40 : 0; }
static inline unsigned nfc_classic_blocks(unsigned sectors)
{ return sectors == 5 ? 20 : sectors == 16 ? 64 : sectors == 40 ? 256 : 0; }
static inline unsigned nfc_classic_first(unsigned sector)
{ return sector < 32 ? sector * 4 : 128 + (sector - 32) * 16; }
static inline unsigned nfc_classic_sector(unsigned block)
{ return block < 128 ? block / 4 : 32 + (block - 128) / 16; }
static inline unsigned nfc_classic_sector_blocks(unsigned sector)
{ return sector < 32 ? 4 : 16; }
static inline bool nfc_classic_valid(const uint64_t map[4], unsigned block)
{ return block < 256 && (map[block / 64] & (UINT64_C(1) << (block % 64))); }
static inline void nfc_classic_mark(uint64_t map[4], unsigned block)
{ if (block < 256) map[block / 64] |= UINT64_C(1) << (block % 64); }
static inline bool nfc_classic_complete(const uint64_t map[4], unsigned blocks,
                                        uint64_t key_a, uint64_t key_b)
{
    unsigned sectors = nfc_classic_sectors(blocks);
    if (!sectors) return false;
    uint64_t keys = (UINT64_C(1) << sectors) - 1;
    if ((key_a & keys) != keys || (key_b & keys) != keys) return false;
    for (unsigned b = 0; b < blocks; b++) if (!nfc_classic_valid(map, b)) return false;
    return true;
}
