/*
 * store_catalog -- see store_catalog.h.
 */
#include "store_catalog.h"

#include <stdlib.h>
#include <string.h>

static const char *const LANGS[STORE_CAT_LANGS] = {"en", "es", "fr", "de", "it", "pt"};

enum {
    HAVE_VERSION = 1 << 0,
    HAVE_API = 1 << 1,
    HAVE_FILE = 1 << 2,
    HAVE_SIZE = 1 << 3,
    HAVE_SHA = 1 << 4,
    HAVE_ALL = (1 << 5) - 1,
    HAVE_ICON = 1 << 5,
    HAVE_ICON_SIZE = 1 << 6,
    HAVE_ICON_SHA = 1 << 7,
    HAVE_ICON_ALL = HAVE_ICON | HAVE_ICON_SIZE | HAVE_ICON_SHA,
    BAD = 1 << 8, /* a value that does not read: not this app */
};

/* [p, e) into `out` of `cap` bytes; false when it does not fit. */
static bool take(const char *p, const char *e, char *out, size_t cap)
{
    const size_t n = (size_t)(e - p);
    if (n >= cap) {
        return false;
    }
    memcpy(out, p, n);
    out[n] = '\0';
    return true;
}

/* A string that fits, cut at a UTF-8 boundary when it does not: a name or a
 * description is shown, not matched, so a long one is shortened rather than
 * refused. */
static void take_cut(const char *p, const char *e, char *out, size_t cap)
{
    size_t n = (size_t)(e - p);
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)p[n] & 0xc0) == 0x80) {
            n--;
        }
    }
    memcpy(out, p, n);
    out[n] = '\0';
}

static bool is(const char *p, const char *e, const char *word)
{
    const size_t n = strlen(word);
    return (size_t)(e - p) == n && memcmp(p, word, n) == 0;
}

static bool number(const char *p, const char *e, uint32_t *out)
{
    if (p == e || e - p > 10) {
        return false;
    }
    uint64_t v = 0;
    for (; p < e; p++) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        v = v * 10 + (uint64_t)(*p - '0');
    }
    if (v > UINT32_MAX) {
        return false;
    }
    *out = (uint32_t)v;
    return true;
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

static bool sha(const char *p, const char *e, uint8_t out[32])
{
    if (e - p != 64) {
        return false;
    }
    for (int i = 0; i < 32; i++) {
        const int hi = hexval(p[2 * i]);
        const int lo = hexval(p[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = (uint8_t)(hi << 4 | lo);
    }
    return true;
}

/* "<major>.<minor>" */
static bool api(const char *p, const char *e, uint32_t *out)
{
    const char *dot = memchr(p, '.', (size_t)(e - p));
    uint32_t major = 0;
    uint32_t minor = 0;
    if (!dot || !number(p, dot, &major) || !number(dot + 1, e, &minor) || major > 0xffff || minor > 0xffff) {
        return false;
    }
    *out = major << 16 | minor;
    return true;
}

/* "#rrggbb" */
static bool colour(const char *p, const char *e, uint32_t *out)
{
    if (e - p != 7 || *p != '#') {
        return false;
    }
    uint32_t v = 0;
    for (const char *q = p + 1; q < e; q++) {
        const int h = hexval(*q);
        if (h < 0) {
            return false;
        }
        v = v << 4 | (uint32_t)h;
    }
    *out = v;
    return true;
}

/* A comma-separated list into `out`, at most `max` words. */
static int words(const char *p, const char *e, char (*out)[STORE_CAT_WORD], int max)
{
    int n = 0;
    while (p < e && n < max) {
        const char *c = memchr(p, ',', (size_t)(e - p));
        const char *end = c ? c : e;
        if (end > p && take(p, end, out[n], STORE_CAT_WORD)) {
            n++;
        }
        p = c ? c + 1 : e;
    }
    return n;
}

static bool id_ok(const char *p, const char *e)
{
    if (p == e || e - p >= STORE_CAT_ID) {
        return false;
    }
    for (; p < e; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-')) {
            return false;
        }
    }
    return true;
}

static int lang_of(const char *p, const char *e)
{
    for (int i = 0; i < STORE_CAT_LANGS; i++) {
        if (is(p, e, LANGS[i])) {
            return i;
        }
    }
    return -1;
}

/* The app with id [p, e), appended when it is new; NULL past the cap. */
static store_cat_app_t *app_for(store_cat_t *cat, const char *p, const char *e)
{
    for (int i = 0; i < cat->count; i++) {
        if (is(p, e, cat->apps[i].id)) {
            return &cat->apps[i];
        }
    }
    if (cat->count >= cat->cap) {
        return NULL;
    }
    store_cat_app_t *a = &cat->apps[cat->count++];
    memset(a, 0, sizeof *a);
    take(p, e, a->id, sizeof a->id);
    return a;
}

/* One "<key>=<value>" of an app: false on a value that does not read. */
static bool app_key(store_cat_app_t *a, const char *k, const char *ke, const char *v, const char *ve)
{
    const char *dot = memchr(k, '.', (size_t)(ke - k));
    const char *base_end = dot ? dot : ke;
    if (dot && (is(k, base_end, "name") || is(k, base_end, "desc"))) {
        const int lang = lang_of(dot + 1, ke);
        if (lang < 0) {
            return true; /* a language this firmware does not show */
        }
        if (is(k, base_end, "name")) {
            take_cut(v, ve, a->name[lang], sizeof a->name[lang]);
        } else {
            take_cut(v, ve, a->desc[lang], sizeof a->desc[lang]);
        }
        return true;
    }
    if (dot) {
        return true;
    }
    if (is(k, ke, "version")) {
        a->have |= HAVE_VERSION;
        return take(v, ve, a->version, sizeof a->version);
    }
    if (is(k, ke, "api")) {
        a->have |= HAVE_API;
        return api(v, ve, &a->api);
    }
    if (is(k, ke, "name")) {
        take_cut(v, ve, a->name[0], sizeof a->name[0]);
        return true;
    }
    if (is(k, ke, "desc")) {
        take_cut(v, ve, a->desc[0], sizeof a->desc[0]);
        return true;
    }
    if (is(k, ke, "color")) {
        return colour(v, ve, &a->color);
    }
    if (is(k, ke, "category")) {
        return take(v, ve, a->category, sizeof a->category);
    }
    if (is(k, ke, "requires")) {
        a->requires_count = words(v, ve, a->requires, STORE_CAT_REQS);
        return true;
    }
    if (is(k, ke, "uses")) {
        a->uses_count = words(v, ve, a->uses, STORE_CAT_REQS);
        return true;
    }
    if (is(k, ke, "file")) {
        a->have |= HAVE_FILE;
        return take(v, ve, a->file, sizeof a->file);
    }
    if (is(k, ke, "size")) {
        a->have |= HAVE_SIZE;
        return number(v, ve, &a->size);
    }
    if (is(k, ke, "sha256")) {
        a->have |= HAVE_SHA;
        return sha(v, ve, a->sha256);
    }
    if (is(k, ke, "icon")) {
        a->have |= HAVE_ICON;
        return take(v, ve, a->icon, sizeof a->icon);
    }
    if (is(k, ke, "icon_size")) {
        a->have |= HAVE_ICON_SIZE;
        return number(v, ve, &a->icon_size);
    }
    if (is(k, ke, "icon_sha256")) {
        a->have |= HAVE_ICON_SHA;
        return sha(v, ve, a->icon_sha256);
    }
    return true;
}

static bool space(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

/* One "<key>=<value>" line after the format line. */
static void line(store_cat_t *cat, const char *k, const char *ke, const char *v, const char *ve)
{
    if (is(k, ke, "categories")) {
        cat->shelf_count = words(v, ve, cat->shelves, STORE_CAT_SHELVES);
        return;
    }
    const char *dot = memchr(k, '.', (size_t)(ke - k));
    if (!dot || !id_ok(k, dot)) {
        return;
    }
    store_cat_app_t *a = app_for(cat, k, dot);
    if (a && !app_key(a, dot + 1, ke, v, ve)) {
        a->have |= BAD;
    }
}

/* Keeps the apps that can be installed; an icon is all or nothing. */
static void keep_complete(store_cat_t *cat)
{
    int kept = 0;
    for (int i = 0; i < cat->count; i++) {
        store_cat_app_t *a = &cat->apps[i];
        if ((a->have & HAVE_ALL) != HAVE_ALL || (a->have & BAD) || !a->version[0]) {
            continue;
        }
        if ((a->have & HAVE_ICON_ALL) != HAVE_ICON_ALL) {
            a->icon[0] = '\0';
            a->icon_size = 0;
        }
        if (kept != i) {
            cat->apps[kept] = *a;
        }
        kept++;
    }
    cat->count = kept;
}

store_cat_err_t store_cat_parse(const char *text, size_t len, store_cat_t *cat)
{
    cat->count = 0;
    cat->shelf_count = 0;
    bool format = false;
    const char *p = text;
    const char *end = text + len;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *le = nl ? nl : end;
        const char *next = nl ? nl + 1 : end;
        while (p < le && space(*p)) {
            p++;
        }
        while (le > p && space(le[-1])) {
            le--;
        }
        if (p == le || *p == '#') {
            p = next;
            continue;
        }
        const char *eq = memchr(p, '=', (size_t)(le - p));
        if (!eq || eq == p) {
            return STORE_CAT_E_FORMAT;
        }
        if (format) {
            line(cat, p, eq, eq + 1, le);
        } else {
            /* The first line says which format the rest is in. */
            uint32_t f = 0;
            if (!is(p, eq, "format") || !number(eq + 1, le, &f)) {
                return STORE_CAT_E_FORMAT;
            }
            if (f > STORE_CAT_FORMAT) {
                return STORE_CAT_E_NEWER;
            }
            format = true;
        }
        p = next;
    }
    if (!format) {
        return STORE_CAT_E_FORMAT;
    }
    keep_complete(cat);
    return STORE_CAT_OK;
}

/* Entry `lang` of the strings `stride` bytes apart, else the first given. */
static const char *pick(const char *base, size_t stride, int lang)
{
    if (lang >= 0 && lang < STORE_CAT_LANGS && base[(size_t)lang * stride]) {
        return base + (size_t)lang * stride;
    }
    for (int i = 0; i < STORE_CAT_LANGS; i++) {
        if (base[(size_t)i * stride]) {
            return base + (size_t)i * stride;
        }
    }
    return "";
}

const char *store_cat_name(const store_cat_app_t *app, int lang)
{
    return pick(app->name[0], sizeof app->name[0], lang);
}

const char *store_cat_desc(const store_cat_app_t *app, int lang)
{
    return pick(app->desc[0], sizeof app->desc[0], lang);
}

/* The next of a version's first three numbers; a part that is not all
 * digits counts as 0, as Number() makes it NaN and `|| 0` zero. */
static uint32_t part(const char **p)
{
    const char *s = *p;
    const char *e = s;
    while (*e && *e != '.' && *e != '+' && *e != '-') {
        e++;
    }
    uint32_t v = 0;
    if (!number(s, e, &v)) {
        v = 0;
    }
    *p = *e ? e + 1 : e;
    return v;
}

int store_cat_version_cmp(const char *a, const char *b)
{
    for (int i = 0; i < 3; i++) {
        const uint32_t x = part(&a);
        const uint32_t y = part(&b);
        if (x != y) {
            return x < y ? -1 : 1;
        }
    }
    return 0;
}
