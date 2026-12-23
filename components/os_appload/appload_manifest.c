/*
 * manifest.json: what Home needs to show an app without loading it.
 *
 *     {
 *       "id": "walkie",                       lower-case [a-z0-9_-], 1-31 chars
 *       "version": "1.2.0",
 *       "api": "1.0",                         the SDK it was built against
 *       "name": {"en": "Walkie", "es": "Walkie"},     or one plain string
 *       "description": {"en": "PMR446 hand-held"},     optional, same shapes
 *       "color": "#2f9e44",                   optional tile accent
 *       "category": "radio",                  the store's shelf (sdk/categories.txt);
 *                                             the store's, not read here
 *       "requires": ["walkie", "audio"],      optional os_caps names, all needed
 *       "uses": ["gps"]                       optional, what it does more with:
 *                                             it opens without them (API 1.5)
 *     }
 *
 * Keys this firmware does not know are skipped, so a newer manifest still
 * loads. A small reader of its own rather than a JSON library: the format is
 * this one object, and the parser is pure so host tests can run it.
 */
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "appload_private.h"

typedef struct {
    const char *p;
    char *err;
    size_t cap;
    bool failed;
    const char *why; /* the first failure, whether or not the caller wants it */
} rd_t;

static const char *const LANG_CODES[OS_LANG_COUNT] = {"en", "es", "fr", "de", "it", "pt"};

static bool fail(rd_t *r, const char *what)
{
    if (!r->failed) {
        if (r->err && r->cap) {
            snprintf(r->err, r->cap, "%s", what);
        }
        r->why = what;
        r->failed = true;
    }
    return false;
}

static void ws(rd_t *r)
{
    while (*r->p == ' ' || *r->p == '\t' || *r->p == '\n' || *r->p == '\r') {
        r->p++;
    }
}

static bool eat(rd_t *r, char c)
{
    ws(r);
    if (*r->p != c) {
        return false;
    }
    r->p++;
    return true;
}

static int hex4(const char *s)
{
    int v = 0;
    for (int i = 0; i < 4; i++) {
        const int c = (unsigned char)s[i];
        if (!isxdigit(c)) {
            return -1;
        }
        v = v * 16 + (isdigit(c) ? c - '0' : (tolower(c) - 'a' + 10));
    }
    return v;
}

/* Puts one code point as UTF-8; false when it does not fit. */
static bool put_utf8(char *out, size_t cap, size_t *n, unsigned cp)
{
    char b[4];
    size_t k = 0;
    if (cp < 0x80) {
        b[k++] = (char)cp;
    } else if (cp < 0x800) {
        b[k++] = (char)(0xC0 | (cp >> 6));
        b[k++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        b[k++] = (char)(0xE0 | (cp >> 12));
        b[k++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[k++] = (char)(0x80 | (cp & 0x3F));
    } else {
        b[k++] = (char)(0xF0 | (cp >> 18));
        b[k++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        b[k++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[k++] = (char)(0x80 | (cp & 0x3F));
    }
    if (out) {
        if (*n + k >= cap) {
            return false;
        }
        memcpy(out + *n, b, k);
    }
    *n += k;
    return true;
}

/* Reads a string into `out` (NULL skips it). Too long for `cap` fails. */
static bool string(rd_t *r, char *out, size_t cap)
{
    ws(r);
    if (*r->p != '"') {
        return fail(r, "expected a string");
    }
    r->p++;
    size_t n = 0;
    while (*r->p != '"') {
        unsigned cp = (unsigned char)*r->p;
        if (cp == 0 || cp < 0x20) {
            return fail(r, "unterminated string");
        }
        r->p++;
        if (cp == '\\') {
            const char e = *r->p++;
            switch (e) {
            case '"': case '\\': case '/': cp = (unsigned char)e; break;
            case 'b': cp = '\b'; break;
            case 'f': cp = '\f'; break;
            case 'n': cp = '\n'; break;
            case 'r': cp = '\r'; break;
            case 't': cp = '\t'; break;
            case 'u': {
                const int hi = hex4(r->p);
                if (hi < 0) {
                    return fail(r, "bad \\u escape");
                }
                r->p += 4;
                cp = (unsigned)hi;
                if (cp >= 0xD800 && cp < 0xDC00 && r->p[0] == '\\' && r->p[1] == 'u') {
                    const int lo = hex4(r->p + 2);
                    if (lo >= 0xDC00 && lo < 0xE000) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + ((unsigned)lo - 0xDC00);
                        r->p += 6;
                    }
                }
                if (cp >= 0xD800 && cp < 0xE000) {
                    return fail(r, "lone surrogate");
                }
                break;
            }
            default:
                return fail(r, "bad escape");
            }
            if (!put_utf8(out, cap, &n, cp)) {
                return fail(r, "string too long");
            }
            continue;
        }
        if (out) {
            if (n + 1 >= cap) {
                return fail(r, "string too long");
            }
            out[n] = (char)cp;
        }
        n++;
    }
    r->p++;
    if (out) {
        out[n] = '\0';
    }
    return true;
}

static bool value_skip(rd_t *r, int depth);

static bool container_skip(rd_t *r, char close, bool keyed, int depth)
{
    if (eat(r, close)) {
        return true;
    }
    do {
        if (keyed && (!string(r, NULL, 0) || !eat(r, ':'))) {
            return fail(r, "expected key");
        }
        if (!value_skip(r, depth + 1)) {
            return false;
        }
    } while (eat(r, ','));
    return eat(r, close) || fail(r, "unterminated container");
}

static bool value_skip(rd_t *r, int depth)
{
    if (depth > 16) {
        return fail(r, "nested too deep");
    }
    ws(r);
    const char c = *r->p;
    if (c == '"') {
        return string(r, NULL, 0);
    }
    if (c == '{') {
        r->p++;
        return container_skip(r, '}', true, depth);
    }
    if (c == '[') {
        r->p++;
        return container_skip(r, ']', false, depth);
    }
    const char *start = r->p;
    while (*r->p && (isalnum((unsigned char)*r->p) || strchr("+-.", *r->p))) {
        r->p++;
    }
    return r->p != start || fail(r, "bad value");
}

/* "name"/"description": one string (every language) or {"en": ..., ...}. */
static bool localized(rd_t *r, size_t cap, char *base)
{
    ws(r);
    if (*r->p == '"') {
        return string(r, base, cap);
    }
    if (!eat(r, '{')) {
        return fail(r, "expected a string or an object of languages");
    }
    if (eat(r, '}')) {
        return true;
    }
    do {
        char code[8];
        if (!string(r, code, sizeof code) || !eat(r, ':')) {
            return fail(r, "bad language key");
        }
        int lang = -1;
        for (int i = 0; i < OS_LANG_COUNT; i++) {
            if (strcmp(code, LANG_CODES[i]) == 0) {
                lang = i;
            }
        }
        if (!(lang >= 0 ? string(r, base + (size_t)lang * cap, cap) : value_skip(r, 1))) {
            return false;
        }
    } while (eat(r, ','));
    return eat(r, '}') || fail(r, "unterminated language object");
}

static bool id_ok(const char *id)
{
    if (!id[0]) {
        return false;
    }
    for (const char *s = id; *s; s++) {
        if (!(islower((unsigned char)*s) || isdigit((unsigned char)*s) || *s == '_' || *s == '-')) {
            return false;
        }
    }
    return true;
}

/* A member's key. An unknown key longer than any we know is skipped whole
 * and comes back as "". */
static bool member_key(rd_t *r, char *key, size_t cap)
{
    if (string(r, key, cap)) {
        return true;
    }
    if (!r->failed || strcmp(r->why, "string too long") != 0) {
        return false;
    }
    r->failed = false;
    while (*r->p && *r->p != '"') {
        r->p++;
    }
    if (*r->p) {
        r->p++;
    }
    key[0] = '\0';
    return true;
}

static bool member_api(rd_t *r, appload_manifest_t *m)
{
    char v[12];
    unsigned maj = 0;
    unsigned min = 0;
    char tail = 0;
    if (!string(r, v, sizeof v) || sscanf(v, "%u.%u%c", &maj, &min, &tail) != 2 || maj >= 0x8000 ||
        min >= 0x10000) {
        return fail(r, "api must be \"major.minor\"");
    }
    m->api = (maj << 16) | min;
    return true;
}

static bool member_color(rd_t *r, appload_manifest_t *m)
{
    char v[10];
    unsigned rgb = 0;
    char tail = 0;
    if (!string(r, v, sizeof v) || v[0] != '#' || strlen(v) != 7 || sscanf(v + 1, "%6x%c", &rgb, &tail) != 1) {
        return fail(r, "color must be \"#rrggbb\"");
    }
    m->color = rgb;
    return true;
}

/* A list of capability names: requires or uses. */
static bool member_caps(rd_t *r, char (*caps)[sizeof((appload_manifest_t *)0)->requires[0]], int *count)
{
    if (!eat(r, '[')) {
        return fail(r, "requires and uses must be lists");
    }
    if (eat(r, ']')) {
        return true;
    }
    do {
        if (*count >= APPLOAD_CAPS_MAX) {
            return fail(r, "too many capabilities");
        }
        if (!string(r, caps[*count], sizeof caps[0])) {
            return false;
        }
        (*count)++;
    } while (eat(r, ','));
    return eat(r, ']') || fail(r, "unterminated list");
}

static bool member(rd_t *r, appload_manifest_t *m, bool *have_api)
{
    char key[24];
    if (!member_key(r, key, sizeof key)) {
        return false;
    }
    if (!eat(r, ':')) {
        return fail(r, "expected ':'");
    }
    if (strcmp(key, "id") == 0) {
        return string(r, m->id, sizeof m->id);
    }
    if (strcmp(key, "version") == 0) {
        return string(r, m->version, sizeof m->version);
    }
    if (strcmp(key, "api") == 0) {
        *have_api = true;
        return member_api(r, m);
    }
    if (strcmp(key, "name") == 0) {
        return localized(r, APPLOAD_NAME_MAX, m->name[0]);
    }
    if (strcmp(key, "description") == 0) {
        return localized(r, APPLOAD_DESC_MAX, m->desc[0]);
    }
    if (strcmp(key, "color") == 0) {
        return member_color(r, m);
    }
    if (strcmp(key, "requires") == 0) {
        return member_caps(r, m->requires, &m->requires_count);
    }
    if (strcmp(key, "uses") == 0) {
        return member_caps(r, m->uses, &m->uses_count);
    }
    return value_skip(r, 1);
}

bool appload_manifest_parse(const char *json, appload_manifest_t *m, char *err, size_t cap)
{
    rd_t r = {.p = json, .err = err, .cap = cap};
    memset(m, 0, sizeof *m);
    if (err && cap) {
        err[0] = '\0';
    }
    bool have_api = false;
    if (!eat(&r, '{')) {
        return fail(&r, "not a JSON object");
    }
    if (!eat(&r, '}')) {
        do {
            if (!member(&r, m, &have_api)) {
                return fail(&r, "bad value");
            }
        } while (eat(&r, ','));
        if (!eat(&r, '}')) {
            return fail(&r, "expected '}'");
        }
    }
    ws(&r);
    if (*r.p) {
        return fail(&r, "text after the object");
    }
    if (!id_ok(m->id)) {
        return fail(&r, "id must be lower-case letters, digits, '_' or '-'");
    }
    if (!have_api) {
        return fail(&r, "no api");
    }
    if (!m->name[OS_LANG_EN][0]) {
        /* One string fills English only; it then stands for every language. */
        return fail(&r, "no English name");
    }
    return true;
}
