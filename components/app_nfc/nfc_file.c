#include "nfc_file.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>

/* Version 1: 26-byte header. Version 2: 54-byte header, little endian.
 * 26..33 GET_VERSION, 34..35 blocks, 36 block size, 37 reserved,
 * 38..45 valid Classic blocks, 46..47 key A mask, 48..49 key B mask,
 * 50..53 CRC32 of bytes 0..49 followed by the payload. */
static uint64_t get_le(const uint8_t *p, size_t n)
{
    uint64_t v = 0;
    for (size_t i = 0; i < n; i++) v |= (uint64_t)p[i] << (i * 8);
    return v;
}
static void put_le(uint8_t *p, uint64_t v, size_t n)
{
    for (size_t i = 0; i < n; i++) p[i] = (uint8_t)(v >> (i * 8));
}
static uint32_t crc_bytes(uint32_t crc, const uint8_t *p, size_t n)
{
    while (n--) {
        crc ^= *p++;
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return crc;
}
static bool tag_valid(const board_nfc_tag_t *t, size_t len)
{
    if (t->kind < BOARD_NFC_A || t->kind > BOARD_NFC_ST25TB ||
        t->type < BOARD_NFC_T_UNKNOWN || t->type > BOARD_NFC_T_ST25TB ||
        !t->uid_len || t->uid_len > sizeof t->uid || len > NFC_DUMP_MAX) return false;
    if (t->kind == BOARD_NFC_A && !nfc_a_uid_valid(t->uid_len)) return false;
    if ((t->kind == BOARD_NFC_B && t->uid_len != 4) ||
        (t->kind >= BOARD_NFC_F && t->uid_len != 8)) return false;
    if (t->type >= BOARD_NFC_T_ULTRALIGHT && t->type <= BOARD_NFC_T_DESFIRE &&
        t->kind != BOARD_NFC_A) return false;
    if ((t->type == BOARD_NFC_T_ISO15693 && t->kind != BOARD_NFC_V) ||
        (t->type == BOARD_NFC_T_ST25TB && t->kind != BOARD_NFC_ST25TB)) return false;
    if (len && (t->type == BOARD_NFC_T_UNKNOWN || t->type == BOARD_NFC_T_DESFIRE)) return false;
    if (t->type == BOARD_NFC_T_CLASSIC && len && len != 1024) return false;
    if (t->type != BOARD_NFC_T_ISO15693 && len % 4) return false;
    if (t->type == BOARD_NFC_T_ISO15693 && t->block_size && len % t->block_size) return false;
    if (t->blocks) {
        if (!t->block_size || t->block_size > 32 ||
            len > (size_t)t->blocks * t->block_size) return false;
    } else if (t->block_size) return false;
    if (t->type == BOARD_NFC_T_ULTRALIGHT && t->blocks) {
        nfc_t2t_geometry_t g;
        if (!nfc_t2t_geometry(t->version, &g) || t->blocks != g.pages || t->block_size != 4) return false;
    }
    if (t->type == BOARD_NFC_T_ISO15693 && t->blocks > 256) return false;
    if (t->type == BOARD_NFC_T_CLASSIC) {
        if ((t->blocks && t->blocks != 64) || (t->block_size && t->block_size != 16)) return false;
    } else if (t->valid_blocks || t->key_a_mask || t->key_b_mask) return false;
    return true;
}
bool nfc_card_memory_emulatable(const board_nfc_tag_t *t, size_t len)
{
    nfc_t2t_geometry_t g;
    return t->kind == BOARD_NFC_A && t->type == BOARD_NFC_T_ULTRALIGHT &&
        nfc_t2t_geometry(t->version, &g) && t->blocks == g.pages &&
        t->block_size == 4 && len == (size_t)g.pages * 4;
}
bool nfc_card_writable(const board_nfc_tag_t *t, size_t len)
{
    if (!tag_valid(t, len) || !len) return false;
    if (t->type == BOARD_NFC_T_ULTRALIGHT) return nfc_card_memory_emulatable(t, len);
    if (t->type == BOARD_NFC_T_ISO15693)
        return t->blocks && t->blocks <= 256 && t->block_size == 4 &&
            len == (size_t)t->blocks * 4;
    if (t->type == BOARD_NFC_T_CLASSIC && t->blocks == 64 && t->block_size == 16) {
        for (unsigned sector = 0; sector < 16; sector++) {
            uint64_t data = (UINT64_C(7) << (sector * 4)) & ~UINT64_C(1);
            if (((t->key_a_mask | t->key_b_mask) & (1u << sector)) &&
                (t->valid_blocks & data)) return true;
        }
    }
    /* ST25TB restore needs a verified chip-specific memory map. */
    return false;
}
bool nfc_file_load(const char *path, board_nfc_tag_t *tag, uint8_t *dump,
                   size_t cap, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f && errno == ENOENT) {
        char backup[192];
        int size = snprintf(backup, sizeof backup, "%s.bak", path);
        if (size > 0 && (size_t)size < sizeof backup && !rename(backup, path))
            f = fopen(path, "rb");
    }
    if (!f) return false;
    uint8_t h[54] = {0};
    bool ok = fread(h, 1, 26, f) == 26 && !memcmp(h, "ANFC", 4) &&
        (h[4] == 1 || h[4] == 2);
    if (ok && h[4] == 2) ok = fread(h + 26, 1, 28, f) == 28 && h[37] == 0;
    board_nfc_tag_t t = {0};
    t.kind = (board_nfc_kind_t)h[5]; t.type = (board_nfc_type_t)h[6]; t.uid_len = h[7];
    memcpy(t.uid, h + 8, 10); t.atqa = (uint16_t)get_le(h + 18, 2); t.sak = h[20];
    size_t n = (size_t)get_le(h + 22, 4);
    if (h[4] == 2) {
        memcpy(t.version, h + 26, 8); t.blocks = (uint16_t)get_le(h + 34, 2);
        t.block_size = h[36]; t.valid_blocks = get_le(h + 38, 8);
        t.key_a_mask = (uint16_t)get_le(h + 46, 2); t.key_b_mask = (uint16_t)get_le(h + 48, 2);
    }
    ok = ok && n <= cap && tag_valid(&t, n);
    uint32_t crc = crc_bytes(UINT32_MAX, h, 50);
    for (size_t i = 0; ok && i < n; i++) {
        int c = fgetc(f);
        if (c == EOF) { ok = false; break; }
        uint8_t byte = (uint8_t)c;
        crc = crc_bytes(crc, &byte, 1);
        if (dump) dump[i] = byte;
    }
    if (ok && h[4] == 2) ok = (crc ^ UINT32_MAX) == (uint32_t)get_le(h + 50, 4);
    if (ok) ok = fgetc(f) == EOF && !ferror(f);
    if (fclose(f)) ok = false;
    if (!ok) return false;
    t.writable = nfc_card_writable(&t, n);
    *tag = t; *len = n;
    return true;
}
bool nfc_file_save(const char *path, const board_nfc_tag_t *t,
                   const uint8_t *dump, size_t len)
{
    if (!tag_valid(t, len) || (len && !dump)) return false;
    struct stat target;
    if (!stat(path, &target) && !S_ISREG(target.st_mode)) return false;
    uint8_t h[54] = {'A','N','F','C',2};
    h[5] = (uint8_t)t->kind; h[6] = (uint8_t)t->type; h[7] = t->uid_len;
    memcpy(h + 8, t->uid, 10); put_le(h + 18, t->atqa, 2); h[20] = t->sak;
    put_le(h + 22, len, 4); memcpy(h + 26, t->version, 8);
    put_le(h + 34, t->blocks, 2); h[36] = t->block_size;
    put_le(h + 38, t->valid_blocks, 8); put_le(h + 46, t->key_a_mask, 2);
    put_le(h + 48, t->key_b_mask, 2);
    uint32_t crc = crc_bytes(UINT32_MAX, h, 50);
    put_le(h + 50, crc_bytes(crc, dump, len) ^ UINT32_MAX, 4);
    char tmp[192];
    int size = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (size < 0 || (size_t)size >= sizeof tmp) return false;
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(h, 1, sizeof h, f) == sizeof h &&
        (!len || fwrite(dump, 1, len, f) == len);
    if (fflush(f)) ok = false;
    if (fsync(fileno(f))) ok = false;
    if (fclose(f)) ok = false;
    /* FatFs cannot rename over an existing file. Keep a recoverable backup
     * across the two renames; load restores it if publication is interrupted. */
    char backup[192];
    size = snprintf(backup, sizeof backup, "%s.bak", path);
    bool moved = false;
    if (size < 0 || (size_t)size >= sizeof backup) ok = false;
    if (ok && access(path, F_OK) == 0) {
        if (remove(backup) && errno != ENOENT) ok = false;
        if (ok) { moved = rename(path, backup) == 0; ok = moved; }
    }
    if (ok && rename(tmp, path)) {
        ok = false;
        if (moved) rename(backup, path);
    }
    if (ok && moved) remove(backup);
    if (!ok) remove(tmp);
    return ok;
}
