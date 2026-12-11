/* The .aeapp reader (aeapp.h). Signature checks are in aeapp_sig.cpp. */
#include "aeapp.h"

#include <stdlib.h>
#include <string.h>

static const char MAGIC[6] = {'A', 'E', 'A', 'P', 'P', 0x1A};
static const char SIG_MAGIC[6] = {'A', 'E', 'S', 'I', 'G', 0x1A};

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool read_at(FILE *f, uint32_t off, void *buf, size_t len)
{
    return fseek(f, (long)off, SEEK_SET) == 0 && fread(buf, 1, len, f) == len;
}

bool aeapp_name_ok(const char *name)
{
    const size_t n = strlen(name);
    if (n == 0 || n > AEAPP_NAME_MAX || name[0] == '.') {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        const char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

typedef enum { WALK_NEXT, WALK_STOP, WALK_FAIL } walk_t;

/* Calls `fn` for each entry in order until it says stop or fail. False when
 * the package is malformed or `fn` failed. */
static bool walk(const aeapp_t *pkg, walk_t (*fn)(const aeapp_entry_t *, void *), void *user)
{
    uint32_t off = AEAPP_HEADER;
    for (uint32_t i = 0; i < pkg->count; i++) {
        uint8_t len[2];
        aeapp_entry_t e;
        if (off > pkg->content_end || pkg->content_end - off < 2 || !read_at(pkg->f, off, len, 2)) {
            return false;
        }
        const uint16_t n = le16(len);
        off += 2;
        if (n == 0 || n > AEAPP_NAME_MAX || pkg->content_end - off < (uint32_t)n + 4 ||
            !read_at(pkg->f, off, e.name, n)) {
            return false;
        }
        e.name[n] = '\0';
        uint8_t size[4];
        if (strlen(e.name) != n || !aeapp_name_ok(e.name) || !read_at(pkg->f, off + n, size, 4)) {
            return false;
        }
        off += (uint32_t)n + 4;
        e.offset = off;
        e.size = le32(size);
        if (pkg->content_end - off < e.size) {
            return false;
        }
        off += e.size;
        const walk_t w = fn ? fn(&e, user) : WALK_NEXT;
        if (w == WALK_FAIL) {
            return false;
        }
        if (w == WALK_STOP) {
            return true;
        }
    }
    return off == pkg->content_end;
}

typedef struct {
    const char *name;
    aeapp_entry_t *out;
    bool found;
} find_t;

static walk_t find_one(const aeapp_entry_t *e, void *user)
{
    find_t *f = user;
    if (strcmp(e->name, f->name) == 0) {
        *f->out = *e;
        f->found = true;
        return WALK_STOP;
    }
    return WALK_NEXT;
}

typedef struct {
    const aeapp_t *pkg;
    const char *name;
    unsigned count;
} names_t;

static walk_t count_name(const aeapp_entry_t *e, void *user)
{
    names_t *n = user;
    n->count += strcmp(e->name, n->name) == 0;
    return WALK_NEXT;
}

/* Each name once: quadratic, over the handful of entries a package has. */
static walk_t unique_name(const aeapp_entry_t *e, void *user)
{
    names_t n = {.pkg = user, .name = e->name};
    return walk(n.pkg, count_name, &n) && n.count == 1 ? WALK_NEXT : WALK_FAIL;
}

aeapp_err_t aeapp_open(aeapp_t *pkg, FILE *f)
{
    memset(pkg, 0, sizeof *pkg);
    pkg->f = f;
    uint8_t h[AEAPP_HEADER];
    if (fseek(f, 0, SEEK_END) != 0) {
        return AEAPP_E_IO;
    }
    const long size = ftell(f);
    if (size < 0) {
        return AEAPP_E_IO;
    }
    if (size < AEAPP_HEADER + AEAPP_TRAILER || (unsigned long)size > 0xFFFFFFFFul) {
        return AEAPP_E_FORMAT;
    }
    if (!read_at(f, 0, h, sizeof h)) {
        return AEAPP_E_IO;
    }
    if (memcmp(h, MAGIC, sizeof MAGIC) != 0 || le16(h + 6) != AEAPP_FORMAT || le32(h + 12) != 0) {
        return AEAPP_E_FORMAT;
    }
    pkg->count = le32(h + 8);
    pkg->content_end = (uint32_t)size - AEAPP_TRAILER;
    uint8_t t[AEAPP_TRAILER];
    if (!read_at(f, pkg->content_end, t, sizeof t)) {
        return AEAPP_E_IO;
    }
    if (memcmp(t, SIG_MAGIC, sizeof SIG_MAGIC) != 0 || le16(t + 6) != AEAPP_FORMAT) {
        return AEAPP_E_FORMAT;
    }
    memcpy(pkg->key, t + 8, AEAPP_KEY);
    memcpy(pkg->sig, t + 8 + AEAPP_KEY, AEAPP_SIG);
    if (!walk(pkg, NULL, NULL) || !walk(pkg, unique_name, (void *)pkg)) {
        return AEAPP_E_FORMAT;
    }
    return AEAPP_OK;
}

bool aeapp_find(const aeapp_t *pkg, const char *name, aeapp_entry_t *out)
{
    find_t f = {.name = name, .out = out};
    return walk(pkg, find_one, &f) && f.found;
}

char *aeapp_read(const aeapp_t *pkg, const aeapp_entry_t *entry, uint32_t max)
{
    if (entry->size > max) {
        return NULL;
    }
    char *buf = malloc((size_t)entry->size + 1);
    if (buf && !read_at(pkg->f, entry->offset, buf, entry->size)) {
        free(buf);
        return NULL;
    }
    if (buf) {
        buf[entry->size] = '\0';
    }
    return buf;
}
