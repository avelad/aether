/* os_rf_wmbus.h: see there. */
#include "os_rf_wmbus.h"

#include <string.h>

#include "os_rf.h"

/* Each nibble's 6-chip code, EN 13757-4 (rtl-wmbus mode_t_util.h). */
static const uint8_t k_code[16] = {
    0x16, 0x0D, 0x0E, 0x0B, 0x1C, 0x19, 0x1A, 0x13, 0x2C, 0x25, 0x26, 0x23, 0x34, 0x31, 0x32, 0x29,
};

uint16_t os_rf_wmbus_crc(const uint8_t *data, size_t n)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint16_t)(data[i] << 8);
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x3D65u) : (uint16_t)(crc << 1);
        }
    }
    return (uint16_t)~crc;
}

/* The nibble of 6-bit symbol k, -1 when it is no code, -2 past the data. */
static int symbol(const uint8_t *raw, size_t n, size_t k)
{
    const size_t bit = 6 * k;
    if (bit + 6 > 8 * n) {
        return -2;
    }
    const size_t at = bit / 8;
    const uint16_t w = (uint16_t)((raw[at] << 8) | (at + 1 < n ? raw[at + 1] : 0));
    const uint8_t c = (uint8_t)((w >> (10 - bit % 8)) & 0x3Fu);
    for (int v = 0; v < 16; v++) {
        if (k_code[v] == c) {
            return v;
        }
    }
    return -1;
}

/* The frame as sent, L and CRCs included, and which bytes are good. */
typedef struct {
    uint8_t b[300];
    bool bad[300];
    size_t have; /* bytes received */
} wire_t;

static void t1_bytes(const uint8_t *raw, size_t n, wire_t *w)
{
    w->have = 0;
    for (size_t i = 0; i < sizeof w->b; i++) {
        const int hi = symbol(raw, n, 2 * i);
        const int lo = symbol(raw, n, 2 * i + 1);
        if (hi == -2 || lo == -2) {
            return;
        }
        w->b[i] = (uint8_t)(((hi < 0 ? 0 : hi) << 4) | (lo < 0 ? 0 : lo));
        w->bad[i] = hi < 0 || lo < 0;
        w->have = i + 1;
    }
}

/* One block: `data` bytes from wire offset `at`, then its CRC; the data goes
 * to out (without L when at == 0). False when it failed. */
static bool block(const wire_t *w, size_t at, size_t data, uint8_t *out, size_t *o)
{
    bool ok = at + data + 2 <= w->have;
    for (size_t i = at; ok && i < at + data + 2; i++) {
        ok = !w->bad[i];
    }
    if (ok) {
        const uint16_t crc = (uint16_t)((w->b[at + data] << 8) | w->b[at + data + 1]);
        ok = os_rf_wmbus_crc(w->b + at, data) == crc;
    }
    for (size_t i = at; i < at + data; i++) {
        if (i == 0) {
            continue; /* L */
        }
        out[(*o)++] = i < w->have ? w->b[i] : 0;
    }
    return ok;
}

/* Format A: L counts the data bytes only; a block of 10 (L included), then
 * blocks of 16 and a last one, each with its CRC. */
static bool format_a(const wire_t *w, uint8_t *out, size_t cap, os_rf_wmbus_frame_t *f)
{
    const size_t L = w->b[0];
    if (L < 9 || L > cap) {
        return false;
    }
    size_t at = 0;
    size_t o = 0;
    size_t left = L + 1; /* data bytes, L included */
    for (uint32_t i = 0; left; i++) {
        const size_t data = i == 0 ? 10 : 16;
        const size_t take = data < left ? data : left;
        if (!block(w, at, take, out, &o) && i < 32) {
            f->crc_bad |= 1u << i;
        }
        at += take + 2;
        left -= take;
    }
    f->len = (uint16_t)o;
    return true;
}

/* Format B: L counts every byte after it, the CRCs too; one CRC after the
 * first 126 bytes (L included), one after the rest. */
static bool format_b(const wire_t *w, uint8_t *out, size_t cap, os_rf_wmbus_frame_t *f)
{
    const size_t L = w->b[0];
    const size_t total = L + 1;
    const size_t first = total < 128 ? total : 128;
    if (L < 11 || L - 2 > cap || (total > 128 && (total - 128 < 3 || L - 4 > cap))) {
        return false;
    }
    size_t o = 0;
    if (!block(w, 0, first - 2, out, &o)) {
        f->crc_bad |= 1u;
    }
    if (total > 128 && !block(w, 128, total - 128 - 2, out, &o)) {
        f->crc_bad |= 2u;
    }
    f->len = (uint16_t)o;
    return true;
}

bool os_rf_wmbus_decode(const uint8_t *raw, size_t n, uint32_t accept, uint8_t *out, size_t cap,
    os_rf_wmbus_frame_t *f)
{
    wire_t w; /* 600 bytes on the session task's stack: two sessions decode at once */
    memset(f, 0, sizeof *f);
    if (n >= 3 && raw[0] == 0x54 && (raw[1] == 0xCD || raw[1] == 0x3D)) {
        f->mode = OS_RF_WMBUS_C1;
        f->format_b = raw[1] == 0x3D;
        w.have = n - 2 < sizeof w.b ? n - 2 : sizeof w.b;
        memcpy(w.b, raw + 2, w.have);
        memset(w.bad, 0, sizeof w.bad);
    } else {
        f->mode = OS_RF_WMBUS_T1;
        t1_bytes(raw, n, &w);
        if (w.have == 0 || w.bad[0]) {
            return false;
        }
    }
    if (!(accept & (1u << f->mode))) {
        return false;
    }
    const bool ok = f->format_b ? format_b(&w, out, cap, f) : format_a(&w, out, cap, f);
    return ok && !(f->crc_bad & 1u);
}
