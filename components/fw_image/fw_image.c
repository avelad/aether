#include "fw_image.h"

#include <string.h>

#define ESP_IMAGE_MAGIC 0xE9
#define APP_DESC_MAGIC  0xABCD5432u

/* The fixed shapes this reads. Everything is little-endian on both sides of
 * the link, and reading byte by byte means the answer never depends on the
 * host's alignment or packing rules. */
static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}
static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* A fixed-width, maybe-unterminated field into a terminated one. */
static void field(char *dst, size_t cap, const uint8_t *src, size_t width)
{
    size_t n = 0;
    while (n < width && n + 1 < cap && src[n] != '\0') {
        n++;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

bool fw_image_parse(const uint8_t *head, size_t len, fw_info_t *out)
{
    if (head == NULL || out == NULL) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (len < FW_IMAGE_DESC_OFFSET + 256) {
        return false;
    }
    if (head[0] != ESP_IMAGE_MAGIC) {
        return false;
    }

    const uint8_t *d = head + FW_IMAGE_DESC_OFFSET;
    if (le32(d) != APP_DESC_MAGIC) {
        return false;
    }

    out->chip = le16(head + 12);
    out->min_rev = le16(head + 15);
    out->max_rev = le16(head + 17);
    out->hash_appended = head[23] == 1;

    field(out->version, sizeof out->version, d + 16, 32);
    field(out->project, sizeof out->project, d + 48, 32);
    field(out->time, sizeof out->time, d + 80, 16);
    field(out->date, sizeof out->date, d + 96, 16);
    memcpy(out->elf_sha, d + 144, 32);

    switch (out->chip) {
    case FW_CHIP_ESP32P4:
        out->kind = FW_KIND_SYSTEM;
        break;
    case FW_CHIP_ESP32C6:
    case FW_CHIP_ESP32C5:
        out->kind = FW_KIND_COPROC;
        break;
    default:
        out->kind = FW_KIND_OTHER;
        break;
    }

    if (len >= (size_t)FW_IMAGE_HEAD_BYTES) {
        const uint8_t *a = head + FW_IMAGE_OURS_OFFSET;
        if (le32(a) == AETHER_FW_DESC_MAGIC) {
            aether_fw_desc_t *o = &out->desc;
            o->magic = AETHER_FW_DESC_MAGIC;
            o->format = le16(a + 4);
            o->board = a[6];
            o->coproc_chip = le16(a + 8);
            memcpy(o->coproc_version, a + 12, sizeof o->coproc_version);
            o->coproc_version[sizeof o->coproc_version - 1] = '\0';
            memcpy(o->coproc_elf_sha, a + 44, sizeof o->coproc_elf_sha);
            o->coproc_size = le32(a + 76);
            /* A newer layout keeps the old fields where they are, so a format
             * above ours is still readable; format 0 is not a descriptor. */
            out->has_desc = o->format >= 1;
        }
    }
    return true;
}

bool fw_image_compatible(const fw_info_t *info, const fw_host_t *host)
{
    if (info == NULL || host == NULL) {
        return false;
    }
    /* Without the appended hash there is no way to tell a whole file from a
     * truncated one before writing it, and every build we make carries one. */
    if (!info->hash_appended) {
        return false;
    }

    switch (info->kind) {
    case FW_KIND_SYSTEM:
        /* Ours, for this board, and for this silicon. The revision check is
         * the one the bootloader would otherwise make AFTER the write -- by
         * refusing to boot it -- and the rollback would hide why. */
        if (strcmp(info->project, "aether") != 0) {
            return false;
        }
        if (!info->has_desc || info->desc.board != host->board) {
            return false;
        }
        if (host->chip_rev >= 0) {
            if (host->chip_rev < info->min_rev) {
                return false;
            }
            /* 0 and 0xFFFF both mean "no upper bound" in the image header. */
            if (info->max_rev != 0 && info->max_rev != 0xFFFF && host->chip_rev > info->max_rev) {
                return false;
            }
        }
        return true;
    case FW_KIND_COPROC:
        if (strcmp(info->project, "aether_coproc") != 0) {
            return false;
        }
        return info->chip == host->coproc_chip;
    default:
        return false;
    }
}

int64_t fw_image_build_stamp(const char *date, const char *time)
{
    static const char kMon[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    if (date == NULL || time == NULL || strlen(date) < 11 || strlen(time) < 8) {
        return 0;
    }

    int mon = 0;
    for (int i = 0; i < 12; i++) {
        if (memcmp(date, kMon + 3 * i, 3) == 0) {
            mon = i + 1;
            break;
        }
    }
    if (mon == 0) {
        return 0;
    }

    /* __DATE__ pads a one-digit day with a space: "Sep  1 2026". */
    const char d0 = date[4] == ' ' ? '0' : date[4];
    if (d0 < '0' || d0 > '3' || date[5] < '0' || date[5] > '9') {
        return 0;
    }
    const int day = (d0 - '0') * 10 + (date[5] - '0');

    int year = 0;
    for (int i = 7; i < 11; i++) {
        if (date[i] < '0' || date[i] > '9') {
            return 0;
        }
        year = year * 10 + (date[i] - '0');
    }

    int hms[3];
    for (int k = 0; k < 3; k++) {
        const char *p = time + 3 * k;
        if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9') {
            return 0;
        }
        if (k < 2 && p[2] != ':') {
            return 0;
        }
        hms[k] = (p[0] - '0') * 10 + (p[1] - '0');
    }
    return ((((int64_t)year * 100 + mon) * 100 + day) * 100 + hms[0]) * 10000 + hms[1] * 100LL + hms[2];
}

size_t fw_image_hashed_len(const fw_info_t *info, size_t file_size)
{
    if (info == NULL || !info->hash_appended) {
        return 0;
    }
    /* The smallest image that can carry a hash: the header, one segment header,
     * the app descriptor, the checksum padding and the hash itself. */
    if (file_size < (size_t)FW_IMAGE_DESC_OFFSET + 256 + 16 + 32) {
        return 0;
    }
    /* The loader pads the checksum to 16 bytes before the hash, so a whole
     * image is always a multiple of 16. Anything else was cut short. */
    if (file_size % 16 != 0) {
        return 0;
    }
    return file_size - 32;
}

const char *fw_board_name(uint8_t board)
{
    switch (board) {
    case FW_BOARD_V1:
        return "V1";
    case FW_BOARD_V2:
        return "V2";
    case FW_BOARD_AIR:
        return "AIR";
    default:
        return NULL;
    }
}

bool fw_semver_parse(const char *s, fw_semver_t *out)
{
    if (s == NULL) {
        return false;
    }
    uint32_t f[3];
    for (int k = 0; k < 3; k++) {
        if (*s < '0' || *s > '9') {
            return false;
        }
        uint64_t v = 0;
        int digits = 0;
        while (*s >= '0' && *s <= '9') {
            v = v * 10 + (uint64_t)(*s++ - '0');
            if (++digits > 9) {
                return false;
            }
        }
        f[k] = (uint32_t)v;
        if (k < 2 && *s++ != '.') {
            return false;
        }
    }
    if (*s != '\0' && *s != '@') {
        return false;
    }
    if (out) {
        out->major = f[0];
        out->minor = f[1];
        out->patch = f[2];
    }
    return true;
}

int fw_semver_cmp(const fw_semver_t *a, const fw_semver_t *b)
{
    if (a->major != b->major) {
        return a->major < b->major ? -1 : 1;
    }
    if (a->minor != b->minor) {
        return a->minor < b->minor ? -1 : 1;
    }
    if (a->patch != b->patch) {
        return a->patch < b->patch ? -1 : 1;
    }
    return 0;
}
