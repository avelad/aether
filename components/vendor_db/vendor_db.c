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

static const char *s_oui_path     = VENDOR_DB_OUI_PATH;
static const char *s_company_path = VENDOR_DB_COMPANY_PATH;
static bool s_have_oui, s_have_company;

void vendor_db_set_paths(const char *oui, const char *company)
{
    s_oui_path     = oui     ? oui     : VENDOR_DB_OUI_PATH;
    s_company_path = company ? company : VENDOR_DB_COMPANY_PATH;
    s_have_oui = s_have_company = false;
}

/* Read and validate the header. A file that is not ours, or is from another
 * version, is treated as absent rather than reinterpreted: a wrong vendor name
 * is worse than none, because nothing about it looks wrong. */
static bool read_hdr(FILE *f, vdb_hdr_t *h, uint16_t want_kind)
{
    if (fread(h, sizeof *h, 1, f) != 1) return false;
    if (h->magic != VDB_MAGIC || h->version != VDB_VERSION) return false;
    if (h->kind != want_kind || h->count == 0) return false;
    return true;
}

static bool probe(const char *path, uint16_t kind)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    vdb_hdr_t h;
    bool ok = read_hdr(f, &h, kind);
    fclose(f);
    return ok;
}

void vendor_db_init(void)
{
    s_have_oui     = probe(s_oui_path, 0);
    s_have_company = probe(s_company_path, 1);
}

bool vendor_db_available(void) { return s_have_oui || s_have_company; }

static const char *lookup(const char *path, uint16_t kind, uint32_t key,
                          char *out, size_t cap)
{
    if (!out || cap == 0) return NULL;
    out[0] = '\0';

    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    vdb_hdr_t h;
    if (!read_hdr(f, &h, kind)) { fclose(f); return NULL; }

    /* Binary search the index in place. log2(35000) is 16 seeks — a handful of
     * reads against a table that would otherwise be a megabyte of RAM. */
    uint32_t lo = 0, hi = h.count;
    uint32_t found = 0;
    bool hit = false;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        vdb_rec_t r;
        if (fseek(f, (long)(sizeof h + (size_t)mid * sizeof r), SEEK_SET) != 0) break;
        if (fread(&r, sizeof r, 1, f) != 1) break;
        if (r.key == key) { found = r.name_off; hit = true; break; }
        if (r.key < key) lo = mid + 1;
        else             hi = mid;
    }
    if (!hit) { fclose(f); return NULL; }

    if (fseek(f, (long)(h.names_off + found), SEEK_SET) != 0) { fclose(f); return NULL; }
    /* Read a bufferful and let the blob's own NUL end the string. Reading past
     * this entry is deliberate and harmless — the alternative is a byte-at-a-
     * time loop for a name that is never more than a few dozen characters. The
     * final terminator is ours, for the case where the file ends mid-name. */
    size_t n = fread(out, 1, cap - 1, f);
    out[n] = '\0';
    fclose(f);
    return out[0] ? out : NULL;
}

const char *vendor_db_oui(const uint8_t addr[6], char *out, size_t cap)
{
    if (!s_have_oui || !addr) { if (out && cap) out[0] = '\0'; return NULL; }
    uint32_t oui = ((uint32_t)addr[0] << 16) | ((uint32_t)addr[1] << 8) | addr[2];
    return lookup(s_oui_path, 0, oui, out, cap);
}

const char *vendor_db_company(uint16_t id, char *out, size_t cap)
{
    if (!s_have_company) { if (out && cap) out[0] = '\0'; return NULL; }
    return lookup(s_company_path, 1, id, out, cap);
}
