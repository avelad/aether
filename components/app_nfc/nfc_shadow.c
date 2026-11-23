#include "nfc_shadow.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static bool shadow_path(const char *original, char path[144])
{
    size_t len = strlen(original);
    if (len < 4 || len >= 144 || strcmp(original + len - 4, ".nfc") != 0) {
        return false;
    }
    memcpy(path, original, len - 4);
    memcpy(path + len - 4, ".shd", 5);
    return true;
}

static bool present(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 || errno != ENOENT;
}

bool nfc_shadow_exists(const char *original)
{
    char path[144];
    char backup[148];
    if (!shadow_path(original, path)) {
        return false;
    }
    snprintf(backup, sizeof backup, "%s.bak", path);
    return present(path) || present(backup);
}

static bool remove_if_present(const char *path)
{
    return !remove(path) || errno == ENOENT;
}

bool nfc_shadow_discard(const char *original)
{
    char path[144];
    char backup[148];
    if (!shadow_path(original, path)) {
        return false;
    }
    snprintf(backup, sizeof backup, "%s.bak", path);
    return remove_if_present(backup) && remove_if_present(path);
}

static bool matching(const board_nfc_tag_t *tag, const board_nfc_tag_t *other, const uint8_t *base,
    const uint8_t *data, size_t len)
{
    if (tag->type != BOARD_NFC_T_CLASSIC || other->type != tag->type || other->blocks != tag->blocks ||
        tag->uid_len > sizeof tag->uid || other->uid_len != tag->uid_len ||
        memcmp(other->uid, tag->uid, tag->uid_len) != 0 || other->sak != tag->sak ||
        other->atqa != tag->atqa || !nfc_card_memory_emulatable(tag, len) ||
        !nfc_card_memory_emulatable(other, len)) {
        return false;
    }
    for (unsigned i = 0; i < tag->blocks; i++) {
        if (!nfc_classic_data_block(i) && memcmp(base + i * 16u, data + i * 16u, 16) != 0) {
            return false;
        }
    }
    return true;
}

bool nfc_shadow_load(
    const char *original, const board_nfc_tag_t *tag, const uint8_t *baseline, size_t length, uint8_t *output)
{
    char path[144];
    size_t size;
    board_nfc_tag_t copy;
    return shadow_path(original, path) && nfc_file_load(path, &copy, output, NFC_CLASSIC_IMAGE_MAX, &size) &&
           size == length && matching(tag, &copy, baseline, output, length);
}

bool nfc_shadow_save(const char *original, const board_nfc_tag_t *tag, const uint8_t *dump, size_t length)
{
    char path[144];
    if (!shadow_path(original, path)) {
        return false;
    }
    uint8_t *base = malloc(NFC_CLASSIC_IMAGE_MAX);
    if (!base) {
        return false;
    }
    size_t size;
    board_nfc_tag_t current;
    bool ok = nfc_file_load(original, &current, base, NFC_CLASSIC_IMAGE_MAX, &size) && size == length &&
              matching(&current, tag, base, dump, length);
    if (ok) {
        ok = memcmp(base, dump, length) ? nfc_file_save(path, tag, dump, length)
                                        : nfc_shadow_discard(original);
    }
    free(base);
    return ok;
}
