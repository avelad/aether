#include "vendor_build.h"

#include <stdlib.h>
#include <string.h>

#define VDB_MAGIC   0x44564541u        /* "AEVD", the same four bytes the reader wants */
#define VDB_VERSION 1

/* One line at a time. The longest thing either format puts on a line is an
 * IEEE row with a full postal address; anything past this is a row this
 * builder refuses rather than a buffer it overruns. */
#define LINE_MAX 512

/* Names are deduplicated so that Apple's eight hundred assignments cost one
 * copy of "Apple, Inc." rather than eight hundred. Open addressing, a power of
 * two, and generously oversized: a table this size is a quarter of a megabyte
 * against a blob it saves half of, and a full one degrades into linear probing
 * exactly when the file is largest. */
#define HASH_SLOTS 65536u
#define HASH_MASK  (HASH_SLOTS - 1u)
#define HASH_EMPTY 0xFFFFFFFFu

typedef struct {
    uint32_t key;
    uint32_t name_off;
} rec_t;

struct vendor_build_s {
    vendor_build_kind_t kind;

    rec_t *rec;
    uint32_t rec_max, rec_n;

    char *blob;
    size_t blob_max, blob_n;

    uint32_t *hash;             /* slot -> offset into blob, or HASH_EMPTY */

    /* AND ONE FOR THE KEYS, because the registries repeat themselves and the
     * index MUST NOT. IEEE's file has 080030 three times and 0001C8 twice --
     * far enough apart that any "check the last few rows" shortcut misses them,
     * which is exactly the shortcut this had and exactly what it missed. Three
     * duplicate keys in a sorted index do not fail to open; the binary search
     * simply finds one of them, and which one is arbitrary. */
    uint32_t *keys;             /* slot -> record index, or HASH_EMPTY */
    uint32_t keys_slots, keys_mask;

    char line[LINE_MAX];
    size_t line_n;
    bool line_over;         /* this line ran past LINE_MAX; drop it whole */

    uint32_t skipped;
    bool sorted;

    /* YAML only: `- value:` and `name:` arrive on separate lines. */
    bool have_value;
    uint32_t value;

    void *(*alloc)(size_t);
    void (*release)(void *);
};

/* ------------------------------------------------------------------ names */

static uint32_t name_hash(const char *s, size_t n)
{
    uint32_t h = 2166136261u;                    /* FNV-1a */
    for (size_t i = 0; i < n; i++) {
        h ^= (uint8_t)s[i];
        h *= 16777619u;
    }
    return h;
}

/* Returns the offset of `name` in the blob, adding it if new. UINT32_MAX when
 * there is no room left. */
static uint32_t intern(vendor_build_t *b, const char *name, size_t n)
{
    uint32_t slot = name_hash(name, n) & HASH_MASK;
    for (uint32_t probe = 0; probe < HASH_SLOTS; probe++) {
        const uint32_t off = b->hash[slot];
        if (off == HASH_EMPTY) {
            break;
        }
        const char *have = b->blob + off;
        if (strlen(have) == n && memcmp(have, name, n) == 0) {
            return off;
        }
        slot = (slot + 1) & HASH_MASK;
    }
    if (b->blob_n + n + 1 > b->blob_max) {
        return UINT32_MAX;
    }

    const uint32_t off = (uint32_t)b->blob_n;
    memcpy(b->blob + off, name, n);
    b->blob[off + n] = '\0';
    b->blob_n += n + 1;

    /* Re-probe to place it: the loop above stopped at the first empty slot,
     * which is where it goes, but only after the copy exists to compare. */
    slot = name_hash(name, n) & HASH_MASK;
    while (b->hash[slot] != HASH_EMPTY) {
        slot = (slot + 1) & HASH_MASK;
    }
    b->hash[slot] = off;
    return off;
}

/* An integer hash worth the name: a key is a 24-bit OUI, and the low bits of
 * those are anything but uniform -- consecutive blocks go to the same vendor. */
static uint32_t key_hash(uint32_t k)
{
    k ^= k >> 16;
    k *= 0x7feb352du;
    k ^= k >> 15;
    k *= 0x846ca68bu;
    k ^= k >> 16;
    return k;
}

/* Cut to at most `cap` BYTES and never through the middle of a character.
 *
 * The registries are full of names that need more than one byte a letter --
 * "CAMCO Produktions- und Vertriebs-GmbH fuer..." with a real umlaut, a dozen
 * Chinese manufacturers, an EN SPACE somebody typed into a form. A blind cut at
 * 63 bytes lands inside one of those sequences about as often as not, and what
 * comes out is not a shortened name: it is invalid UTF-8, which LVGL draws as a
 * box and which the audit would flag as a missing glyph. */
static size_t utf8_trunc(const char *s, size_t n, size_t cap)
{
    if (n <= cap) {
        return n;
    }
    n = cap;
    /* Walk back off any continuation bytes, then off the lead byte they belong
     * to if its sequence does not fit. */
    while (n > 0 && ((uint8_t)s[n] & 0xC0) == 0x80) {
        n--;
    }
    return n;
}

static void add(vendor_build_t *b, uint32_t key, const char *name, size_t n)
{
    if (n == 0) {
        b->skipped++;
        return;
    }
    n = utf8_trunc(name, n, VENDOR_BUILD_NAME_MAX);
    if (n == 0) {
        b->skipped++;
        return;
    }

    const uint32_t off = intern(b, name, n);
    if (off == UINT32_MAX) {
        b->skipped++;
        return;
    }

    /* LAST ONE WINS. A reassigned block appears twice in the registry and the
     * later row is the current owner -- which is also what the host tool does,
     * since a Python dict does it by construction. */
    uint32_t slot = key_hash(key) & b->keys_mask;
    while (b->keys[slot] != HASH_EMPTY) {
        const uint32_t i = b->keys[slot];
        if (b->rec[i].key == key) {
            b->rec[i].name_off = off;
            return;
        }
        slot = (slot + 1) & b->keys_mask;
    }

    if (b->rec_n >= b->rec_max) {
        b->skipped++;
        return;
    }
    b->keys[slot] = b->rec_n;
    b->rec[b->rec_n].key = key;
    b->rec[b->rec_n].name_off = off;
    b->rec_n++;
    b->sorted = false;
}

/* -------------------------------------------------------------------- CSV */

/* One field of an RFC 4180 row, starting at `*p`. Returns the field's bytes in
 * `out`/`len` (pointing into `buf`, which is rewritten in place to undo the
 * doubled quotes) and advances `*p` past the comma.
 *
 * QUOTES ARE NOT DECORATION HERE: "Cisco Systems, Inc" contains the delimiter,
 * and a splitter that ignored them would file the vendor as "Cisco Systems"
 * and shift every field after it. */
static bool csv_field(char **p, char **out, size_t *len)
{
    char *s = *p;
    if (*s == '\0') {
        return false;
    }

    char *w;
    if (*s == '"') {
        s++;
        *out = w = s;
        for (;;) {
            if (*s == '\0') {
                break;                      /* unterminated: take what there is */
            }
            if (*s == '"') {
                if (s[1] == '"') {
                    *w++ = '"';
                    s += 2;
                    continue;
                }
                s++;                                    /* closing quote */
                break;
            }
            *w++ = *s++;
        }
        *len = (size_t)(w - *out);
        while (*s && *s != ',') {
            s++;                    /* junk after the quote */
        }
    } else {
        *out = s;
        while (*s && *s != ',') {
            s++;
        }
        *len = (size_t)(s - *out);
    }
    if (*s == ',') {
        s++;
    }
    *p = s;
    return true;
}

/* SPACE IS NOT ALWAYS 0x20, and one of these files proves it: the OUI for
 * Jlztlink ends in U+2002 EN SPACE, typed into IEEE's form by somebody who
 * pasted the name from a document. Python's str.strip() removes it and a C loop
 * looking for ' ' does not, which is the entire difference between the two
 * builders after everything else was made to agree.
 *
 * An explicit list rather than a Unicode property table: these are the
 * separators that appear in text people paste out of word processors and web
 * pages, they are three bytes at most, and a table for the rest would be
 * kilobytes to catch a case that has never occurred. */
static size_t space_suffix(const char *s, size_t n)
{
    static const char *const SP[] = {
        "\xc2\xa0",                                  /* U+00A0 NO-BREAK SPACE */
        "\xe2\x80\x80", "\xe2\x80\x81", "\xe2\x80\x82",  /* U+2000..2002 */
        "\xe2\x80\x83", "\xe2\x80\x89", "\xe2\x80\x8a",  /* em, thin, hair */
        "\xe2\x80\x8b", "\xe3\x80\x80", "\xef\xbb\xbf",  /* ZWSP, ideographic, BOM */
    };
    for (size_t i = 0; i < sizeof SP / sizeof SP[0]; i++) {
        const size_t l = strlen(SP[i]);
        if (n >= l && memcmp(s + n - l, SP[i], l) == 0) {
            return l;
        }
    }
    return 0;
}

static void trim(char **s, size_t *n)
{
    for (;;) {
        const size_t before = *n;
        while (*n && (**s == ' ' || **s == '\t')) {
            (*s)++;
            (*n)--;
        }
        while (*n && ((*s)[*n - 1] == ' ' || (*s)[*n - 1] == '\t' || (*s)[*n - 1] == '\r' ||
                         (*s)[*n - 1] == '\n')) {
            (*n)--;
        }
        size_t l = space_suffix(*s, *n);
        while (l) {
            *n -= l;
            l = space_suffix(*s, *n);
        }
        if (*n == before) {
            return;
        }
    }
}

/* Registry,Assignment,Organization Name,Organization Address */
static void csv_line(vendor_build_t *b, char *line)
{
    char *p = line;
    char *f;
    size_t n;

    if (!csv_field(&p, &f, &n)) {
        b->skipped++;
        return;
    }    /* Registry */

    if (!csv_field(&p, &f, &n)) {
        b->skipped++;
        return;
    }    /* Assignment */
    trim(&f, &n);
    if (n != 6) {
        b->skipped++;
        return;
    }                    /* the header row lands here */
    uint32_t key = 0;
    for (size_t i = 0; i < 6; i++) {
        const char c = f[i];
        uint32_t d;
        if (c >= '0' && c <= '9') {
            d = (uint32_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            d = (uint32_t)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            d = (uint32_t)(c - 'A' + 10);
        } else {
            b->skipped++;
            return;
        }
        key = (key << 4) | d;
    }

    if (!csv_field(&p, &f, &n)) {
        b->skipped++;
        return;
    }    /* Organization Name */
    trim(&f, &n);
    add(b, key, f, n);
}

/* ------------------------------------------------------------------- YAML */

/*   - value: 0x004C
 *     name: Apple, Inc.
 *
 * Two lines, in that order, and nothing else on them that matters. Written to
 * the shape of this one file rather than as a YAML parser: the alternative is
 * a dependency for two fields, which is the same call the host tool made. */
static void yaml_line(vendor_build_t *b, char *line)
{
    char *s = line;
    size_t n = strlen(s);
    trim(&s, &n);
    s[n] = '\0';

    if (strncmp(s, "- value:", 8) == 0) {
        char *v = s + 8;
        while (*v == ' ') {
            v++;
        }
        b->value = (uint32_t)strtoul(v, NULL, (v[0] == '0' && (v[1] == 'x' || v[1] == 'X')) ? 16 : 10);
        b->have_value = true;
        return;
    }
    if (b->have_value && strncmp(s, "name:", 5) == 0) {
        char *v = s + 5;
        size_t len = strlen(v);
        trim(&v, &len);
        v[len] = '\0';
        /* The SIG quotes names containing a colon. Strip a matched pair. */
        if (len >= 2 && ((v[0] == '"' && v[len - 1] == '"') || (v[0] == '\'' && v[len - 1] == '\''))) {
            v++;
            len -= 2;
            trim(&v, &len);                 /* and again inside the quotes */
        }
        add(b, b->value, v, len);
        b->have_value = false;
    }
}

/* ------------------------------------------------------------------ feeding */

static void take_line(vendor_build_t *b)
{
    if (b->line_over) {
        b->line_over = false;
        b->line_n = 0;
        b->skipped++;
        return;
    }
    b->line[b->line_n] = '\0';
    if (b->line_n > 0) {
        if (b->kind == VENDOR_BUILD_OUI) {
            csv_line(b, b->line);
        } else {
            yaml_line(b, b->line);
        }
    }
    b->line_n = 0;
}

bool vendor_build_feed(vendor_build_t *b, const void *data, size_t len)
{
    if (b == NULL || (data == NULL && len)) {
        return false;
    }
    const uint8_t *p = data;
    for (size_t i = 0; i < len; i++) {
        const char c = (char)p[i];
        if (c == '\n') {
            take_line(b);
            continue;
        }
        if (b->line_n + 1 >= LINE_MAX) {
            b->line_over = true;
            continue;
        }
        b->line[b->line_n++] = c;
    }
    return true;
}

void vendor_build_end(vendor_build_t *b)
{
    if (b == NULL) {
        return;
    }
    if (b->line_n || b->line_over) {
        take_line(b);
    }
}

/* ------------------------------------------------------------------ output */

static int by_key(const void *a, const void *b)
{
    const uint32_t ka = ((const rec_t *)a)->key;
    const uint32_t kb = ((const rec_t *)b)->key;
    return (ka > kb) - (ka < kb);
}

size_t vendor_build_size(const vendor_build_t *b)
{
    if (b == NULL) {
        return 0;
    }
    return 16 + (size_t)b->rec_n * 8 + b->blob_n;
}

size_t vendor_build_finish(vendor_build_t *b, void *out, size_t cap)
{
    if (b == NULL || out == NULL) {
        return 0;
    }
    const size_t need = vendor_build_size(b);
    if (need > cap || b->rec_n == 0) {
        return 0;
    }

    /* SORTED BY KEY, because the reader binary-searches the index and never
     * checks. An unsorted file does not fail to open; it answers wrong. */
    if (!b->sorted) {
        qsort(b->rec, b->rec_n, sizeof b->rec[0], by_key);
        b->sorted = true;
    }

    uint8_t *o = out;
    const uint32_t names_off = (uint32_t)(16 + b->rec_n * 8);
    /* Byte by byte rather than a struct cast: both ends are little-endian
     * today and that is exactly the assumption that rots quietly. */
    const uint32_t hdr32[2] = {VDB_MAGIC, b->rec_n};
    memcpy(o + 0, &hdr32[0], 4);
    o[4] = VDB_VERSION;
    o[5] = 0;
    o[6] = (uint8_t)b->kind;
    o[7] = 0;
    memcpy(o + 8, &hdr32[1], 4);
    memcpy(o + 12, &names_off, 4);

    /* THE BLOB IS REBUILT IN KEY ORDER, and not for tidiness.
     *
     * Names were interned as rows arrived, so the working blob is in whatever
     * order IEEE happens to publish. The host tool interns while walking the
     * sorted keys, so its blob comes out differently -- same names, same
     * lookups, different offsets, different file. Both are correct and only one
     * of them can be compared with `cmp`, which is the whole value of having
     * two implementations of a format.
     *
     * So this walks the sorted index and re-interns into the caller's buffer,
     * reusing the name table with the offsets it will actually write. It costs
     * one pass and no extra memory: the destination is already allocated. */
    memset(b->hash, 0xFF, HASH_SLOTS * sizeof(uint32_t));
    char *dst = (char *)(o + names_off);
    size_t dst_n = 0;
    const size_t blob_cap = cap - names_off;

    uint8_t *idx = o + 16;
    for (uint32_t i = 0; i < b->rec_n; i++) {
        const char *name = b->blob + b->rec[i].name_off;
        const size_t n = strlen(name);

        uint32_t slot = name_hash(name, n) & HASH_MASK;
        uint32_t off = UINT32_MAX;
        for (uint32_t probe = 0; probe < HASH_SLOTS; probe++) {
            const uint32_t at = b->hash[slot];
            if (at == HASH_EMPTY) {
                break;
            }
            if (strlen(dst + at) == n && memcmp(dst + at, name, n) == 0) {
                off = at;
                break;
            }
            slot = (slot + 1) & HASH_MASK;
        }
        if (off == UINT32_MAX) {
            if (dst_n + n + 1 > blob_cap) {
                return 0;    /* cannot happen: sized above */
            }
            off = (uint32_t)dst_n;
            memcpy(dst + off, name, n);
            dst[off + n] = '\0';
            dst_n += n + 1;
            b->hash[slot] = off;
        }
        memcpy(idx + (size_t)i * 8 + 0, &b->rec[i].key, 4);
        memcpy(idx + (size_t)i * 8 + 4, &off, 4);
    }
    /* Re-interning in a different order can only ever produce the same set of
     * names, so the size is the size that was reserved. */
    return names_off + dst_n;
}

/* ------------------------------------------------------------- lifecycle */

void vendor_build_reserve(uint32_t max_entries, size_t blob_bytes, size_t *working_bytes, size_t *file_bytes)
{
    uint32_t slots = 16;
    while (slots < max_entries * 2u && slots < (1u << 22)) {
        slots <<= 1;
    }
    if (working_bytes) {
        *working_bytes = (size_t)max_entries * sizeof(rec_t) + blob_bytes +
                         (size_t)(HASH_SLOTS + slots) * sizeof(uint32_t) + sizeof(vendor_build_t);
    }
    if (file_bytes) {
        *file_bytes = 16 + (size_t)max_entries * 8 + blob_bytes;
    }
}

static void *dflt_alloc(size_t n)
{
    return malloc(n);
}
static void dflt_free(void *p)
{
    free(p);
}

vendor_build_t *vendor_build_begin(vendor_build_kind_t kind, uint32_t max_entries, size_t blob_bytes,
    void *(*alloc)(size_t), void (*release)(void *))
{
    if (max_entries == 0 || blob_bytes == 0) {
        return NULL;
    }
    if (alloc == NULL || release == NULL) {
        alloc = dflt_alloc;
        release = dflt_free;
    }

    vendor_build_t *b = alloc(sizeof *b);
    if (b == NULL) {
        return NULL;
    }
    memset(b, 0, sizeof *b);
    b->kind = kind;
    b->alloc = alloc;
    b->release = release;
    b->rec_max = max_entries;
    b->blob_max = blob_bytes;

    /* Twice the entries, rounded up to a power of two: open addressing turns
     * into linear scanning as it fills, and it fills exactly when the file is
     * biggest. */
    uint32_t slots = 16;
    while (slots < max_entries * 2u && slots < (1u << 22)) {
        slots <<= 1;
    }
    b->keys_slots = slots;
    b->keys_mask = slots - 1;

    b->rec = alloc((size_t)max_entries * sizeof(rec_t));
    b->blob = alloc(blob_bytes);
    b->hash = alloc(HASH_SLOTS * sizeof(uint32_t));
    b->keys = alloc((size_t)slots * sizeof(uint32_t));
    if (b->rec == NULL || b->blob == NULL || b->hash == NULL || b->keys == NULL) {
        vendor_build_free(b);
        return NULL;
    }
    memset(b->hash, 0xFF, HASH_SLOTS * sizeof(uint32_t));   /* HASH_EMPTY */
    memset(b->keys, 0xFF, (size_t)slots * sizeof(uint32_t));
    return b;
}

void vendor_build_free(vendor_build_t *b)
{
    if (b == NULL) {
        return;
    }
    void (*release)(void *) = b->release;
    if (b->rec) {
        release(b->rec);
    }
    if (b->blob) {
        release(b->blob);
    }
    if (b->hash) {
        release(b->hash);
    }
    if (b->keys) {
        release(b->keys);
    }
    release(b);
}

uint32_t vendor_build_count(const vendor_build_t *b)
{
    return b ? b->rec_n : 0;
}
uint32_t vendor_build_skipped(const vendor_build_t *b)
{
    return b ? b->skipped : 0;
}
