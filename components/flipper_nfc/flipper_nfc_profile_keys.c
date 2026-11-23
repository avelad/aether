/* Public key derivation layouts from Flipper Zero's supported-card plugins. */
#include "flipper_nfc_profile_keys.h"
#include <mbedtls/sha1.h>
#include <string.h>

bool flipper_nfc_infinity_key(const uint8_t uid[7], uint8_t key[6])
{
    uint8_t seed[] = {0x0a, 0x14, 0xfd, 0x05, 0x07, 0xff, 0x4b, 0xcd, 0x02, 0x6b, 0xa8, 0x3f, 0x0a, 0x3b,
        0x89, 0xa9, 0, 0, 0, 0, 0, 0, 0, '(', 'c', ')', ' ', 'D', 'i', 's', 'n', 'e', 'y', ' ', '2', '0', '1',
        '3'};
    uint8_t hash[20];
    memcpy(seed + 16, uid, 7);
    if (mbedtls_sha1(seed, sizeof seed, hash)) {
        return false;
    }
    const uint8_t order[] = {3, 2, 1, 0, 7, 6};
    for (unsigned i = 0; i < 6; i++) {
        key[i] = hash[order[i]];
    }
    return true;
}

void flipper_nfc_microel_key(const uint8_t uid[4], bool b, uint8_t key[6])
{
    const uint8_t base[] = {0x01, 0x92, 0xa7, 0x75, 0x2b, 0xf9};
    unsigned sum = (uid[0] + uid[1] + uid[2] + uid[3]) & 255;
    if (sum & 1) {
        sum += 2;
    }
    unsigned top = ((sum ^ base[0]) >> 4) & 7;
    unsigned mask;
    if (top == 2 || top == 3) {
        mask = 0x40;
    } else if (top == 6 || top == 7) {
        mask = 0xc0;
    } else {
        mask = 0;
    }
    for (unsigned i = 0; i < 6; i++) {
        key[i] = base[i] ^ sum ^ mask ^ (b ? 255 : 0);
    }
}

static uint64_t skylanders_hash_byte(uint64_t hash, uint8_t value)
{
    hash ^= (uint64_t)value << 40;
    for (unsigned i = 0; i < 8; i++) {
        hash = (hash << 1) ^ ((hash & UINT64_C(0x800000000000)) ? UINT64_C(0x42f0e1eba9ea3693) : 0);
    }
    return hash;
}

static void skylanders_key(const uint8_t uid[4], unsigned sector, uint8_t key[6])
{
    uint64_t hash = UINT64_C(0x9ae903260cc4);
    for (unsigned i = 0; i < 4; i++) {
        hash = skylanders_hash_byte(hash, uid[i]);
    }
    hash = skylanders_hash_byte(hash, sector);
    for (unsigned i = 0; i < 6; i++) {
        key[i] = (uint8_t)(hash >> (8 * i));
    }
}

static const uint8_t hi_xor[2][4][6] = {
    {{0xB6, 0xE6, 0xAE, 0x72, 0x91, 0x0D}, {0x6D, 0x38, 0x50, 0xFB, 0x42, 0x89},
        {0x1E, 0x5F, 0xC7, 0xED, 0xAA, 0x02}, {0x7E, 0xB9, 0xCA, 0xF1, 0x9C, 0x59}},
    {{0x1F, 0xC4, 0x4D, 0x94, 0x6A, 0x31}, {0x12, 0xC1, 0x5C, 0x70, 0xDF, 0x31},
        {0x56, 0xF0, 0x13, 0x1B, 0x63, 0xF2}, {0x4E, 0xFA, 0xC2, 0xF8, 0xC9, 0xCC}},
};
static const uint8_t hi_order[2][6] = {{0, 1, 2, 3, 0, 2}, {1, 3, 3, 2, 1, 0}};

static const uint64_t hi_static[16][2] = {
    {0xa0a1a2a3a4a5, 0x30871CF60CF1},
    {0x000000000000, 0x000000000000},
    {0x000000000000, 0x000000000000},
    {0x000000000000, 0x000000000000},
    {0x000000000000, 0x000000000000},
    {0x42FFE4C76209, 0x7B30CFD04CBD},
    {0x01ED8145BDF8, 0x92257F472FCE},
    {0x7583A07D21A6, 0x51CA6EA8EE26},
    {0x1E10BF5D6A1D, 0x87B9B9BFABA6},
    {0xF9DB1B2B21BA, 0x80A781F4134C},
    {0x7F5283FACB72, 0x73250009D75A},
    {0xE48E86A03078, 0xCFFBBF08A254},
    {0x39AB26301F60, 0xC71A6E532C83},
    {0xAD656C6C639F, 0xFD9819CBD20A},
    {0xF0E15160DB3E, 0x3F622D515ADD},
    {0x03F44E033C42, 0x61E897875F46},
};

static const uint8_t mizip_xor[2][4][6] = {
    {{0x09, 0x12, 0x5A, 0x25, 0x89, 0xE5}, {0xAB, 0x75, 0xC9, 0x37, 0x92, 0x2F},
        {0xE2, 0x72, 0x41, 0xAF, 0x2C, 0x09}, {0x31, 0x7A, 0xB7, 0x2F, 0x44, 0x90}},
    {{0xF1, 0x2C, 0x84, 0x53, 0xD8, 0x21}, {0x73, 0xE7, 0x99, 0xFE, 0x32, 0x41},
        {0xAA, 0x4D, 0x13, 0x76, 0x56, 0xAE}, {0xB0, 0x13, 0x27, 0x27, 0x2D, 0xFD}},
};
static const uint8_t mizip_order[2][6] = {{0, 1, 2, 3, 0, 1}, {2, 3, 0, 1, 2, 3}};

static const uint64_t mizip_static[16][2] = {
    {0xa0a1a2a3a4a5, 0xb4c132439eef},
    {0x000000000000, 0x000000000000},
    {0x000000000000, 0x000000000000},
    {0x000000000000, 0x000000000000},
    {0x000000000000, 0x000000000000},
    {0x0222179AB995, 0x13321774F9B5},
    {0xB25CBD76A7B4, 0x7571359B4274},
    {0xDA857B4907CC, 0xD26B856175F7},
    {0x16D85830C443, 0x8F790871A21E},
    {0x88BD5098FC82, 0xFCD0D77745E4},
    {0x983349449D78, 0xEA2631FBDEDD},
    {0xC599F962F3D9, 0x949B70C14845},
    {0x72E668846BE8, 0x45490B5AD707},
    {0xBCA105E5685E, 0x248DAF9D674D},
    {0x4F6FE072D1FD, 0x4250A05575FA},
    {0x56438ABE8152, 0x59A45912B311},
};

static void put_be(uint64_t value, uint8_t key[6])
{
    for (unsigned i = 0; i < 6; i++) {
        key[i] = (uint8_t)(value >> (8 * (5 - i)));
    }
}

static void vending_key(const uint8_t uid[4], bool hi, unsigned sector, unsigned index, uint8_t key[6])
{
    if (sector >= 1 && sector <= 4) {
        const uint8_t *mask = hi ? hi_xor[index][sector - 1] : mizip_xor[index][sector - 1];
        const uint8_t *order = hi ? hi_order[index] : mizip_order[index];
        for (unsigned i = 0; i < 6; i++) {
            key[i] = uid[order[i]] ^ mask[i];
        }
    } else {
        put_be(hi ? hi_static[sector][index] : mizip_static[sector][index], key);
    }
}

bool flipper_nfc_profile_candidate(
    const uint8_t *uid, unsigned uid_size, unsigned blocks, unsigned sector, unsigned index, uint8_t key[6])
{
    if (uid_size == 7) {
        if (!index) {
            return flipper_nfc_infinity_key(uid, key);
        }
        index--;
        if (blocks == 64 && sector < 16 && index < 2) {
            vending_key(uid, true, sector, index, key);
            return true;
        }
        return false;
    }
    if (uid_size != 4 || (blocks != 20 && blocks != 64) || sector >= blocks / 4) {
        return false;
    }
    if (index < 2) {
        vending_key(uid, false, sector, index, key);
        return true;
    }
    index -= 2;
    if (blocks == 64 && sector <= 1) {
        if (index < 2) {
            flipper_nfc_microel_key(uid, index != 0, key);
            return true;
        }
        index -= 2;
    }
    if (blocks == 64 && sector) {
        if (!index) {
            skylanders_key(uid, sector, key);
            return true;
        }
        index--;
    }
    if (blocks != 64 || index) {
        return false;
    }
    uint64_t wash;
    if (sector == 1) {
        wash = UINT64_C(0xc78a3d0e1bcd);
    } else if (sector >= 2 && sector <= 8) {
        wash = UINT64_C(0xc78a3d0e0000);
    } else {
        wash = UINT64_C(0x010155010100);
    }
    put_be(wash, key);
    return true;
}
