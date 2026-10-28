/*
 * fw_release — see fw_release.h.
 */
#include "fw_release.h"

#include <string.h>

#include "fw_image.h"

const char *fw_release_board_key(int board)
{
    switch (board) {
    case FW_BOARD_V1:  return "v1";
    case FW_BOARD_V2:  return "v2";
    case FW_BOARD_AIR: return "air";
    default:           return NULL;
    }
}

static bool copy(char *dst, size_t cap, const char *v, size_t n)
{
    if (n == 0 || n >= cap) return false;
    memcpy(dst, v, n);
    dst[n] = '\0';
    return true;
}

static bool number(const char *v, size_t n, uint32_t *out)
{
    if (n == 0 || n > 9) return false;
    uint32_t x = 0;
    for (size_t i = 0; i < n; i++) {
        if (v[i] < '0' || v[i] > '9') return false;
        x = x * 10 + (uint32_t)(v[i] - '0');
    }
    *out = x;
    return true;
}

static int nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool hex32(const char *v, size_t n, uint8_t out[32])
{
    if (n != 64) return false;
    for (size_t i = 0; i < 32; i++) {
        const int hi = nibble(v[2 * i]), lo = nibble(v[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)(hi << 4 | lo);
    }
    return true;
}

static bool is(const char *k, size_t kn, const char *want)
{
    return strlen(want) == kn && memcmp(k, want, kn) == 0;
}

fw_release_err_t fw_release_parse(const char *text, size_t len, const char *key,
                                  fw_release_t *out)
{
    if (!text || !key || !out) return FW_RELEASE_E_FORMAT;
    memset(out, 0, sizeof *out);
    const size_t key_n = strlen(key);
    uint32_t format = 0;
    enum { FILE_ = 1, VERSION = 2, SIZE = 4, SHA = 8 };
    unsigned have = 0;

    size_t i = 0;
    while (i < len) {
        size_t end = i;
        while (end < len && text[end] != '\n') end++;
        const char *line = text + i;
        size_t n = end - i;
        i = end + 1;
        if (n && line[n - 1] == '\r') n--;
        if (n == 0 || line[0] == '#') continue;

        const char *eq = memchr(line, '=', n);
        if (!eq || eq == line) return FW_RELEASE_E_FORMAT;
        const char *k = line;
        const size_t kn = (size_t)(eq - line);
        const char *v = eq + 1;
        const size_t vn = n - kn - 1;

        if (is(k, kn, "format")) {
            if (!number(v, vn, &format)) return FW_RELEASE_E_FORMAT;
        } else if (is(k, kn, "tag")) {
            if (!copy(out->tag, sizeof out->tag, v, vn)) return FW_RELEASE_E_FORMAT;
        } else if (kn > key_n + 1 && memcmp(k, key, key_n) == 0 && k[key_n] == '.') {
            const char *f = k + key_n + 1;
            const size_t fn = kn - key_n - 1;
            bool ok = true;
            if (is(f, fn, "file"))         { ok = copy(out->file, sizeof out->file, v, vn); have |= FILE_; }
            else if (is(f, fn, "version")) { ok = copy(out->version, sizeof out->version, v, vn); have |= VERSION; }
            else if (is(f, fn, "size"))    { ok = number(v, vn, &out->size); have |= SIZE; }
            else if (is(f, fn, "sha256"))  { ok = hex32(v, vn, out->sha256); have |= SHA; }
            else if (is(f, fn, "coproc"))  { ok = copy(out->coproc, sizeof out->coproc, v, vn); }
            if (!ok) return FW_RELEASE_E_FORMAT;
        }
        /* Any other key is somebody else's line, or a newer one. */
    }

    if (format == 0) return FW_RELEASE_E_FORMAT;
    if (format > FW_RELEASE_FORMAT) return FW_RELEASE_E_NEWER;
    if (have == 0) return FW_RELEASE_E_MISSING;
    if (have != (FILE_ | VERSION | SIZE | SHA)) return FW_RELEASE_E_FORMAT;
    /* The file name becomes part of a URL and of a path on the card. */
    for (const char *c = out->file; *c; c++)
        if (*c == '/' || *c == '\\' || *c == '?' || *c == '#' || *c == '%' || *c == ' ' || *c == ':')
            return FW_RELEASE_E_FORMAT;
    return FW_RELEASE_OK;
}
