#include "wm_compact.h"

#include <string.h>

#define N(a) (sizeof(a) / sizeof((a)[0]))

typedef struct {
    uint8_t len;
    uint8_t b[WM_FORMAT_MAX];
} format_t;

#include "wm_formats.inc"

/* The formats heard, the one used longest ago given up first. */
#define LEARNED_MAX 32
static format_t s_learned[LEARNED_MAX];
static uint32_t s_used[LEARNED_MAX]; /* 0: empty */
static uint32_t s_clock;

uint16_t wm_crc16(const uint8_t *b, size_t n)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint16_t)(b[i] << 8);
        for (int k = 0; k < 8; k++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x3D65) : (uint16_t)(crc << 1);
        }
    }
    return (uint16_t)~crc;
}

void wm_compact_learn(const uint8_t *headers, size_t n)
{
    if (n == 0 || n > WM_FORMAT_MAX) {
        return;
    }
    size_t at = 0;
    for (size_t i = 0; i < LEARNED_MAX; i++) {
        if (s_used[i] && s_learned[i].len == n && memcmp(s_learned[i].b, headers, n) == 0) {
            s_used[i] = ++s_clock;
            return;
        }
        if (s_used[i] < s_used[at]) {
            at = i;
        }
    }
    s_learned[at].len = (uint8_t)n;
    memcpy(s_learned[at].b, headers, n);
    s_used[at] = ++s_clock;
}

void wm_compact_forget(void)
{
    memset(s_used, 0, sizeof s_used);
}

/* How many bytes the header at h takes, 0 when it is cut short. */
static size_t header_len(const uint8_t *h, size_t n)
{
    size_t i = 0;
    while (i < n && (h[i] & 0x80)) {
        i++; /* DIF and DIFEs */
    }
    i++;
    while (i < n && (h[i] & 0x80)) {
        i++; /* VIF and VIFEs */
    }
    i++;
    return i <= n ? i : 0;
}

/* The bytes of data after a header, its length byte with them; 0 when the
 * DIF says none, -1 when it cannot be told. */
static int value_len(uint8_t dif, const uint8_t *d, size_t left)
{
    static const int8_t LEN[16] = {0, 1, 2, 3, 4, 4, 6, 8, 0, 1, 2, 3, 4, 0, 6, -1};
    if ((dif & 0x0F) != 0x0D) {
        return LEN[dif & 0x0F];
    }
    if (left == 0 || d[0] >= 0xF0) {
        return -1;
    }
    const int l = d[0];
    return 1 + (l >= 0xE0 ? l - 0xE0 : l >= 0xD0 ? l - 0xD0 : l >= 0xC0 ? l - 0xC0 : l);
}

static bool filler(const uint8_t *d, size_t from, size_t to)
{
    while (from < to && d[from] == 0x2F) {
        from++;
    }
    return from >= to;
}

/* The full frame's records: each header of the format with its data. enc:
 * where the encrypted part ends when plain data follows it, else 0; the 2F
 * that fill its last block are neither data nor in the full frame's CRC. */
static size_t rebuild(const format_t *t, const uint8_t *d, size_t n, size_t enc, uint8_t *out, size_t cap)
{
    size_t o = 0, at = 0;
    for (size_t h = 0; h < t->len && at < n;) {
        if (at < enc && filler(d, at, enc)) {
            at = enc;
        }
        const size_t hl = header_len(t->b + h, t->len - h);
        const int vl = hl ? value_len(t->b[h], d + at, n - at) : -1;
        if (vl < 0 || at + (size_t)vl > n || o + hl + (size_t)vl > cap) {
            return 0;
        }
        memcpy(out + o, t->b + h, hl);
        memcpy(out + o + hl, d + at, (size_t)vl);
        o += hl + (size_t)vl;
        h += hl;
        at += (size_t)vl;
    }
    return o;
}

bool wm_compact_expand(wm_frame_t *f)
{
    const uint8_t *d = f->data + f->data_at;
    size_t n = f->data_len;
    if (f->sec_mode && n >= 2 && d[0] == 0x2F && d[1] == 0x2F) {
        d += 2; /* the decryption's check */
        n -= 2;
    }
    if (n < 4) {
        return false;
    }
    const uint16_t signature = (uint16_t)(d[0] | (d[1] << 8));
    const uint16_t crc = (uint16_t)(d[2] | (d[3] << 8));
    const size_t at = (size_t)(d - f->data) + 4;
    const size_t enc = f->enc_end > at ? f->enc_end - at : 0;
    uint8_t full[sizeof f->data];
    const size_t cap = sizeof f->data - f->data_at;
    for (size_t i = 0; i < N(FORMATS) + LEARNED_MAX; i++) {
        const size_t l = i - N(FORMATS); /* among the learned */
        const bool known = i < N(FORMATS);
        const format_t *t = known ? &FORMATS[i] : &s_learned[l];
        if ((!known && !s_used[l]) || wm_crc16(t->b, t->len) != signature) {
            continue;
        }
        const size_t len = rebuild(t, d + 4, n - 4, enc, full, cap);
        if (len && wm_crc16(full, len) == crc) {
            memcpy(f->data + f->data_at, full, len);
            f->data_len = len;
            if (!known) {
                s_used[l] = ++s_clock;
            }
            return true;
        }
    }
    return false;
}
