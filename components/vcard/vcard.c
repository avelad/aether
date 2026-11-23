/*
 * Reading and writing vCard.
 *
 * The format is older than most of the things that emit it, and every exporter
 * disagrees with the others in some small way. What actually has to be handled,
 * all of it seen in the wild:
 *
 *   - Folding. A logical line continues on the next physical one when that
 *     starts with a space or a tab. The continuation loses exactly one
 *     whitespace character, not all of them.
 *   - QUOTED-PRINTABLE, which vCard 2.1 uses for every accent, and whose soft
 *     line break is a trailing `=` with the continuation NOT indented. So a
 *     card can fold two different ways in the same file and the rules differ.
 *   - BASE64, spelled `B` in 3.0 and `BASE64` in 2.1.
 *   - Bare parameters. 2.1 writes `TEL;CELL:...`; 3.0 writes `TEL;TYPE=CELL:`.
 *   - Group prefixes. iOS exports `item1.TEL:...` and puts the label in a
 *     matching `item1.X-ABLabel`.
 *   - Escapes inside values: \n \, \; \\ — and a `;` that is NOT escaped is a
 *     structural separator in N, ADR and ORG.
 *
 * Anything whose name we do not recognise is copied to `extra` as the complete
 * logical line and written back out untouched. That is the whole reason a round
 * trip does not lose somebody's birthday.
 */
#include "vcard.h"

#include "dirfmt.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

/* --- small helpers -------------------------------------------------------- */

static void copy_into(char *dst, size_t cap, const char *src, bool *trunc)
{
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        if (trunc) {
            *trunc = true;
        }
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static char up(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

/* Latin-1 letters folded to their base, so Álvarez files under A and a search
 * for "muller" finds Müller. Indexed by codepoint - 0xC0, which is exactly the
 * range a two-byte UTF-8 sequence starting 0xC3 covers. */
static const char FOLD[] = "AAAAAAACEEEEIIIIDNOOOOO*OUUUUYTSaaaaaaaceeeeiiiidnooooo*ouuuuyty";

/* An uppercase, unaccented copy, for sorting and for matching. */
static void fold_key(const char *s, char *out, size_t max)
{
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p && o + 1 < max; p++) {
        unsigned char c = *p;
        if (c == 0xC3 && p[1] >= 0x80 && p[1] <= 0xBF) {
            out[o++] = up(FOLD[p[1] - 0x80]);
            p++;
        } else if (c < 0x80) {
            out[o++] = up((char)c);
        }
        /* Anything else — CJK, emoji — is dropped from the KEY only; the stored
         * name keeps every byte. A key is for ordering, not for display. */
    }
    out[o] = '\0';
}

/* Search retains non-Latin UTF-8 bytes; sorting's key intentionally drops them. */
static void search_key(const char *s, char *out, size_t max, bool phone)
{
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p && o + 1 < max; p++) {
        unsigned char c = *p;
        if (phone && (c == ' ' || c == '-' || c == '(' || c == ')' || c == '.' || c == '+')) {
            continue;
        }
        if (c == 0xC3 && p[1] >= 0x80 && p[1] <= 0xBF) {
            out[o++] = up(FOLD[p[1] - 0x80]);
            p++;
        } else {
            out[o++] = c < 0x80 ? up((char)c) : (char)c;
        }
    }
    out[o] = '\0';
}

static bool search_contains(const char *value, const char *query, bool phone)
{
    char hay[VCARD_NAME_MAX * 2];
    char needle[VCARD_NAME_MAX * 2];
    search_key(value, hay, sizeof hay, phone);
    search_key(query, needle, sizeof needle, phone);
    return needle[0] && strstr(hay, needle) != NULL;
}

bool vcard_matches(const vcard_t *c, const char *query)
{
    if (!query || !query[0]) {
        return true;
    }
    char name[VCARD_NAME_MAX * 2];
    vcard_display_name(c, name, sizeof name);
    if (search_contains(name, query, false) || search_contains(c->org, query, false)) {
        return true;
    }
    for (int i = 0; i < c->ntel; i++) {
        if (search_contains(c->tel[i].value, query, true)) {
            return true;
        }
    }
    for (int i = 0; i < c->nemail; i++) {
        if (search_contains(c->email[i].value, query, false)) {
            return true;
        }
    }
    return false;
}

/* --- parsing -------------------------------------------------------------- */

/* The TYPE, however this exporter chose to spell it. 3.0 writes TYPE=CELL,
 * 2.1 writes a bare CELL, and both may list several. The first one that is a
 * recognisable place wins; anything else is ignored rather than shown, because
 * "PREF" is not a label a person wants to read. */
static void type_of(const char *params, char *out, size_t max)
{
    static const char *KNOWN[] = {"CELL", "MOBILE", "HOME", "WORK", "FAX", "MAIN", "OTHER", "IPHONE", NULL};
    out[0] = '\0';
    for (int i = 0; KNOWN[i]; i++) {
        if (dirfmt_ihas(params, KNOWN[i])) {
            copy_into(out, max, KNOWN[i], NULL);
            return;
        }
    }
}

static void add_field(vcard_field_t *arr, int *n, int cap, const char *params, const char *value, bool *trunc)
{
    if (*n >= cap) {
        if (trunc) {
            *trunc = true;
        }
        return;
    }
    if (!value[0]) {
        return;
    }
    type_of(params, arr[*n].label, VCARD_LABEL_MAX);
    copy_into(arr[*n].value, VCARD_VALUE_MAX, value, trunc);
    (*n)++;
}

static void keep_extra(vcard_t *c, const char *line)
{
    size_t n = strlen(line);
    if (c->extra_len + n + 1 > VCARD_EXTRA_MAX) {
        c->truncated = true;
        return;
    }
    memcpy(c->extra + c->extra_len, line, n + 1);
    c->extra_len += n + 1;
}

/* FN, only as a fallback. N is structured and FN is whatever the exporter
 * felt like, so N wins when both are present -- but a 4.0 card is allowed to
 * carry FN alone. */
static void fn_fallback(vcard_t *c, const char *value)
{
    if (c->given[0] || c->family[0]) {
        return;
    }
    char full[VCARD_NAME_MAX * 2];
    copy_into(full, sizeof full, value, NULL);
    dirfmt_unescape(full);
    char *sp = strrchr(full, ' ');
    if (sp) {
        *sp = '\0';
        copy_into(c->given, sizeof c->given, full, &c->truncated);
        copy_into(c->family, sizeof c->family, sp + 1, &c->truncated);
    } else {
        copy_into(c->given, sizeof c->given, full, &c->truncated);
    }
}
/* Every spelling in the wild: 3.0 writes 1984-03-12, 2.1 writes 19840312,
 * and 4.0 allows --0312 for a birthday with no year. Anything else is kept
 * as an unmodelled property instead of being half-understood. */
static bool bday_parse(vcard_t *c, const char *v)
{
    int y = 0;
    int m = 0;
    int d = 0;
    if (v[0] == '-' && v[1] == '-') {
        v += 2;
        if (sscanf(v, "%2d-%2d", &m, &d) != 2) {
            sscanf(v, "%2d%2d", &m, &d);
        }
    } else if (sscanf(v, "%4d-%2d-%2d", &y, &m, &d) != 3) {
        y = m = d = 0;
        sscanf(v, "%4d%2d%2d", &y, &m, &d);
    }
    /* Only when it actually read as a date. bday_set treats a zero month or
     * day as "clear it", which would swallow an unrecognised BDAY instead of
     * preserving it -- and preserving what we do not understand is the whole
     * point of `extra`. */
    return m && d && vcard_bday_set(c, y, m, d);
}
static void name_property(vcard_t *c, const char *value)
{
    /* Roomier than the field it lands in, on purpose: a component clipped to
     * the field's own size would arrive exactly full and copy_into would see
     * nothing to flag, so an overlong name would be shortened in silence. */
    char part[256];
    dirfmt_component(value, 0, part, sizeof part);
    copy_into(c->family, sizeof c->family, part, &c->truncated);
    dirfmt_component(value, 1, part, sizeof part);
    copy_into(c->given, sizeof c->given, part, &c->truncated);
}
/* A text property into its field, unescaped. False when the name is not
 * one of them. */
static bool text_property(vcard_t *c, const char *name, char *params, char *value)
{
    if (dirfmt_ieq(name, "ORG")) {
        char part[256];
        dirfmt_component(value, 0, part, sizeof part);
        copy_into(c->org, sizeof c->org, part, &c->truncated);
        return true;
    }
    const bool title = dirfmt_ieq(name, "TITLE") || dirfmt_ieq(name, "ROLE");
    const bool tel = dirfmt_ieq(name, "TEL");
    const bool email = dirfmt_ieq(name, "EMAIL");
    const bool note = dirfmt_ieq(name, "NOTE");
    if (!title && !tel && !email && !note) {
        return false;
    }
    dirfmt_unescape(value);
    if (title) {
        copy_into(c->title, sizeof c->title, value, &c->truncated);
    } else if (tel) {
        add_field(c->tel, &c->ntel, VCARD_TEL_MAX, params, value, &c->truncated);
    } else if (email) {
        add_field(c->email, &c->nemail, VCARD_EMAIL_MAX, params, value, &c->truncated);
    } else {
        copy_into(c->note, sizeof c->note, value, &c->truncated);
    }
    return true;
}
/* One property of an open card. False when it is not modelled, so the line
 * is kept verbatim. */
static bool card_property(vcard_t *c, char *work, int *photos)
{
    char *name;
    char *params;
    char *value;
    if (!dirfmt_split(work, &name, &params, &value)) {
        return true;
    }
    if (dirfmt_ihas(params, "QUOTED-PRINTABLE")) {
        dirfmt_decode_qp(value);
    } else if (dirfmt_ihas(params, "ENCODING=B") || dirfmt_ihas(params, "BASE64")) {
        dirfmt_decode_b64(value);
    }
    if (dirfmt_ieq(name, "VERSION") || dirfmt_ieq(name, "PRODID") || dirfmt_ieq(name, "REV") ||
        dirfmt_ieq(name, "UID") || dirfmt_ieq(name, "X-ABLABEL")) {
        /* Structural or per-exporter noise. Dropping it is not data loss:
         * VERSION is rewritten on export and the rest identify the tool that
         * made the file, not the person in it. */
        return true;
    }
    if (dirfmt_ieq(name, "PHOTO") || dirfmt_ieq(name, "LOGO")) {
        if (!c->had_photo && photos) {
            (*photos)++;
        }
        c->had_photo = true;
        return true;
    }
    if (dirfmt_ieq(name, "N")) {
        name_property(c, value);
        return true;
    }
    if (dirfmt_ieq(name, "FN")) {
        fn_fallback(c, value);
        return true;
    }
    if (text_property(c, name, params, value)) {
        return true;
    }
    return dirfmt_ieq(name, "BDAY") && bday_parse(c, value);
}
int vcard_parse(const char *text, size_t len, vcard_t *out, int max, int *photos)
{
    if (photos) {
        *photos = 0;
    }
    if (!text || !out || max <= 0) {
        return 0;
    }

    dirfmt_reader_t r;
    dirfmt_reader_init(&r, text, len);
    /* One logical line can be a whole photo before we know it is one, so this
     * is sized for a line rather than for a field. */
    static char line[4096];
    char work[4096];

    int n = 0;
    bool open = false;

    while (dirfmt_line(&r, line, sizeof line, NULL)) {
        if (dirfmt_ieq(line, "BEGIN:VCARD")) {
            if (n >= max) {
                break;
            }
            memset(&out[n], 0, sizeof(out[n]));
            open = true;
            continue;
        }
        if (!open) {
            continue;
        }
        if (dirfmt_ieq(line, "END:VCARD")) {
            /* A card with nothing to show is not a contact. */
            char disp[VCARD_NAME_MAX * 2];
            vcard_display_name(&out[n], disp, sizeof disp);
            if (disp[0]) {
                n++;
            }
            open = false;
            continue;
        }
        memcpy(work, line, strlen(line) + 1);
        if (!card_property(&out[n], work, photos)) {
            keep_extra(&out[n], line);
        }
    }
    return n;
}

/* --- display and comparison ----------------------------------------------- */

void vcard_display_name(const vcard_t *c, char *out, size_t max)
{
    if (!c || !out || !max) {
        return;
    }
    out[0] = '\0';
    if (c->given[0] && c->family[0]) {
        snprintf(out, max, "%s %s", c->given, c->family);
    } else if (c->given[0]) {
        snprintf(out, max, "%s", c->given);
    } else if (c->family[0]) {
        snprintf(out, max, "%s", c->family);
    } else if (c->org[0]) {
        snprintf(out, max, "%s", c->org);
    } else if (c->ntel > 0) {
        snprintf(out, max, "%s", c->tel[0].value);
    } else if (c->nemail > 0) {
        snprintf(out, max, "%s", c->email[0].value);
    }
}

/* Two numbers written by two exporters. Digits only, compared from the RIGHT:
 * +34 600 11 22 33 and 600112233 are one number, and requiring equal length
 * would call them two -- which is how the same person ends up in the book
 * twice after importing from a phone that stores the country code and one that
 * does not. Nine significant digits is a national number nearly everywhere;
 * fewer than seven is a short code and too weak to merge anyone on. */
static bool same_number(const char *p, const char *q)
{
    char a[VCARD_VALUE_MAX];
    char b[VCARD_VALUE_MAX];
    size_t x = 0;
    size_t y = 0;
    for (; *p && x + 1 < sizeof a; p++) {
        if (*p >= '0' && *p <= '9') {
            a[x++] = *p;
        }
    }
    for (; *q && y + 1 < sizeof b; q++) {
        if (*q >= '0' && *q <= '9') {
            b[y++] = *q;
        }
    }
    a[x] = b[y] = '\0';

    size_t n = x < y ? x : y;
    if (n < 7) {
        return false;
    }
    if (n > 9) {
        n = 9;
    }
    return strcmp(a + x - n, b + y - n) == 0;
}

bool vcard_same_person(const vcard_t *a, const vcard_t *b)
{
    if (!a || !b) {
        return false;
    }

    char na[VCARD_NAME_MAX * 2];
    char nb[VCARD_NAME_MAX * 2];
    vcard_display_name(a, na, sizeof na);
    vcard_display_name(b, nb, sizeof nb);
    if (!na[0] || !nb[0]) {
        return false;
    }

    char ka[VCARD_NAME_MAX * 2];
    char kb[VCARD_NAME_MAX * 2];
    fold_key(na, ka, sizeof ka);
    fold_key(nb, kb, sizeof kb);
    if (strcmp(ka, kb) != 0) {
        return false;
    }

    /* NOTHING TO TELL THEM APART IS ONE CARD. With no number and no address on
     * either side, two cards of one name cannot be told apart by anyone, and
     * this said "not the same" -- so re-importing the device's own export
     * added every name-only contact again (one of 131 on V1). The
     * relatives the rule below protects are told apart by what they can be
     * reached on; these have nothing to be told apart by. */
    if (a->ntel == 0 && a->nemail == 0 && b->ntel == 0 && b->nemail == 0) {
        return true;
    }

    /* And something they can be reached on in common. The name alone merges a
     * father and son who share it; a shared number alone merges a household. */
    for (int i = 0; i < a->ntel; i++) {
        for (int j = 0; j < b->ntel; j++) {
            if (same_number(a->tel[i].value, b->tel[j].value)) {
                return true;
            }
        }
    }
    for (int i = 0; i < a->nemail; i++) {
        for (int j = 0; j < b->nemail; j++) {
            char ea[VCARD_VALUE_MAX];
            char eb[VCARD_VALUE_MAX];
            fold_key(a->email[i].value, ea, sizeof ea);
            fold_key(b->email[j].value, eb, sizeof eb);
            if (ea[0] && strcmp(ea, eb) == 0) {
                return true;
            }
        }
    }
    return false;
}

int vcard_compare(const vcard_t *a, const vcard_t *b)
{
    char ka[VCARD_NAME_MAX * 2];
    char kb[VCARD_NAME_MAX * 2];
    char na[VCARD_NAME_MAX * 2];
    char nb[VCARD_NAME_MAX * 2];

    /* Family first, which is what a list of people is expected to sort by, and
     * the display name for anyone who has no family name to sort by. */
    if (a->family[0] || b->family[0]) {
        fold_key(a->family, ka, sizeof ka);
        fold_key(b->family, kb, sizeof kb);
        int d = strcmp(ka, kb);
        if (d) {
            return d;
        }
        fold_key(a->given, ka, sizeof ka);
        fold_key(b->given, kb, sizeof kb);
        return strcmp(ka, kb);
    }
    vcard_display_name(a, na, sizeof na);
    vcard_display_name(b, nb, sizeof nb);
    fold_key(na, ka, sizeof ka);
    fold_key(nb, kb, sizeof kb);
    return strcmp(ka, kb);
}

/* --- birthdays ------------------------------------------------------------ */

static bool date_ok(int y, int m, int d)
{
    static const int DAYS[13] = {0, 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12 || d < 1 || d > DAYS[m]) {
        return false;
    }
    /* February's 29th is allowed with no year on purpose: a birthday recorded
     * as --02-29 is a real thing a person has. With a year it has to be a leap
     * year, and the Gregorian rule is the Gregorian rule. */
    if (m == 2 && d == 29 && y) {
        bool leap = (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
        if (!leap) {
            return false;
        }
    }
    if (y && (y < 1000 || y > 9999)) {
        return false;
    }
    return true;
}

bool vcard_bday_set(vcard_t *c, int year, int month, int day)
{
    if (!c) {
        return false;
    }
    if (month == 0 || day == 0) {
        c->bday[0] = '\0';
        return true;
    }
    if (!date_ok(year, month, day)) {
        return false;
    }
    /* date_ok() has already bounded these, but that is a fact about another
     * function and the compiler cannot carry it here: it has to assume an int
     * needs eleven characters, and the field holds ten. The remainders change
     * nothing at run time and say the same thing in a form GCC can check. */
    const unsigned yr = (unsigned)year % 10000u;
    const unsigned mo = (unsigned)month % 100u;
    const unsigned dy = (unsigned)day % 100u;
    if (year) {
        snprintf(c->bday, sizeof c->bday, "%04u-%02u-%02u", yr, mo, dy);
    } else {
        snprintf(c->bday, sizeof c->bday, "--%02u-%02u", mo, dy);
    }
    return true;
}

bool vcard_bday_get(const vcard_t *c, int *year, int *month, int *day)
{
    int y = 0;
    int m = 0;
    int d = 0;
    if (c && c->bday[0]) {
        if (c->bday[0] == '-') {
            sscanf(c->bday, "--%2d-%2d", &m, &d);
        } else {
            sscanf(c->bday, "%4d-%2d-%2d", &y, &m, &d);
        }
    }
    if (year) {
        *year = y;
    }
    if (month) {
        *month = m;
    }
    if (day) {
        *day = d;
    }
    return m != 0 && d != 0;
}

/* The types offered, and no more. Every one is a vCard TYPE any other reader
 * understands; a free-text label would round-trip through us and mean nothing
 * to the phone this card lands on. */
const char *const VCARD_TEL_TYPES[] = {"CELL", "HOME", "WORK", "MAIN", "FAX", "OTHER", NULL};
const char *const VCARD_EMAIL_TYPES[] = {"HOME", "WORK", "OTHER", NULL};

/* --- emitting ------------------------------------------------------------- */

typedef struct {
    char *p;
    size_t left;
    bool ok;
} out_t;

static void put(out_t *o, const char *s)
{
    size_t n = strlen(s);
    if (n >= o->left) {
        o->ok = false;
        return;
    }
    memcpy(o->p, s, n);
    o->p += n;
    o->left -= n;
    *o->p = '\0';
}

/* A value, escaped for 3.0. */
static void put_esc(out_t *o, const char *s)
{
    char buf[VCARD_NOTE_MAX * 2 + 4];
    if (!dirfmt_escape(s, buf, sizeof buf)) {
        o->ok = false;
    }
    put(o, buf);
}

size_t vcard_emit(const vcard_t *c, char *out, size_t max)
{
    if (!c || !out || max < 32) {
        return 0;
    }
    out_t o = {out, max - 1, true};
    out[0] = '\0';

    put(&o, "BEGIN:VCARD\r\nVERSION:3.0\r\n");

    put(&o, "N:");
    put_esc(&o, c->family);
    put(&o, ";");
    put_esc(&o, c->given);
    put(&o, ";;;\r\nFN:");
    {
        char disp[VCARD_NAME_MAX * 2];
        vcard_display_name(c, disp, sizeof disp);
        put_esc(&o, disp);
    }
    put(&o, "\r\n");

    if (c->org[0]) {
        put(&o, "ORG:");
        put_esc(&o, c->org);
        put(&o, "\r\n");
    }
    if (c->title[0]) {
        put(&o, "TITLE:");
        put_esc(&o, c->title);
        put(&o, "\r\n");
    }

    for (int i = 0; i < c->ntel; i++) {
        put(&o, "TEL");
        if (c->tel[i].label[0]) {
            put(&o, ";TYPE=");
            put(&o, c->tel[i].label);
        }
        put(&o, ":");
        put_esc(&o, c->tel[i].value);
        put(&o, "\r\n");
    }
    for (int i = 0; i < c->nemail; i++) {
        put(&o, "EMAIL");
        if (c->email[i].label[0]) {
            put(&o, ";TYPE=");
            put(&o, c->email[i].label);
        }
        put(&o, ":");
        put_esc(&o, c->email[i].value);
        put(&o, "\r\n");
    }
    if (c->note[0]) {
        put(&o, "NOTE:");
        put_esc(&o, c->note);
        put(&o, "\r\n");
    }
    if (c->bday[0]) {
        put(&o, "BDAY:");
        put(&o, c->bday);
        put(&o, "\r\n");
    }

    /* Everything we do not model, exactly as it arrived. */
    for (size_t i = 0; i < c->extra_len;) {
        const char *line = c->extra + i;
        put(&o, line);
        put(&o, "\r\n");
        i += strlen(line) + 1;
    }

    put(&o, "END:VCARD\r\n");
    return o.ok ? (size_t)(o.p - out) : 0;
}

size_t vcard_emit_all(const vcard_t *v, int n, char *out, size_t max)
{
    if (!v || !out || !max) {
        return 0;
    }
    size_t used = 0;
    out[0] = '\0';
    for (int i = 0; i < n; i++) {
        size_t got = vcard_emit(&v[i], out + used, max - used);
        if (!got) {
            return 0;
        }
        used += got;
    }
    return used;
}

/* MECARD escapes with a backslash, and only these four. */
static void put_me(out_t *o, const char *s)
{
    char buf[VCARD_NOTE_MAX * 2 + 4];
    size_t w = 0;
    for (const char *r = s; *r && w + 3 < sizeof buf; r++) {
        if (*r == '\\' || *r == ';' || *r == ':' || *r == ',') {
            buf[w++] = '\\';
        } else if (*r == '\n' || *r == '\r') {
            buf[w++] = ' ';
            continue;
        }
        buf[w++] = *r;
    }
    buf[w] = '\0';
    put(o, buf);
}

size_t vcard_mecard(const vcard_t *c, char *out, size_t max)
{
    if (!c || !out || max < 16) {
        return 0;
    }
    out_t o = {out, max - 1, true};
    out[0] = '\0';

    put(&o, "MECARD:N:");
    put_me(&o, c->family);
    if (c->given[0]) {
        put(&o, ",");
        put_me(&o, c->given);
    }
    put(&o, ";");

    for (int i = 0; i < c->ntel; i++) {
        put(&o, "TEL:");
        put_me(&o, c->tel[i].value);
        put(&o, ";");
    }
    for (int i = 0; i < c->nemail; i++) {
        put(&o, "EMAIL:");
        put_me(&o, c->email[i].value);
        put(&o, ";");
    }
    if (c->org[0]) {
        put(&o, "ORG:");
        put_me(&o, c->org);
        put(&o, ";");
    }
    if (c->note[0]) {
        put(&o, "NOTE:");
        put_me(&o, c->note);
        put(&o, ";");
    }
    put(&o, ";");
    return o.ok ? (size_t)(o.p - out) : 0;
}

/* --- reading MECARD -------------------------------------------------------- */

/* One MECARD value up to its unescaped terminator, unescaped into `out`.
 * `stop` is the set of characters that end it: ";" for a field, ",;" for the
 * family half of N. Returns where the scan stopped. */
static const char *me_value(const char *r, const char *stop, char *out, size_t cap)
{
    size_t w = 0;
    while (*r && !strchr(stop, *r)) {
        char ch = *r++;
        if (ch == '\\' && *r) {
            ch = *r++;
        }
        if (w + 1 < cap) {
            out[w++] = ch;
        }
    }
    out[w] = '\0';
    return r;
}

/* A property this build does not model, kept as the vCard line it would have
 * been, so an address or a web page from a code still reaches the export. */
static void keep_as_vcard(
    vcard_t *c, const char *prop, const char *prefix, const char *value, const char *suffix)
{
    char esc[VCARD_NOTE_MAX * 2 + 4];
    char line[VCARD_NOTE_MAX * 2 + 48];
    if (!value[0] || !dirfmt_escape(value, esc, sizeof esc)) {
        return;
    }
    snprintf(line, sizeof line, "%s:%s%s%s", prop, prefix, esc, suffix);
    keep_extra(c, line);
}

bool vcard_parse_mecard(const char *text, vcard_t *out)
{
    if (!text || !out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (strncasecmp(text, "MECARD:", 7) != 0) {
        return false;
    }

    const char *r = text + 7;
    char key[16];
    char val[VCARD_NOTE_MAX * 2];
    while (*r) {
        if (*r == ';') {
            r++;
            continue;
        }          /* the closing ";;" */
        size_t k = 0;
        while (*r && *r != ':' && *r != ';' && k + 1 < sizeof key) {
            key[k++] = up(*r++);
        }
        key[k] = '\0';
        if (*r != ':') {
            while (*r && *r != ';') {
                r++;
            }
            continue;
        }
        r++;

        if (!strcmp(key, "N")) {
            /* Family,Given -- the DoCoMo order, and the one vcard_mecard()
             * writes. A name with no comma is somebody's whole name, not a
             * surname, so it goes where the display name starts. */
            char fam[VCARD_NAME_MAX * 2];
            r = me_value(r, ",;", fam, sizeof fam);
            if (*r == ',') {
                r = me_value(r + 1, ";", val, sizeof val);
                copy_into(out->family, VCARD_NAME_MAX, fam, &out->truncated);
                copy_into(out->given, VCARD_NAME_MAX, val, &out->truncated);
            } else {
                copy_into(out->given, VCARD_NAME_MAX, fam, &out->truncated);
            }
            continue;
        }

        r = me_value(r, ";", val, sizeof val);
        if (!strcmp(key, "TEL") || !strcmp(key, "TEL-AV")) {
            /* MECARD carries no type. A number put in a code to be scanned by
             * a phone is almost always somebody's mobile. */
            add_field(out->tel, &out->ntel, VCARD_TEL_MAX, "", val, &out->truncated);
            if (out->ntel && val[0] && !out->tel[out->ntel - 1].label[0]) {
                strcpy(out->tel[out->ntel - 1].label, "CELL");
            }
        } else if (!strcmp(key, "EMAIL")) {
            add_field(out->email, &out->nemail, VCARD_EMAIL_MAX, "", val, &out->truncated);
        } else if (!strcmp(key, "ORG")) {
            copy_into(out->org, VCARD_NAME_MAX, val, &out->truncated);
        } else if (!strcmp(key, "NOTE")) {
            copy_into(out->note, VCARD_NOTE_MAX, val, &out->truncated);
        } else if (!strcmp(key, "BDAY")) {
            int y = 0;
            int m = 0;
            int d = 0;
            if (sscanf(val, "%4d%2d%2d", &y, &m, &d) == 3 || sscanf(val, "%4d-%2d-%2d", &y, &m, &d) == 3) {
                vcard_bday_set(out, y, m, d);
            }
        } else if (!strcmp(key, "ADR")) {
            keep_as_vcard(out, "ADR", ";;", val, ";;;;");
        } else if (!strcmp(key, "URL")) {
            keep_as_vcard(out, "URL", "", val, "");
        } else if (!strcmp(key, "NICKNAME")) {
            keep_as_vcard(out, "NICKNAME", "", val, "");
        }
        /* SOUND (a kana reading) and anything else: not a field here. */
    }

    char disp[VCARD_NAME_MAX * 2];
    vcard_display_name(out, disp, sizeof disp);
    return disp[0] != '\0';
}
