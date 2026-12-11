#include "filesvc_proto.h"

#include <string.h>

uint32_t filesvc_crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    return ~c;
}

size_t filesvc_cobs_encode(const uint8_t *in, size_t n, uint8_t *out)
{
    size_t code_at = 0;
    size_t o = 1;
    uint8_t code = 1;
    for (size_t i = 0; i < n; i++) {
        if (in[i] == 0) {
            out[code_at] = code;
            code_at = o++;
            code = 1;
            continue;
        }
        out[o++] = in[i];
        if (++code == 0xFF) {
            out[code_at] = code;
            code = 1;
            if (i + 1 == n) {
                return o; /* a full block ends the input: no empty block after it */
            }
            code_at = o++;
        }
    }
    out[code_at] = code;
    return o;
}

int filesvc_cobs_decode(const uint8_t *in, size_t n, uint8_t *out, size_t cap)
{
    size_t o = 0;
    size_t i = 0;
    while (i < n) {
        const uint8_t code = in[i++];
        if (code == 0) {
            return -1;
        }
        for (uint8_t k = 1; k < code; k++) {
            if (i >= n || in[i] == 0 || o >= cap) {
                return -1;
            }
            out[o++] = in[i++];
        }
        if (code != 0xFF && i < n) {
            if (o >= cap) {
                return -1;
            }
            out[o++] = 0;
        }
    }
    return (int)o;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

size_t filesvc_frame(uint8_t type, uint8_t seq, const uint8_t *payload, size_t n, uint8_t *out)
{
    static uint8_t body[FILESVC_BODY_MAX];
    if (n + 8 > FILESVC_BODY_MAX) {
        return 0;
    }
    body[0] = 'A';
    body[1] = 'F';
    body[2] = type;
    body[3] = seq;
    if (n) {
        memcpy(body + 4, payload, n);
    }
    put_le32(body + 4 + n, filesvc_crc32(body, 4 + n));
    out[0] = 0;
    const size_t len = filesvc_cobs_encode(body, n + 8, out + 1);
    out[1 + len] = 0;
    return len + 2;
}

void filesvc_reader_init(filesvc_reader_t *r)
{
    r->raw_len = 0;
    r->overflow = false;
}

static bool frame_done(filesvc_reader_t *r)
{
    const int n = filesvc_cobs_decode(r->raw, r->raw_len, r->body, sizeof r->body);
    if (n < 8 || r->body[0] != 'A' || r->body[1] != 'F') {
        return false;
    }
    const uint8_t *c = r->body + n - 4;
    const uint32_t crc = (uint32_t)c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16 | (uint32_t)c[3] << 24;
    if (crc != filesvc_crc32(r->body, (size_t)n - 4)) {
        return false;
    }
    r->type = r->body[2];
    r->seq = r->body[3];
    r->payload = r->body + 4;
    r->payload_len = (size_t)n - 8;
    return true;
}

bool filesvc_reader_feed(filesvc_reader_t *r, uint8_t byte)
{
    if (byte != 0) {
        if (r->raw_len < sizeof r->raw) {
            r->raw[r->raw_len++] = byte;
        } else {
            r->overflow = true;
        }
        return false;
    }
    const bool ok = r->raw_len > 0 && !r->overflow && frame_done(r);
    r->raw_len = 0;
    r->overflow = false;
    return ok;
}

static bool component_ok(const char *p, size_t n)
{
    if (n == 0 || (n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.')) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        const unsigned char c = (unsigned char)p[i];
        if (c < 0x20 || c == 0x7F || strchr("\\:*?\"<>|", c)) {
            return false;
        }
    }
    return true;
}

bool filesvc_path_ok(const char *path, bool allow_root)
{
    const size_t n = strlen(path);
    if (n == 0) {
        return allow_root;
    }
    if (n > FILESVC_PATH_MAX) {
        return false;
    }
    const char *start = path;
    for (const char *p = path;; p++) {
        if (*p == '/' || *p == '\0') {
            if (!component_ok(start, (size_t)(p - start))) {
                return false;
            }
            if (*p == '\0') {
                return true;
            }
            start = p + 1;
        }
    }
}
