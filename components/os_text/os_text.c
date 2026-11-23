#include "os_text.h"

#include <stdbool.h>
#include <string.h>

/* A UTF-8 continuation byte is 10xxxxxx; every other byte starts a character. */
static inline bool is_cont(unsigned char c)
{
    return (c & 0xC0) == 0x80;
}

uint32_t os_text_char_count(const char *s)
{
    if (!s) {
        return 0;
    }
    uint32_t n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (!is_cont(*p)) {
            n++;
        }
    }
    return n;
}

size_t os_text_byte_offset(const char *s, uint32_t index)
{
    if (!s) {
        return 0;
    }
    uint32_t seen = 0;
    const unsigned char *p = (const unsigned char *)s;
    for (; *p; p++) {
        if (is_cont(*p)) {
            continue;
        }
        if (seen == index) {
            return (size_t)((const char *)p - s);
        }
        seen++;
    }
    return (size_t)((const char *)p - s);   /* past the end clamps to strlen */
}

size_t os_text_slice(const char *s, uint32_t from, uint32_t to, char *out, size_t n)
{
    if (!out || n == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!s || to <= from) {
        return 0;
    }

    size_t a = os_text_byte_offset(s, from);
    size_t b = os_text_byte_offset(s, to);
    if (b <= a) {
        return 0;
    }

    size_t len = b - a;
    if (len > n - 1) {
        /* Back off to a character boundary so a short buffer truncates
         * cleanly instead of leaving a half-encoded tail. */
        len = n - 1;
        while (len > 0 && is_cont((unsigned char)s[a + len])) {
            len--;
        }
    }
    memcpy(out, s + a, len);
    out[len] = '\0';
    return len;
}

size_t os_text_remove(char *s, uint32_t from, uint32_t to)
{
    if (!s) {
        return 0;
    }
    size_t total = strlen(s);
    if (to <= from) {
        return total;
    }

    size_t a = os_text_byte_offset(s, from);
    size_t b = os_text_byte_offset(s, to);
    if (b <= a) {
        return total;
    }

    memmove(s + a, s + b, total - b + 1);   /* +1 carries the terminator */
    return total - (b - a);
}

/* ---------------------------------------------------- combining marks
 *
 * macOS writes decomposed filenames. "Pócimas" reaches the card as
 * P, o, U+0301, c, i, m, a, s -- the letter and its accent as two code points --
 * and a font that has "ó" has no glyph for a lone combining acute, so the
 * folder would read "Po□cimas" in every browser on the device.
 *
 * The answer is not "add the mark to the font": a combining accent is
 * supposed to be drawn ON the previous letter, and LVGL lays glyphs out side by
 * side, so the best that could achieve is a tilde standing next to its vowel.
 * Composing is what makes it a letter, and then any font that covers the
 * language covers it.
 *
 * This is not a Unicode normaliser. It is the base-plus-mark pairs that have a
 * precomposed form in the Latin blocks, generated from Unicode rather than
 * typed out, which is every accent the six languages this OS speaks can
 * produce. Anything else is passed through untouched.
 */
static const struct {
    uint16_t base, mark, comp;
} COMPOSE[] = {
    {0x0041, 0x0300, 0x00C0},
    {0x0045, 0x0300, 0x00C8},
    {0x0049, 0x0300, 0x00CC},
    {0x004E, 0x0300, 0x01F8},
    {0x004F, 0x0300, 0x00D2},
    {0x0055, 0x0300, 0x00D9},
    {0x0057, 0x0300, 0x1E80},
    {0x0059, 0x0300, 0x1EF2},
    {0x0061, 0x0300, 0x00E0},
    {0x0065, 0x0300, 0x00E8},
    {0x0069, 0x0300, 0x00EC},
    {0x006E, 0x0300, 0x01F9},
    {0x006F, 0x0300, 0x00F2},
    {0x0075, 0x0300, 0x00F9},
    {0x0077, 0x0300, 0x1E81},
    {0x0079, 0x0300, 0x1EF3},
    {0x0041, 0x0301, 0x00C1},
    {0x0043, 0x0301, 0x0106},
    {0x0045, 0x0301, 0x00C9},
    {0x0047, 0x0301, 0x01F4},
    {0x0049, 0x0301, 0x00CD},
    {0x004B, 0x0301, 0x1E30},
    {0x004C, 0x0301, 0x0139},
    {0x004D, 0x0301, 0x1E3E},
    {0x004E, 0x0301, 0x0143},
    {0x004F, 0x0301, 0x00D3},
    {0x0050, 0x0301, 0x1E54},
    {0x0052, 0x0301, 0x0154},
    {0x0053, 0x0301, 0x015A},
    {0x0055, 0x0301, 0x00DA},
    {0x0057, 0x0301, 0x1E82},
    {0x0059, 0x0301, 0x00DD},
    {0x005A, 0x0301, 0x0179},
    {0x0061, 0x0301, 0x00E1},
    {0x0063, 0x0301, 0x0107},
    {0x0065, 0x0301, 0x00E9},
    {0x0067, 0x0301, 0x01F5},
    {0x0069, 0x0301, 0x00ED},
    {0x006B, 0x0301, 0x1E31},
    {0x006C, 0x0301, 0x013A},
    {0x006D, 0x0301, 0x1E3F},
    {0x006E, 0x0301, 0x0144},
    {0x006F, 0x0301, 0x00F3},
    {0x0070, 0x0301, 0x1E55},
    {0x0072, 0x0301, 0x0155},
    {0x0073, 0x0301, 0x015B},
    {0x0075, 0x0301, 0x00FA},
    {0x0077, 0x0301, 0x1E83},
    {0x0079, 0x0301, 0x00FD},
    {0x007A, 0x0301, 0x017A},
    {0x0041, 0x0302, 0x00C2},
    {0x0043, 0x0302, 0x0108},
    {0x0045, 0x0302, 0x00CA},
    {0x0047, 0x0302, 0x011C},
    {0x0048, 0x0302, 0x0124},
    {0x0049, 0x0302, 0x00CE},
    {0x004A, 0x0302, 0x0134},
    {0x004F, 0x0302, 0x00D4},
    {0x0053, 0x0302, 0x015C},
    {0x0055, 0x0302, 0x00DB},
    {0x0057, 0x0302, 0x0174},
    {0x0059, 0x0302, 0x0176},
    {0x005A, 0x0302, 0x1E90},
    {0x0061, 0x0302, 0x00E2},
    {0x0063, 0x0302, 0x0109},
    {0x0065, 0x0302, 0x00EA},
    {0x0067, 0x0302, 0x011D},
    {0x0068, 0x0302, 0x0125},
    {0x0069, 0x0302, 0x00EE},
    {0x006A, 0x0302, 0x0135},
    {0x006F, 0x0302, 0x00F4},
    {0x0073, 0x0302, 0x015D},
    {0x0075, 0x0302, 0x00FB},
    {0x0077, 0x0302, 0x0175},
    {0x0079, 0x0302, 0x0177},
    {0x007A, 0x0302, 0x1E91},
    {0x0041, 0x0303, 0x00C3},
    {0x0045, 0x0303, 0x1EBC},
    {0x0049, 0x0303, 0x0128},
    {0x004E, 0x0303, 0x00D1},
    {0x004F, 0x0303, 0x00D5},
    {0x0055, 0x0303, 0x0168},
    {0x0056, 0x0303, 0x1E7C},
    {0x0059, 0x0303, 0x1EF8},
    {0x0061, 0x0303, 0x00E3},
    {0x0065, 0x0303, 0x1EBD},
    {0x0069, 0x0303, 0x0129},
    {0x006E, 0x0303, 0x00F1},
    {0x006F, 0x0303, 0x00F5},
    {0x0075, 0x0303, 0x0169},
    {0x0076, 0x0303, 0x1E7D},
    {0x0079, 0x0303, 0x1EF9},
    {0x0041, 0x0308, 0x00C4},
    {0x0045, 0x0308, 0x00CB},
    {0x0048, 0x0308, 0x1E26},
    {0x0049, 0x0308, 0x00CF},
    {0x004F, 0x0308, 0x00D6},
    {0x0055, 0x0308, 0x00DC},
    {0x0057, 0x0308, 0x1E84},
    {0x0058, 0x0308, 0x1E8C},
    {0x0059, 0x0308, 0x0178},
    {0x0061, 0x0308, 0x00E4},
    {0x0065, 0x0308, 0x00EB},
    {0x0068, 0x0308, 0x1E27},
    {0x0069, 0x0308, 0x00EF},
    {0x006F, 0x0308, 0x00F6},
    {0x0074, 0x0308, 0x1E97},
    {0x0075, 0x0308, 0x00FC},
    {0x0077, 0x0308, 0x1E85},
    {0x0078, 0x0308, 0x1E8D},
    {0x0079, 0x0308, 0x00FF},
    {0x0041, 0x030A, 0x00C5},
    {0x0055, 0x030A, 0x016E},
    {0x0061, 0x030A, 0x00E5},
    {0x0075, 0x030A, 0x016F},
    {0x0077, 0x030A, 0x1E98},
    {0x0079, 0x030A, 0x1E99},
    {0x0043, 0x0327, 0x00C7},
    {0x0044, 0x0327, 0x1E10},
    {0x0045, 0x0327, 0x0228},
    {0x0047, 0x0327, 0x0122},
    {0x0048, 0x0327, 0x1E28},
    {0x004B, 0x0327, 0x0136},
    {0x004C, 0x0327, 0x013B},
    {0x004E, 0x0327, 0x0145},
    {0x0052, 0x0327, 0x0156},
    {0x0053, 0x0327, 0x015E},
    {0x0054, 0x0327, 0x0162},
    {0x0063, 0x0327, 0x00E7},
    {0x0064, 0x0327, 0x1E11},
    {0x0065, 0x0327, 0x0229},
    {0x0067, 0x0327, 0x0123},
    {0x0068, 0x0327, 0x1E29},
    {0x006B, 0x0327, 0x0137},
    {0x006C, 0x0327, 0x013C},
    {0x006E, 0x0327, 0x0146},
    {0x0072, 0x0327, 0x0157},
    {0x0073, 0x0327, 0x015F},
    {0x0074, 0x0327, 0x0163},
};

/* Bytes consumed, and the code point in *cp. Invalid input yields the byte
 * itself as a code point and advances by one, so a name with a stray byte still
 * lists rather than truncating at it. */
static size_t decode(const char *s, uint32_t *cp)
{
    const unsigned char c = (unsigned char)s[0];
    if (c < 0x80) {
        *cp = c;
        return 1;
    }
    if ((c & 0xE0) == 0xC0 && is_cont(s[1])) {
        *cp = ((uint32_t)(c & 0x1F) << 6) | (s[1] & 0x3F);
        return 2;
    }
    if ((c & 0xF0) == 0xE0 && is_cont(s[1]) && is_cont(s[2])) {
        *cp = ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        return 3;
    }
    if ((c & 0xF8) == 0xF0 && is_cont(s[1]) && is_cont(s[2]) && is_cont(s[3])) {
        *cp = ((uint32_t)(c & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
              ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        return 4;
    }
    *cp = c;
    return 1;
}

static size_t encode(uint32_t cp, char *out, size_t cap)
{
    if (cp < 0x80) {
        if (cap < 1) {
            return 0;
        }
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        if (cap < 2) {
            return 0;
        }
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        if (cap < 3) {
            return 0;
        }
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (cap < 4) {
        return 0;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

bool os_text_sentence_start(const char *s, uint32_t cursor)
{
    if (!s) {
        return true;
    }
    size_t at = os_text_byte_offset(s, cursor);
    bool space = false;
    while (at) {
        size_t prev = at - 1;
        while (prev && is_cont((unsigned char)s[prev])) {
            prev--;
        }
        uint32_t cp;
        decode(s + prev, &cp);
        at = prev;
        if (cp == '\n' || cp == '\r' || cp == 0x2028 || cp == 0x2029) {
            return true;
        }
        if (cp == ' ' || cp == '\t' || cp == 0xA0 || cp == 0x202F || (cp >= 0x2000 && cp <= 0x200A)) {
            space = true;
            continue;
        }
        if (cp == '"' || cp == '\'' || cp == '(' || cp == '[' || cp == '{' || cp == ')' || cp == ']' ||
            cp == '}' || cp == 0xAB || cp == 0xBB || (cp >= 0x2018 && cp <= 0x201D) || cp == 0xBF ||
            cp == 0xA1) {
            continue;
        }
        return space && (cp == '.' || cp == '?' || cp == '!');
    }
    return true;
}

bool os_text_upper_letter(const char *s, char out[5])
{
    if (!s || !*s || !out) {
        return false;
    }
    uint32_t cp;
    size_t bytes = decode(s, &cp);
    if (s[bytes]) {
        return false;
    }
    if ((cp >= 'a' && cp <= 'z') || (cp >= 0xE0 && cp <= 0xF6) || (cp >= 0xF8 && cp <= 0xFE)) {
        cp -= 0x20;
    } else if (cp == 0x153) {
        cp = 0x152;  /* French œ → Œ. */
    } else if (!((cp >= 'A' && cp <= 'Z') || (cp >= 0xC0 && cp <= 0xD6) || (cp >= 0xD8 && cp <= 0xDE) ||
                   cp == 0x152 || cp == 0xDF)) {
        return false;
    }
    /* Keep ß, just as the keyboard's uppercase German map does. */
    out[encode(cp, out, 4)] = '\0';
    return true;
}

static uint32_t compose_pair(uint32_t base, uint32_t mark)
{
    for (size_t i = 0; i < sizeof COMPOSE / sizeof COMPOSE[0]; i++) {
        if (COMPOSE[i].base == base && COMPOSE[i].mark == mark) {
            return COMPOSE[i].comp;
        }
    }
    return 0;
}

size_t os_text_label(const char *in, char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (in == NULL) {
        return 0;
    }

    size_t w = 0;
    uint32_t held = 0;          /* the code point not yet written */
    bool have = false;

    for (const char *p = in; *p;) {
        uint32_t cp;
        p += decode(p, &cp);

        /* CONTROL CHARACTERS CANNOT BE DRAWN, so they are not shown.
         *
         * The card that reported this holds "Po\x7Fcimas": whatever copied the
         * folders replaced each accent with DEL, and the accent is gone -- the
         * byte on the card is 0x7F, confirmed by dumping it, and a device that
         * writes "o" + U+0301 to the same card reads it back unharmed. Nothing
         * can recover the letter. What it can do is stop drawing a box for a
         * character that has no glyph in any font and never meant anything in
         * a name. */
        if (cp < 0x20 || cp == 0x7F) {
            continue;
        }

        if (have) {
            const uint32_t c = compose_pair(held, cp);
            if (c) {
                held = c;
                continue;
            }   /* and stay held: a second mark may follow */
            const size_t n = encode(held, out + w, cap - 1 - w);
            if (n == 0) {
                break;
            }
            w += n;
        }
        held = cp;
        have = true;
    }
    if (have) {
        const size_t n = encode(held, out + w, cap - 1 - w);
        w += n;
    }
    out[w] = '\0';
    return w;
}
