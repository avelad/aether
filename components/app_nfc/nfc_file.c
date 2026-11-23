#include "nfc_file.h"
#include "flipper_nfc_file.h"
#include "flipper_nfc_v.h"
#include "flipper_nfc_felica.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>

static bool felica_valid(const board_nfc_tag_t *t, size_t len)
{
    if (t->type != BOARD_NFC_T_UNKNOWN) {
        return false;
    }
    if (t->felica_system) {
        unsigned limit = t->felica_system == NFC_F_JAPAN_SYSTEM ? NFC_F_TRANSIT_BLOCKS : 1;
        return flipper_felica_transit_service(t->felica_system) && !flipper_felica_lite_s(t) &&
               !t->felica_key_known && t->blocks && t->blocks <= limit &&
               t->block_size == NFC_F_BLOCK_BYTES && len == t->blocks * NFC_F_BLOCK_BYTES;
    }
    if (!len) {
        return !t->felica_key_known;
    }
    return flipper_felica_lite_s(t) && len == NFC_F_DUMP_BYTES && t->blocks == NFC_F_BLOCKS &&
           t->block_size == NFC_F_BLOCK_BYTES;
}

/* Block count and size against the dump, and the Ultralight page count. */
static bool blocks_valid(const board_nfc_tag_t *t, size_t len)
{
    if (t->blocks) {
        if (!t->block_size || t->block_size > 32 || len > (size_t)t->blocks * t->block_size) {
            return false;
        }
    } else if (t->block_size) {
        return false;
    }
    if (t->type == BOARD_NFC_T_ULTRALIGHT && t->blocks) {
        nfc_t2t_geometry_t g;
        if (t->block_size != 4) {
            return false;
        }
        if (nfc_t2t_geometry(t->version, &g) && t->blocks != g.pages) {
            return false;
        }
        if (t->ultralight_identified && t->blocks != nfc_ul_pages(t->ultralight_type)) {
            return false;
        }
    }
    if (t->type == BOARD_NFC_T_ISO15693 && t->blocks > 256) {
        return false;
    }
    return true;
}

/* Key masks and valid-block bits only exist for a Classic, and only inside its sectors. */
static bool masks_valid(const board_nfc_tag_t *t, size_t len)
{
    if (t->type == BOARD_NFC_T_CLASSIC) {
        unsigned sectors = nfc_classic_sectors(t->blocks);
        if (t->blocks && (!sectors || t->block_size != 16 || len != (size_t)t->blocks * 16)) {
            return false;
        }
        uint64_t mask = sectors ? (UINT64_C(1) << sectors) - 1 : 0;
        if ((t->key_a_mask | t->key_b_mask) & ~mask) {
            return false;
        }
        for (unsigned b = t->blocks; b < 256; b++) {
            if (nfc_classic_valid(t->valid_blocks, b)) {
                return false;
            }
        }
    } else if (t->valid_blocks[0] || t->valid_blocks[1] || t->valid_blocks[2] || t->valid_blocks[3] ||
               t->key_a_mask || t->key_b_mask) {
        return false;
    }
    return true;
}

static bool tag_valid(const board_nfc_tag_t *t, size_t len)
{
    if (t->kind < BOARD_NFC_A || t->kind > BOARD_NFC_ST25TB || t->type < BOARD_NFC_T_UNKNOWN ||
        t->type > BOARD_NFC_T_TYPE4 || !t->uid_len || t->uid_len > sizeof t->uid || len > NFC_DUMP_MAX) {
        return false;
    }
    if (t->kind == BOARD_NFC_A && !nfc_a_uid_valid(t->uid_len)) {
        return false;
    }
    if ((t->kind == BOARD_NFC_B && t->uid_len != 4) || (t->kind >= BOARD_NFC_F && t->uid_len != 8)) {
        return false;
    }
    if ((t->type >= BOARD_NFC_T_ULTRALIGHT && t->type <= BOARD_NFC_T_DESFIRE) && t->kind != BOARD_NFC_A) {
        return false;
    }
    if (t->type == BOARD_NFC_T_TYPE4 && t->kind != BOARD_NFC_A && t->kind != BOARD_NFC_B) {
        return false;
    }
    if ((t->type == BOARD_NFC_T_ISO15693 && t->kind != BOARD_NFC_V) ||
        (t->type == BOARD_NFC_T_ST25TB && t->kind != BOARD_NFC_ST25TB)) {
        return false;
    }
    if (t->kind == BOARD_NFC_F) {
        return felica_valid(t, len);
    }
    if (flipper_nfc_file_structured(t)) {
        return len <= NFC_DUMP_MAX;
    }
    if (len && t->type == BOARD_NFC_T_UNKNOWN) {
        return false;
    }
    if (t->type == BOARD_NFC_T_CLASSIC && len && len != 320 && len != 1024 && len != 4096) {
        return false;
    }
    if (t->type != BOARD_NFC_T_ISO15693 && len % 4) {
        return false;
    }
    if (t->type == BOARD_NFC_T_ISO15693 && t->block_size && len % t->block_size) {
        return false;
    }
    if (t->type == BOARD_NFC_T_ISO15693 && len > 8192) {
        return false;
    }
    return blocks_valid(t, len) && masks_valid(t, len);
}
bool nfc_card_memory_emulatable(const board_nfc_tag_t *t, size_t len)
{
    uint8_t type;
    if (!tag_valid(t, len)) {
        return false;
    }
    if (t->kind == BOARD_NFC_V) {
        return flipper_nfc_v_emulatable(t, len);
    }
    if (t->type == BOARD_NFC_T_CLASSIC) {
        return t->kind == BOARD_NFC_A && (t->uid_len == 4 || t->uid_len == 7) && t->block_size == 16 &&
               len == (size_t)t->blocks * 16 &&
               nfc_classic_complete(t->valid_blocks, t->blocks, t->key_a_mask, t->key_b_mask);
    }
    return t->kind == BOARD_NFC_A && t->type == BOARD_NFC_T_ULTRALIGHT &&
           nfc_ul_model(t->ultralight_identified, t->ultralight_type, t->version, &type) &&
           t->blocks == nfc_ul_pages(type) && t->block_size == 4 && len == nfc_ul_pages(type) * 4u;
}
bool nfc_card_writable(const board_nfc_tag_t *t, size_t len)
{
    if (!tag_valid(t, len) || !len) {
        return false;
    }
    if (t->type == BOARD_NFC_T_ULTRALIGHT) {
        uint8_t type;
        return nfc_ul_model(t->ultralight_identified, t->ultralight_type, t->version, &type) &&
               t->blocks == nfc_ul_pages(type) && t->block_size == 4 && nfc_ul_user_complete(type, len);
    }
    if (t->type == BOARD_NFC_T_ISO15693) {
        return t->blocks && t->blocks <= 256 && t->block_size > 0 && t->block_size <= 32 &&
               len == (size_t)t->blocks * t->block_size;
    }
    if (t->type == BOARD_NFC_T_CLASSIC && nfc_classic_sectors(t->blocks) && t->block_size == 16) {
        for (unsigned b = 1; b < t->blocks; b++) {
            unsigned sec = nfc_classic_sector(b);
            if (b == nfc_classic_first(sec) + nfc_classic_sector_blocks(sec) - 1) {
                continue;
            }
            if (((t->key_a_mask | t->key_b_mask) & (UINT64_C(1) << sec)) &&
                nfc_classic_valid(t->valid_blocks, b)) {
                return true;
            }
        }
    }
    return flipper_nfc_st25tb_restore(t, len);
}
static bool native_path(const char *path, bool *shadow)
{
    size_t len = strlen(path);
    *shadow = len >= 4 && !strcmp(path + len - 4, ".shd");
    return len >= 4 && (*shadow || !strcmp(path + len - 4, ".nfc"));
}
bool nfc_file_load(const char *path, board_nfc_tag_t *tag, uint8_t *dump, size_t cap, size_t *len)
{
    bool shadow;
    if (!native_path(path, &shadow)) {
        return false;
    }
    FILE *f = fopen(path, "rb");
    if (!f && errno == ENOENT) {
        char backup[192];
        int n = snprintf(backup, sizeof backup, "%s.bak", path);
        if (n > 0 && (size_t)n < sizeof backup && !rename(backup, path)) {
            f = fopen(path, "rb");
        }
    }
    if (!f) {
        return false;
    }
    bool ok = !fseek(f, 0, SEEK_END);
    long size = ok ? ftell(f) : -1;
    ok = size > 0 && size <= (long)FLIPPER_NFC_FILE_MAX && !fseek(f, 0, SEEK_SET);
    uint8_t *text = ok ? malloc((size_t)size) : NULL;
    ok = text && fread(text, 1, (size_t)size, f) == (size_t)size && !ferror(f);
    if (fclose(f)) {
        ok = false;
    }
    board_nfc_tag_t t;
    size_t n = 0;
    if (ok) {
        ok = flipper_nfc_file_decode(text, (size_t)size, &t, dump, cap, &n) && tag_valid(&t, n);
    }
    free(text);
    if (!ok || (shadow && (t.type != BOARD_NFC_T_CLASSIC || !nfc_card_memory_emulatable(&t, n)))) {
        return false;
    }
    t.writable = nfc_card_writable(&t, n);
    *tag = t;
    *len = n;
    return true;
}
bool nfc_file_save(const char *path, const board_nfc_tag_t *t, const uint8_t *dump, size_t len)
{
    bool shadow;
    if (!native_path(path, &shadow) || !tag_valid(t, len) || (len && !dump) ||
        (shadow && (t->type != BOARD_NFC_T_CLASSIC || !nfc_card_memory_emulatable(t, len)))) {
        return false;
    }
    struct stat target;
    if (!stat(path, &target) && !S_ISREG(target.st_mode)) {
        return false;
    }
    uint8_t *text = NULL;
    size_t size = 0;
    if (!flipper_nfc_file_encode(t, dump, len, &text, &size)) {
        return false;
    }
    char tmp[192];
    char backup[192];
    int a = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int b = snprintf(backup, sizeof backup, "%s.bak", path);
    bool ok = a > 0 && (size_t)a < sizeof tmp && b > 0 && (size_t)b < sizeof backup;
    FILE *f = ok ? fopen(tmp, "wb") : NULL;
    ok = f && fwrite(text, 1, size, f) == size;
    free(text);
    if (f) {
        if (fflush(f) || fsync(fileno(f))) {
            ok = false;
        }
        if (fclose(f)) {
            ok = false;
        }
    }
    bool moved = false;
    if (ok && access(path, F_OK) == 0) {
        if (remove(backup) && errno != ENOENT) {
            ok = false;
        }
        if (ok) {
            moved = rename(path, backup) == 0;
            ok = moved;
        }
    }
    if (ok && rename(tmp, path)) {
        ok = false;
        if (moved) {
            rename(backup, path);
        }
    }
    if (ok && moved) {
        remove(backup);
    }
    if (!ok && a > 0 && (size_t)a < sizeof tmp) {
        remove(tmp);
    }
    return ok;
}

static const char *capture_protocol(const board_nfc_tag_t *tag)
{
    switch (tag->kind) {
    case BOARD_NFC_A:
        if (tag->type == BOARD_NFC_T_DESFIRE) {
            return "DESFIRE";
        }
        if (tag->type == BOARD_NFC_T_TYPE4) {
            return "TYPE4A";
        }
        if (tag->type == BOARD_NFC_T_CLASSIC || (tag->sak & 8)) {
            return "CLASSIC";
        }
        if (tag->type == BOARD_NFC_T_ULTRALIGHT || tag->sak == 0) {
            return "TYPE2";
        }
        return "NFCA";
    case BOARD_NFC_B:
        return tag->type == BOARD_NFC_T_TYPE4 ? "TYPE4B" : "NFCB";
    case BOARD_NFC_F:
        return "FELICA";
    case BOARD_NFC_V:
        return "NFCV";
    case BOARD_NFC_ST25TB:
        return "ST25TB";
    default:
        return NULL;
    }
}

typedef enum {
    CAPTURE_FREE,
    CAPTURE_MATCH,
    CAPTURE_OCCUPIED
} capture_slot_t;

static capture_slot_t capture_slot(
    const char *directory, const char *name, const board_nfc_tag_t *tag, const char *protocol)
{
    char path[192];
    struct stat st;
    int n = snprintf(path, sizeof path, "%s/%s", directory, name);
    if (n < 0 || (size_t)n + 4 >= sizeof path) {
        return CAPTURE_OCCUPIED;
    }
    if (stat(path, &st)) {
        if (errno != ENOENT) {
            return CAPTURE_OCCUPIED;
        }
        memcpy(path + n, ".bak", 5);
        int found = stat(path, &st);
        path[n] = 0;
        if (found) {
            return errno == ENOENT ? CAPTURE_FREE : CAPTURE_OCCUPIED;
        }
    }
    board_nfc_tag_t saved;
    size_t length;
    if (!S_ISREG(st.st_mode) || !nfc_file_load(path, &saved, NULL, NFC_DUMP_MAX, &length)) {
        return CAPTURE_OCCUPIED;
    }
    const char *saved_protocol = capture_protocol(&saved);
    return saved_protocol && !strcmp(saved_protocol, protocol) && saved.uid_len == tag->uid_len &&
                   !memcmp(saved.uid, tag->uid, tag->uid_len)
               ? CAPTURE_MATCH
               : CAPTURE_OCCUPIED;
}

bool nfc_file_capture_name(const char *directory, const board_nfc_tag_t *tag, char *name, size_t capacity)
{
    const char *protocol = tag ? capture_protocol(tag) : NULL;
    if (!directory || !protocol || !tag->uid_len || tag->uid_len > sizeof tag->uid || !name || !capacity) {
        return false;
    }
    char uid[21];
    char candidate[64];
    char available[64] = {0};
    for (unsigned i = 0; i < tag->uid_len; i++) {
        snprintf(uid + i * 2, 3, "%02X", tag->uid[i]);
    }
    for (unsigned slot = 0; slot < 64; slot++) {
        if (slot == 0) {
            snprintf(candidate, sizeof candidate, "%s.nfc", uid);
        } else if (slot == 1) {
            snprintf(candidate, sizeof candidate, "%s-%s.nfc", uid, protocol);
        } else {
            snprintf(candidate, sizeof candidate, "%s-%s-%u.nfc", uid, protocol, slot);
        }
        capture_slot_t state = capture_slot(directory, candidate, tag, protocol);
        if (state == CAPTURE_MATCH) {
            if (strlen(candidate) >= capacity) {
                return false;
            }
            strcpy(name, candidate);
            return true;
        }
        if (state == CAPTURE_FREE && !available[0]) {
            strcpy(available, candidate);
        }
        /* The canonical suffix is sufficient unless it was occupied. */
        if (slot && state == CAPTURE_FREE) {
            break;
        }
    }
    if (!available[0] || strlen(available) >= capacity) {
        return false;
    }
    strcpy(name, available);
    return true;
}
