#include "vendor_db.h"

#include <stdio.h>
#include <string.h>

/* On-disk shape. Little-endian throughout, which both the P4 and the host are.
 *
 *   header    magic "AEVD", version, kind, count, offset of the string blob
 *   index     `count` records of { key, name offset }, SORTED BY KEY
 *   names     NUL-terminated strings
 *
 * The index is fixed-width so a binary search is arithmetic on a file offset —
 * no parse, no allocation, and the file is never read whole. */
#define VDB_MAGIC   0x44564541u        /* "AEVD" */
#define VDB_VERSION 1

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t kind;                     /* 0 = OUI, 1 = SIG company */
    uint32_t count;
    uint32_t names_off;
} vdb_hdr_t;

typedef struct {
    uint32_t key;
    uint32_t name_off;
} vdb_rec_t;

static const char *s_oui_path = VENDOR_DB_OUI_PATH;
static const char *s_company_path = VENDOR_DB_COMPANY_PATH;
static bool s_have_oui, s_have_company;

/* --------------------------------------------------------------- the cache
 *
 * WITHOUT IT EVERY LOOKUP IS A FILE OPEN AND SIXTEEN SEEKS, ON THE UI TASK.
 *
 * The binary search keeps a megabyte table off the heap, but the same question
 * is asked over and over: app_wifi rebuilds its list every two seconds, so
 * twenty rows would be twenty fopen/fclose pairs and some three hundred seeks
 * against the card every two seconds -- all of it between the finger and the
 * screen.
 *
 * A handful of vendors are in range at any moment, and the answer for an OUI
 * does not change, so the cache is tiny and never invalidated except when the
 * files themselves do. MISSES ARE CACHED TOO -- an unlisted block costs the
 * same full search as a listed one, and a device whose vendor is unknown is
 * asked about just as often. */
#define VDB_CACHE_N  32
#define VDB_NAME_MAX 64

typedef struct {
    uint32_t key;
    uint16_t kind;
    bool used;
    bool hit;          /* false: searched for, genuinely not there */
    uint32_t stamp;
    char name[VDB_NAME_MAX];
} vdb_cache_t;

static vdb_cache_t s_cache[VDB_CACHE_N];
static uint32_t s_clock;

static void cache_clear(void)
{
    memset(s_cache, 0, sizeof s_cache);
    s_clock = 0;
}

static vdb_cache_t *cache_find(uint16_t kind, uint32_t key)
{
    for (int i = 0; i < VDB_CACHE_N; i++) {
        if (s_cache[i].used && s_cache[i].kind == kind && s_cache[i].key == key) {
            s_cache[i].stamp = ++s_clock;
            return &s_cache[i];
        }
    }
    return NULL;
}

/* The least recently asked-for slot, which is the one least likely to be asked
 * for again -- the same reasoning as the co-processor's device tables. */
static vdb_cache_t *cache_slot(uint16_t kind, uint32_t key)
{
    vdb_cache_t *oldest = &s_cache[0];
    for (int i = 0; i < VDB_CACHE_N; i++) {
        if (!s_cache[i].used) {
            oldest = &s_cache[i];
            break;
        }
        if (s_cache[i].stamp < oldest->stamp) {
            oldest = &s_cache[i];
        }
    }
    memset(oldest, 0, sizeof *oldest);
    oldest->used = true;
    oldest->kind = kind;
    oldest->key = key;
    oldest->stamp = ++s_clock;
    return oldest;
}

void vendor_db_set_paths(const char *oui, const char *company)
{
    s_oui_path = oui ? oui : VENDOR_DB_OUI_PATH;
    s_company_path = company ? company : VENDOR_DB_COMPANY_PATH;
    s_have_oui = s_have_company = false;
    /* The answers belonged to the previous files. */
    cache_clear();
}

/* Read and validate the header. A file that is not ours, or is from another
 * version, is treated as absent rather than reinterpreted: a wrong vendor name
 * is worse than none, because nothing about it looks wrong. */
static bool read_hdr(FILE *f, vdb_hdr_t *h, uint16_t want_kind)
{
    if (fread(h, sizeof *h, 1, f) != 1) {
        return false;
    }
    if (h->magic != VDB_MAGIC || h->version != VDB_VERSION) {
        return false;
    }
    if (h->kind != want_kind || h->count == 0) {
        return false;
    }
    return true;
}

static bool probe(const char *path, uint16_t kind)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    vdb_hdr_t h;
    bool ok = read_hdr(f, &h, kind);
    fclose(f);
    return ok;
}

void vendor_db_init(void)
{
    cache_clear();
    s_have_oui = probe(s_oui_path, 0);
    s_have_company = probe(s_company_path, 1);
}

bool vendor_db_available(void)
{
    return s_have_oui || s_have_company;
}

/* The file half, which is what the cache exists to avoid repeating. Writes at
 * most VDB_NAME_MAX-1 characters into `name`, so what is cached does not depend
 * on how small a buffer the first caller happened to bring. */
static bool lookup_file(const char *path, uint16_t kind, uint32_t key, char *name)
{
    name[0] = '\0';

    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    vdb_hdr_t h;
    if (!read_hdr(f, &h, kind)) {
        fclose(f);
        return NULL;
    }

    /* Binary search the index in place. log2(35000) is 16 seeks — a handful of
     * reads against a table that would otherwise be a megabyte of RAM. */
    uint32_t lo = 0;
    uint32_t hi = h.count;
    uint32_t found = 0;
    bool hit = false;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        vdb_rec_t r;
        if (fseek(f, (long)sizeof h + (long)mid * (long)sizeof r, SEEK_SET) != 0) {
            break;
        }
        if (fread(&r, sizeof r, 1, f) != 1) {
            break;
        }
        if (r.key == key) {
            found = r.name_off;
            hit = true;
            break;
        }
        if (r.key < key) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (!hit) {
        fclose(f);
        return false;
    }

    if (fseek(f, (long)h.names_off + (long)found, SEEK_SET) != 0) {
        fclose(f);
        return false;
    }
    /* Read a bufferful and let the blob's own NUL end the string. Reading past
     * this entry is deliberate and harmless — the alternative is a byte-at-a-
     * time loop for a name that is never more than a few dozen characters. The
     * final terminator is ours, for the case where the file ends mid-name. */
    size_t n = fread(name, 1, VDB_NAME_MAX - 1, f);
    name[n] = '\0';
    fclose(f);
    return name[0] != '\0';
}

static const char *lookup(const char *path, uint16_t kind, uint32_t key, char *out, size_t cap)
{
    if (!out || cap == 0) {
        return NULL;
    }
    out[0] = '\0';

    vdb_cache_t *c = cache_find(kind, key);
    if (!c) {
        char name[VDB_NAME_MAX];
        const bool hit = lookup_file(path, kind, key, name);
        c = cache_slot(kind, key);
        c->hit = hit;
        if (hit) {
            memcpy(c->name, name, sizeof c->name);
            c->name[VDB_NAME_MAX - 1] = '\0';
        }
    }
    if (!c->hit) {
        return NULL;
    }

    /* Truncated to what this caller can hold, not to what the last one could. */
    size_t n = strlen(c->name);
    if (n > cap - 1) {
        n = cap - 1;
    }
    memcpy(out, c->name, n);
    out[n] = '\0';
    return out[0] ? out : NULL;
}

const char *vendor_db_oui(const uint8_t addr[6], char *out, size_t cap)
{
    if (!s_have_oui || !addr) {
        if (out && cap) {
            out[0] = '\0';
        }
        return NULL;
    }
    uint32_t oui = ((uint32_t)addr[0] << 16) | ((uint32_t)addr[1] << 8) | addr[2];
    return lookup(s_oui_path, 0, oui, out, cap);
}

const char *vendor_db_company(uint16_t id, char *out, size_t cap)
{
    if (!s_have_company) {
        if (out && cap) {
            out[0] = '\0';
        }
        return NULL;
    }
    return lookup(s_company_path, 1, id, out, cap);
}
