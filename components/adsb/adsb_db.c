/* The aircraft database format and its builder: adsb_db.h has the contract. */
#include "adsb_db.h"

#include <stdio.h>
#include <string.h>

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

void adsb_db_header(uint8_t out[ADSB_DB_HEADER], uint32_t count)
{
    memcpy(out, ADSB_DB_MAGIC, 8);
    put32(out + 8, ADSB_DB_VERSION);
    put32(out + 12, count);
}

int64_t adsb_db_header_count(const uint8_t in[ADSB_DB_HEADER])
{
    if (memcmp(in, ADSB_DB_MAGIC, 8) != 0 || get32(in + 8) != ADSB_DB_VERSION) {
        return -1;
    }
    return get32(in + 12);
}

static void put_text(uint8_t *dst, size_t n, const char *src)
{
    memset(dst, 0, n);
    const size_t k = strlen(src);
    memcpy(dst, src, k < n ? k : n);
}

static void get_text(char *dst, size_t cap, const uint8_t *src, size_t n)
{
    size_t k = n < cap - 1 ? n : cap - 1;
    memcpy(dst, src, k);
    dst[k] = '\0';
    k = strlen(dst);
    while (k > 0 && dst[k - 1] == ' ') {
        dst[--k] = '\0';
    }
}

void adsb_db_pack(const adsb_db_entry_t *e, uint8_t out[ADSB_DB_RECORD])
{
    put32(out, e->icao);
    out[4] = e->military ? 1u : 0u;
    put_text(out + 5, 12, e->reg);
    put_text(out + 17, 4, e->type);
    put_text(out + 21, 27, e->desc);
}

void adsb_db_unpack(const uint8_t in[ADSB_DB_RECORD], adsb_db_entry_t *e)
{
    memset(e, 0, sizeof *e);
    e->icao = get32(in);
    e->military = in[4] & 1u;
    get_text(e->reg, sizeof e->reg, in + 5, 12);
    get_text(e->type, sizeof e->type, in + 17, 4);
    get_text(e->desc, sizeof e->desc, in + 21, 27);
}

long adsb_gzip_header_len(const uint8_t *p, size_t n)
{
    if (n < 10) {
        return 0;
    }
    if (p[0] != 0x1F || p[1] != 0x8B || p[2] != 8) {
        return -1;   /* magic, deflate */
    }
    const uint8_t flg = p[3];
    if (flg & 0xE0) {
        return -1;                                   /* reserved bits */
    }
    size_t pos = 10;
    if (flg & 0x04) {                                            /* FEXTRA */
        if (n < pos + 2) {
            return 0;
        }
        pos += 2 + (size_t)(p[pos] | p[pos + 1] << 8);
    }
    for (int field = 0; field < 2; field++) {                    /* FNAME, FCOMMENT */
        if (!(flg & (field ? 0x10 : 0x08))) {
            continue;
        }
        while (pos < n && p[pos]) {
            pos++;
        }
        if (pos >= n) {
            return 0;
        }
        pos++;
    }
    if (flg & 0x02) {
        pos += 2;                                    /* FHCRC */
    }
    return pos <= n ? (long)pos : 0;
}

/* --- the CSV --------------------------------------------------------------- */

void adsb_db_builder_init(adsb_db_builder_t *b, adsb_db_emit_fn emit, void *ctx)
{
    memset(b, 0, sizeof *b);
    b->emit = emit;
    b->ctx = ctx;
}

static int hexval(char c)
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

/* Copy a field, keeping printable ASCII only: the record is drawn in fonts
 * that carry Latin-1, and the source is a crowd-maintained file. */
static void field(char *dst, size_t cap, const char *src, size_t n)
{
    size_t k = 0;
    for (size_t i = 0; i < n && k + 1 < cap; i++) {
        if (src[i] >= 0x20 && src[i] < 0x7F) {
            dst[k++] = src[i];
        }
    }
    dst[k] = '\0';
}

static void line_done(adsb_db_builder_t *b)
{
    const char *s = b->line;
    const size_t n = b->len;
    const char *f[6];
    size_t fl[6];
    size_t nf = 0;
    size_t start = 0;
    for (size_t i = 0; i <= n && nf < 6; i++) {
        if (i == n || s[i] == ';') {
            f[nf] = s + start;
            fl[nf] = i - start;
            nf++;
            start = i + 1;
        }
    }
    if (nf < 5 || fl[0] != 6) {
        b->skipped++;
        return;
    }
    uint32_t icao = 0;
    for (int i = 0; i < 6; i++) {
        const int v = hexval(f[0][i]);
        if (v < 0) {
            b->skipped++;
            return;
        }
        icao = icao << 4 | (uint32_t)v;
    }
    if (b->any && icao <= b->last_icao) {
        b->skipped++;
        return;
    }
    adsb_db_entry_t e;
    memset(&e, 0, sizeof e);
    e.icao = icao;
    field(e.reg, sizeof e.reg, f[1], fl[1]);
    field(e.type, sizeof e.type, f[2], fl[2]);
    e.military = fl[3] > 0 && f[3][0] == '1';
    field(e.desc, sizeof e.desc, f[4], fl[4]);
    /* A row that says nothing beyond its address is not worth a record. */
    if (!e.reg[0] && !e.type[0] && !e.desc[0]) {
        b->skipped++;
        return;
    }
    uint8_t rec[ADSB_DB_RECORD];
    adsb_db_pack(&e, rec);
    if (!b->emit(b->ctx, rec)) {
        b->failed = true;
        return;
    }
    b->rows++;
    b->last_icao = icao;
    b->any = true;
}

bool adsb_db_builder_feed(adsb_db_builder_t *b, const char *text, size_t n)
{
    for (size_t i = 0; i < n && !b->failed; i++) {
        const char c = text[i];
        if (c == '\n') {
            if (b->overlong) {
                b->skipped++;
            } else {
                line_done(b);
            }
            b->len = 0;
            b->overlong = false;
        } else if (c != '\r') {
            if (b->len < sizeof b->line - 1) {
                b->line[b->len++] = c;
            } else {
                b->overlong = true;
            }
        }
    }
    return !b->failed;
}

bool adsb_db_builder_finish(adsb_db_builder_t *b)
{
    if (b->len && !b->overlong && !b->failed) {
        line_done(b);
    }
    b->len = 0;
    return !b->failed;
}

/* --- airlines ---------------------------------------------------------------- */

void adsb_ops_header(uint8_t out[ADSB_DB_HEADER], uint32_t count)
{
    memcpy(out, ADSB_OPS_MAGIC, 8);
    put32(out + 8, ADSB_OPS_VERSION);
    put32(out + 12, count);
}

int64_t adsb_ops_header_count(const uint8_t in[ADSB_DB_HEADER])
{
    if (memcmp(in, ADSB_OPS_MAGIC, 8) != 0 || get32(in + 8) != ADSB_OPS_VERSION) {
        return -1;
    }
    return get32(in + 12);
}

void adsb_ops_pack(const adsb_operator_t *o, uint8_t out[ADSB_OPS_RECORD])
{
    put_text(out, 4, o->code);
    put_text(out + 4, 26, o->radio);
    put_text(out + 30, 66, o->name);
    put_text(out + 96, 32, o->country);
}

void adsb_ops_unpack(const uint8_t in[ADSB_OPS_RECORD], adsb_operator_t *o)
{
    memset(o, 0, sizeof *o);
    get_text(o->code, sizeof o->code, in, 4);
    get_text(o->radio, sizeof o->radio, in + 4, 26);
    get_text(o->name, sizeof o->name, in + 30, 66);
    get_text(o->country, sizeof o->country, in + 96, 32);
}

bool adsb_callsign_designator(const char *cs, char out[4])
{
    if (!cs) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        if (cs[i] < 'A' || cs[i] > 'Z') {
            return false;
        }
    }
    if (cs[3] < '0' || cs[3] > '9') {
        return false;
    }
    memcpy(out, cs, 3);
    out[3] = '\0';
    return true;
}

enum {
    J_START,
    J_KEY_WAIT,
    J_KEY,
    J_COLON,
    J_ARR,
    J_VAL_WAIT,
    J_VAL,
    J_VAL_SEP,
    J_AFTER,
    J_END
};

void adsb_ops_builder_init(adsb_ops_builder_t *b, adsb_ops_emit_fn emit, void *ctx)
{
    memset(b, 0, sizeof *b);
    b->emit = emit;
    b->ctx = ctx;
}

/* Append one character of a JSON string. \uXXXX becomes UTF-8 for Latin-1,
 * which is what the UI faces carry, and '?' beyond it. */
static void str_put(adsb_ops_builder_t *b, uint32_t c)
{
    if (c >= 0x100) {
        c = '?';
    }
    if (c >= 0x80) {
        if (b->len + 2 < sizeof b->str) {
            b->str[b->len++] = (char)(0xC0 | (c >> 6));
            b->str[b->len++] = (char)(0x80 | (c & 0x3F));
        }
    } else if (b->len + 1 < sizeof b->str) {
        b->str[b->len++] = (char)c;
    }
}

/* Copy, cut to fit, never through the middle of a UTF-8 sequence. */
static void copy_fit(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) {
            n--;
        }
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void string_done(adsb_ops_builder_t *b)
{
    b->str[b->len] = '\0';
    switch (b->field) {
    case 0: {
        const bool three = b->len == 3 && b->str[0] >= 'A' && b->str[0] <= 'Z' && b->str[1] >= 'A' &&
                           b->str[1] <= 'Z' && b->str[2] >= 'A' && b->str[2] <= 'Z';
        memset(&b->cur, 0, sizeof b->cur);
        b->key_ok = three;
        if (three) {
            memcpy(b->cur.code, b->str, 4);
        }
        break;
    }
    case 1:
        copy_fit(b->cur.name, sizeof b->cur.name, b->str);
        break;
    case 2:
        copy_fit(b->cur.country, sizeof b->cur.country, b->str);
        break;
    case 3:
        copy_fit(b->cur.radio, sizeof b->cur.radio, b->str);
        break;
    default:
        break;
    }
}

static void entry_done(adsb_ops_builder_t *b)
{
    if (!b->key_ok) {
        b->skipped++;
        return;
    }
    uint8_t rec[ADSB_OPS_RECORD];
    adsb_ops_pack(&b->cur, rec);
    if (!b->emit(b->ctx, rec)) {
        b->failed = true;
        return;
    }
    b->rows++;
}

static int is_space(char c)
{
    return c == ' ' || c == '\n' || c == '\r' || c == '\t';
}

/* One character inside a key or value string: escapes, the closing quote, or
 * a character of the string. */
static void string_char(adsb_ops_builder_t *b, char c)
{
    if (b->esc > 0) {
        const int v = hexval(c);
        if (v < 0) {
            b->malformed = true;
            return;
        }
        b->uni = b->uni << 4 | (uint32_t)v;
        if (--b->esc == 0) {
            str_put(b, b->uni);
        }
        return;
    }
    if (b->esc < 0) {                            /* the character after a backslash */
        b->esc = 0;
        switch (c) {
        case 'u':
            b->esc = 4;
            b->uni = 0;
            break;
        case 'n':
        case 'r':
        case 't':
        case 'b':
        case 'f':
            str_put(b, ' ');
            break;
        default:
            str_put(b, (unsigned char)c);
            break;
        }
        return;
    }
    if (c == '\\') {
        b->esc = -1;
        return;
    }
    if (c == '"') {
        string_done(b);
        b->state = b->state == J_KEY ? J_COLON : J_VAL_SEP;
        return;
    }
    str_put(b, (unsigned char)c);
}

/* Moves to `next` when `c` is `want`, otherwise the document is malformed. */
static void expect(adsb_ops_builder_t *b, char c, char want, int next)
{
    if (c == want) {
        b->state = next;
    } else {
        b->malformed = true;
    }
}

/* A value list closes: the entry is complete. */
static void list_done(adsb_ops_builder_t *b)
{
    entry_done(b);
    b->state = J_AFTER;
}

/* One non-blank character outside a string: the object's punctuation. */
static void structure_char(adsb_ops_builder_t *b, char c)
{
    switch (b->state) {
    case J_START:
        expect(b, c, '{', J_KEY_WAIT);
        break;
    case J_KEY_WAIT:
        if (c == '"') {
            b->state = J_KEY;
            b->len = 0;
            b->field = 0;
        } else {
            expect(b, c, '}', J_END);
        }
        break;
    case J_COLON:
        expect(b, c, ':', J_ARR);
        break;
    case J_ARR:
        if (c == '[') {
            b->state = J_VAL_WAIT;
            b->field = 0;
        } else {
            b->malformed = true;
        }
        break;
    case J_VAL_WAIT:
        if (c == '"') {
            b->state = J_VAL;
            b->len = 0;
            b->field++;
        } else if (c == ']') {
            list_done(b);
        } else {
            b->malformed = true;
        }
        break;
    case J_VAL_SEP:
        if (c == ']') {
            list_done(b);
        } else {
            expect(b, c, ',', J_VAL_WAIT);
        }
        break;
    case J_AFTER:
        if (c == '}') {
            b->state = J_END;
        } else {
            expect(b, c, ',', J_KEY_WAIT);
        }
        break;
    default:
        break;                                   /* J_END: trailing bytes ignored */
    }
}

bool adsb_ops_builder_feed(adsb_ops_builder_t *b, const char *text, size_t n)
{
    for (size_t i = 0; i < n && !b->failed && !b->malformed; i++) {
        const char c = text[i];
        /* Inside a string: the one place whitespace and punctuation count. */
        if (b->state == J_KEY || b->state == J_VAL) {
            string_char(b, c);
        } else if (!is_space(c)) {
            structure_char(b, c);
        }
    }
    return !b->failed && !b->malformed;
}
