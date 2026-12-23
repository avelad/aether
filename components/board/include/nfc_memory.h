/* Pure NFC geometry checks shared by the reader, listener and file loader. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    uint16_t pages, user_end;
} nfc_t2t_geometry_t;
/* NXP NTAG213/215/216 data sheet: GET_VERSION and memory organization tables.
 * https://www.nxp.com/docs/en/data-sheet/NTAG213_215_216.pdf
 * user_end is exclusive; lock/config/password pages must never be restored. */
static inline bool nfc_t2t_geometry(const uint8_t version[8], nfc_t2t_geometry_t *out)
{
    static const uint8_t prefix[6] = {0, 4, 4, 2, 1, 0};
    if (memcmp(version, prefix, sizeof prefix) != 0 || version[7] != 3) {
        return false;
    }
    switch (version[6]) {
    case 0x0f:
        *out = (nfc_t2t_geometry_t){45, 40};
        return true;
    case 0x11:
        *out = (nfc_t2t_geometry_t){135, 130};
        return true;
    case 0x13:
        *out = (nfc_t2t_geometry_t){231, 226};
        return true;
    default:
        return false;
    }
}
/* Native Flipper model order. Counts include configuration and session pages;
 * only nfc_ul_user_page() is a restore destination. See the NXP memory-map
 * references in test/host/fixtures/nfc-ultralight-vectors.md. */
static inline unsigned nfc_ul_pages(unsigned type)
{
    static const uint16_t pages[] = {16, 42, 48, 20, 41, 45, 135, 231, 231, 485, 236, 492};
    return type < 12 ? pages[type] : 0;
}
static inline bool nfc_ul_user_page(unsigned type, unsigned page)
{
    static const uint16_t end[] = {16, 40, 40, 16, 36, 40, 130, 226, 226, 480, 226, 226};
    return type < 12 && ((page >= 4 && page < end[type]) || (type == 11 && page >= 236 && page < 492));
}
static inline bool nfc_ul_user_complete(unsigned type, size_t size)
{
    unsigned pages = nfc_ul_pages(type);
    if (!pages || size % 4 || size > pages * 4u) {
        return false;
    }
    for (unsigned page = 4; page < pages; page++) {
        if (nfc_ul_user_page(type, page) && size < (page + 1) * 4u) {
            return false;
        }
    }
    return true;
}
static inline bool nfc_ul_version_type(const uint8_t v[8], uint8_t *type)
{
    if (v[0] || v[1] != 4 || v[7] != 3) {
        return false;
    }
    if (v[2] == 3 && (v[3] == 1 || v[3] == 2) && v[4] == 1 && !v[5]) {
        if (v[6] == 0x0b) {
            *type = 3;
            return true;
        }
        if (v[6] == 0x0e) {
            *type = 4;
            return true;
        }
    }
    nfc_t2t_geometry_t g;
    if (nfc_t2t_geometry(v, &g)) {
        switch (g.pages) {
        case 45:
            *type = 5;
            break;
        case 135:
            *type = 6;
            break;
        default:
            *type = 7;
            break;
        }
        return true;
    }
    if (v[2] == 4 && v[3] == 5 && v[4] == 2 && (v[5] == 1 || v[5] == 2) && (v[6] == 0x13 || v[6] == 0x15)) {
        *type = (v[5] == 1 ? 8 : 10) + (v[6] == 0x15);
        return true;
    }
    return false;
}
static inline bool nfc_ul_model(bool identified, uint8_t model, const uint8_t v[8], uint8_t *type)
{
    if (identified && model < 12) {
        *type = model;
        return true;
    }
    return nfc_ul_version_type(v, type);
}
static inline const char *nfc_ul_name(unsigned type)
{
    static const char *const names[] = {"MIFARE Ultralight", "NTAG203", "MIFARE Ultralight C",
        "Ultralight EV1 48", "Ultralight EV1 128", "NTAG213", "NTAG215", "NTAG216", "NTAG I2C 1K",
        "NTAG I2C 2K", "NTAG I2C Plus 1K", "NTAG I2C Plus 2K"};
    return type < 12 ? names[type] : "Ultralight / NTAG";
}
/* ISO15693 Get System Information: response flags, info flags, UID, optional
 * DSFID/AFI, then memory size (block count minus one, block size minus one). */
static inline bool nfc_v_geometry(const uint8_t *rx, size_t len, uint16_t *blocks, uint8_t *block_size)
{
    if (len < 10 || (rx[0] & 1) || !(rx[1] & 4) || (rx[1] & 0xf0)) {
        return false;
    }
    size_t pos = 10 + ((rx[1] & 1) ? 1 : 0) + ((rx[1] & 2) ? 1 : 0);
    if (len < pos + 2 + ((rx[1] & 8) ? 1u : 0u)) {
        return false;
    }
    if (rx[pos + 1] & 0xe0) {
        return false;
    }
    *blocks = (uint16_t)rx[pos] + 1;
    *block_size = (rx[pos + 1] & 31) + 1;
    return true;
}
static inline bool nfc_a_uid_valid(uint8_t len)
{
    return len == 4 || len == 7 || len == 10;
}
/* NXP Classic sector trailers store C1/C2/C3 and their complements. */
static inline bool nfc_classic_acl_valid(const uint8_t block[16])
{
    return (((block[6] >> 4) ^ (block[8] & 15)) == 15) && (((block[6] & 15) ^ (block[7] >> 4)) == 15) &&
           (((block[7] & 15) ^ (block[8] >> 4)) == 15);
}

/* NXP Classic memory maps: Mini=5x4 blocks, 1K=16x4, 4K=32x4+8x16. */
#define NFC_CLASSIC_MAX_BLOCKS  256
#define NFC_CLASSIC_MAX_SECTORS 40
#define NFC_CLASSIC_MAP_WORDS   4
static inline unsigned nfc_classic_sectors(unsigned blocks)
{
    switch (blocks) {
    case 20:
        return 5;
    case 64:
        return 16;
    case 256:
        return 40;
    default:
        return 0;
    }
}
static inline unsigned nfc_classic_blocks(unsigned sectors)
{
    switch (sectors) {
    case 5:
        return 20;
    case 16:
        return 64;
    case 40:
        return 256;
    default:
        return 0;
    }
}
static inline unsigned nfc_classic_first(unsigned sector)
{
    return sector < 32 ? sector * 4 : 128 + (sector - 32) * 16;
}
static inline unsigned nfc_classic_sector(unsigned block)
{
    return block < 128 ? block / 4 : 32 + (block - 128) / 16;
}
static inline unsigned nfc_classic_sector_blocks(unsigned sector)
{
    return sector < 32 ? 4 : 16;
}
static inline bool nfc_classic_data_block(unsigned block)
{
    unsigned sector = nfc_classic_sector(block);
    return block && block < 256 && block != nfc_classic_first(sector) + nfc_classic_sector_blocks(sector) - 1;
}
static inline bool nfc_classic_valid(const uint64_t map[4], unsigned block)
{
    return block < 256 && (map[block / 64] & (UINT64_C(1) << (block % 64)));
}
static inline void nfc_classic_mark(uint64_t map[4], unsigned block)
{
    if (block < 256) {
        map[block / 64] |= UINT64_C(1) << (block % 64);
    }
}
static inline bool nfc_classic_complete(
    const uint64_t map[4], unsigned blocks, uint64_t key_a, uint64_t key_b)
{
    unsigned sectors = nfc_classic_sectors(blocks);
    if (!sectors) {
        return false;
    }
    uint64_t keys = (UINT64_C(1) << sectors) - 1;
    if ((key_a & keys) != keys || (key_b & keys) != keys) {
        return false;
    }
    for (unsigned b = 0; b < blocks; b++) {
        if (!nfc_classic_valid(map, b)) {
            return false;
        }
    }
    return true;
}
