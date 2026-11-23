/*
 * fw_release — see fw_release.h.
 */
#include "fw_release.h"

#include <string.h>

#include "fw_image.h"

const char *fw_release_board_key(int board)
{
    switch (board) {
    case FW_BOARD_V1:
        return "v1";
    case FW_BOARD_V2:
        return "v2";
    case FW_BOARD_AIR:
        return "air";
    default:
        return NULL;
    }
}

static bool copy(char *dst, size_t cap, const char *v, size_t n)
{
    if (n == 0 || n >= cap) {
        return false;
    }
    memcpy(dst, v, n);
    dst[n] = '\0';
    return true;
}

static bool number(const char *v, size_t n, uint32_t *out)
{
    if (n == 0 || n > 9) {
        return false;
    }
    uint32_t x = 0;
    for (size_t i = 0; i < n; i++) {
        if (v[i] < '0' || v[i] > '9') {
            return false;
        }
        x = x * 10 + (uint32_t)(v[i] - '0');
    }
    *out = x;
    return true;
}

static int nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static bool hex32(const char *v, size_t n, uint8_t out[32])
{
    if (n != 64) {
        return false;
    }
    for (size_t i = 0; i < 32; i++) {
        const int hi = nibble(v[2 * i]);
        const int lo = nibble(v[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = (uint8_t)(hi << 4 | lo);
    }
    return true;
}

static bool is(const char *k, size_t kn, const char *want)
{
    return strlen(want) == kn && memcmp(k, want, kn) == 0;
}

enum {
    HAVE_FILE = 1,
    HAVE_VERSION = 2,
    HAVE_SIZE = 4,
    HAVE_SHA = 8
};
/* One "<key>.<field>=value" line of the asset this board wants. */
static bool asset_field(const char *f, size_t fn, const char *v, size_t vn, fw_release_t *out, unsigned *have)
{
    if (is(f, fn, "file")) {
        *have |= HAVE_FILE;
        return copy(out->file, sizeof out->file, v, vn);
    }
    if (is(f, fn, "version")) {
        *have |= HAVE_VERSION;
        return copy(out->version, sizeof out->version, v, vn);
    }
    if (is(f, fn, "size")) {
        *have |= HAVE_SIZE;
        return number(v, vn, &out->size);
    }
    if (is(f, fn, "sha256")) {
        *have |= HAVE_SHA;
        return hex32(v, vn, out->sha256);
    }
    if (is(f, fn, "coproc")) {
        return copy(out->coproc, sizeof out->coproc, v, vn);
    }
    return true;
}
/* One non-comment line. Any other key is somebody else's line, or a newer one. */
static bool manifest_line(
    const char *line, size_t n, const char *key, fw_release_t *out, uint32_t *format, unsigned *have)
{
    const size_t key_n = strlen(key);
    const char *eq = memchr(line, '=', n);
    if (!eq || eq == line) {
        return false;
    }
    const char *k = line;
    const size_t kn = (size_t)(eq - line);
    const char *v = eq + 1;
    const size_t vn = n - kn - 1;
    if (is(k, kn, "format")) {
        return number(v, vn, format);
    }
    if (is(k, kn, "tag")) {
        return copy(out->tag, sizeof out->tag, v, vn);
    }
    if (kn > key_n + 1 && memcmp(k, key, key_n) == 0 && k[key_n] == '.') {
        return asset_field(k + key_n + 1, kn - key_n - 1, v, vn, out, have);
    }
    return true;
}
/* The file name becomes part of a URL and of a path on the card. */
static bool file_name_safe(const char *name)
{
    return !strpbrk(name, "/\\?#% :");
}
fw_release_err_t fw_release_parse(const char *text, size_t len, const char *key, fw_release_t *out)
{
    if (!text || !key || !out) {
        return FW_RELEASE_E_FORMAT;
    }
    memset(out, 0, sizeof *out);
    uint32_t format = 0;
    unsigned have = 0;

    size_t i = 0;
    while (i < len) {
        size_t end = i;
        while (end < len && text[end] != '\n') {
            end++;
        }
        const char *line = text + i;
        size_t n = end - i;
        i = end + 1;
        if (n && line[n - 1] == '\r') {
            n--;
        }
        if (n && line[0] != '#' && !manifest_line(line, n, key, out, &format, &have)) {
            return FW_RELEASE_E_FORMAT;
        }
    }

    if (format == 0) {
        return FW_RELEASE_E_FORMAT;
    }
    if (format > FW_RELEASE_FORMAT) {
        return FW_RELEASE_E_NEWER;
    }
    if (have == 0) {
        return FW_RELEASE_E_MISSING;
    }
    if (have != (HAVE_FILE | HAVE_VERSION | HAVE_SIZE | HAVE_SHA) || !file_name_safe(out->file)) {
        return FW_RELEASE_E_FORMAT;
    }
    return FW_RELEASE_OK;
}
