#include "aprs_packet.h"

#include <string.h>

#define KNOT_KMH 1.852f
#define MPH_KMH  1.609344f
#define MILE_KM  1.609344f
#define FOOT_M   0.3048f
#define INCH_MM  25.4f

static bool digit(char c)
{
    return c >= '0' && c <= '9';
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool alnum(char c)
{
    return digit(c) || (lower(c) >= 'a' && lower(c) <= 'z');
}

/* n digits as a number; -1 when one of them is not. */
static int number(const char *s, size_t n)
{
    int v = 0;
    for (size_t i = 0; i < n; i++) {
        if (!digit(s[i])) {
            return -1;
        }
        v = v * 10 + (s[i] - '0');
    }
    return v;
}

static void copy(char *out, size_t cap, const char *s, size_t n)
{
    n = n < cap ? n : cap - 1;
    memcpy(out, s, n);
    out[n] = '\0';
}

static const char *char_in(const char *s, size_t n, char c)
{
    for (size_t i = 0; i < n; i++) {
        if (s[i] == c) {
            return s + i;
        }
    }
    return NULL;
}

/* Where `what` is in the text, whatever its case. */
static const char *find(const char *s, const char *what)
{
    const size_t n = strlen(what);
    for (; *s; s++) {
        size_t i = 0;
        while (i < n && s[i] && lower(s[i]) == lower(what[i])) {
            i++;
        }
        if (i == n) {
            return s;
        }
    }
    return NULL;
}

static uint32_t hash_add(uint32_t h, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        h = (h ^ (uint8_t)s[i]) * 16777619u;
    }
    return h;
}

/* --- text ------------------------------------------------------------------ */

/* Bytes the fonts have: ASCII and Latin-1 written as UTF-8. */
static void clean(const char *s, size_t n, char *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < n && o + 1 < cap; i++) {
        const uint8_t c = (uint8_t)s[i];
        if (c >= 0x20 && c < 0x7F) {
            out[o++] = (char)c;
        } else if ((c == 0xC2 || c == 0xC3) && i + 1 < n && ((uint8_t)s[i + 1] & 0xC0) == 0x80 &&
                   (c == 0xC3 || (uint8_t)s[i + 1] >= 0xA0)) {
            if (o + 2 >= cap) {
                break;
            }
            out[o++] = (char)c;
            out[o++] = s[++i];
        } else if (c == '\r' || c == '\n' || c == '\0') {
            if (i + 1 < n) {
                out[o++] = ' ';
            }
        } else {
            out[o++] = '?';
        }
    }
    out[o] = '\0';
}

static bool has_header(const uint8_t *raw, size_t len)
{
    return len > 3 && raw[0] == '<' && raw[1] == 0xFF && raw[2] == 0x01;
}

void aprs_text(const uint8_t *raw, size_t len, char *out, size_t cap)
{
    const size_t skip = has_header(raw, len) ? 3 : 0;
    clean((const char *)raw + skip, len - skip, out, cap);
}

/* --- positions --------------------------------------------------------------- */

/* Degrees and minutes with `deg` digits of degrees, "4025.87"; low digits
 * can be spaces, a position blurred on purpose: its middle is taken. */
static bool coord(const char *s, size_t deg, double *out)
{
    char t[10];
    const size_t n = deg + 5;
    memcpy(t, s, n);
    if (t[deg + 2] != '.') {
        return false;
    }
    bool blurred = false;
    for (size_t i = deg; i < n; i++) {
        if (i == deg + 2) {
            continue;
        }
        if (t[i] == ' ') {
            t[i] = '0';
            if (!blurred) {
                t[i] = i == deg ? '3' : '5';
            }
            blurred = true;
        } else if (blurred) {
            return false;
        }
    }
    const int d = number(t, deg);
    const int m = number(t + deg, 2);
    const int c = number(t + deg + 3, 2);
    if (d < 0 || m < 0 || m > 59 || c < 0) {
        return false;
    }
    *out = d + (m + c / 100.0) / 60.0;
    return true;
}

static bool in_range(const aprs_packet_t *p)
{
    return p->lat >= -90 && p->lat <= 90 && p->lon >= -180 && p->lon <= 180;
}

static bool table_ok(char c)
{
    return c == '/' || c == '\\' || digit(c) || (c >= 'A' && c <= 'Z');
}

/* "4025.87N/00340.29W>" */
static bool pos_plain(const char *s, size_t n, aprs_packet_t *p)
{
    if (n < 19 || !coord(s, 2, &p->lat) || !coord(s + 9, 3, &p->lon) || !table_ok(s[8])) {
        return false;
    }
    const char ns = lower(s[7]);
    const char ew = lower(s[17]);
    if ((ns != 'n' && ns != 's') || (ew != 'e' && ew != 'w')) {
        return false;
    }
    p->lat = ns == 's' ? -p->lat : p->lat;
    p->lon = ew == 'w' ? -p->lon : p->lon;
    p->table = s[8];
    p->code = s[18];
    return in_range(p);
}

static bool base91(const char *s, size_t n, int32_t *out)
{
    int32_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '!' || s[i] > '{') {
            return false;
        }
        v = v * 91 + (s[i] - '!');
    }
    *out = v;
    return true;
}

static float power(float base, int n)
{
    float v = 1;
    while (n-- > 0) {
        v *= base;
    }
    return v;
}

/* "/5L!!<*e7>7P[": the symbol's table, four and four in base 91, the symbol,
 * and course and speed, a range or an altitude. */
static bool pos_packed(const char *s, size_t n, aprs_packet_t *p)
{
    int32_t y;
    int32_t x;
    if (n < 13 || !base91(s + 1, 4, &y) || !base91(s + 5, 4, &x)) {
        return false;
    }
    char table = s[0];
    if (table >= 'a' && table <= 'j') {
        table = (char)('0' + table - 'a'); /* a digit there would read as a plain position */
    }
    if (!table_ok(table) || digit(s[0])) {
        return false;
    }
    p->lat = 90 - y / 380926.0;
    p->lon = -180 + x / 190463.0;
    p->table = table;
    p->code = s[9];
    if (!in_range(p)) {
        return false;
    }
    const int c = s[10] - '!';
    const int v = s[11] - '!';
    const int t = s[12] - '!';
    if (s[10] == ' ' || v < 0 || v > 90 || t < 0) {
        return true;
    }
    if ((t & 0x18) == 0x10 && c >= 0) {
        p->alt_m = power(1.002f, c * 91 + v) * FOOT_M;
        p->has |= APRS_HAS_ALT;
    } else if (s[10] == '{') {
        p->range_km = 2 * power(1.08f, v) * MILE_KM;
        p->has |= APRS_HAS_RANGE;
    } else if (c >= 0 && c < 90) {
        p->course = (uint16_t)(c ? c * 4 : 360);
        p->speed_kmh = (power(1.08f, v) - 1) * KNOT_KMH;
        p->has |= APRS_HAS_MOVE;
    }
    return true;
}

/* --- what follows a position --------------------------------------------- */

/* Takes n characters out of a text. */
static void cut(char *at, size_t n)
{
    memmove(at, at + n, strlen(at + n) + 1);
}

/* One field of the weather: its letter and `n` characters, digits or, where
 * the station does not know, dots or spaces. */
static bool wx_field(const char *s, size_t n, int *v)
{
    bool blank = true;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\0') {
            return false;
        }
        blank = blank && (s[i] == '.' || s[i] == ' ');
    }
    if (blank) {
        *v = -10000;
        return true;
    }
    if (s[0] == '-' && n > 1) {
        const int m = number(s + 1, n - 1);
        *v = -m;
        return m >= 0;
    }
    *v = number(s, n);
    return *v >= 0;
}

/* "g005t047r000p000P000h50b10132": returns where it ends. */
static char *weather(char *s, aprs_packet_t *p, bool alone)
{
    for (;;) {
        const char k = *s;
        size_t n = 3;
        if (k == 'h' || k == 'b') {
            n = k == 'h' ? 2 : 5;
        }
        int v;
        if (!k || !strchr(alone ? "csgtrpPhbLl" : "gtrpPhbLls", k) || !wx_field(s + 1, n, &v)) {
            return s;
        }
        s += n + 1;
        if (v == -10000) {
            continue;
        }
        switch (k) {
        case 'c':
            p->wind_dir = (uint16_t)v;
            p->has |= APRS_HAS_WIND;
            break;
        case 's':
            if (alone) {
                p->wind_kmh = (float)v * MPH_KMH;
                p->has |= APRS_HAS_WIND;
                alone = false; /* another is snow */
            }
            break;
        case 'g':
            p->gust_kmh = (float)v * MPH_KMH;
            p->has |= APRS_HAS_GUST;
            break;
        case 't':
            p->temp_c = ((float)v - 32) / 1.8f;
            p->has |= APRS_HAS_TEMP;
            break;
        case 'r':
            p->rain1_mm = (float)v * INCH_MM / 100;
            p->has |= APRS_HAS_RAIN1;
            break;
        case 'p':
            p->rain24_mm = (float)v * INCH_MM / 100;
            p->has |= APRS_HAS_RAIN24;
            break;
        case 'h':
            p->humidity = (uint8_t)(v ? v : 100);
            p->has |= APRS_HAS_HUM;
            break;
        case 'b':
            p->press_hpa = (float)v / 10;
            p->has |= APRS_HAS_PRESS;
            break;
        default: break; /* rain since midnight, light, snow */
        }
    }
}

/* "/A=002188", in feet, anywhere in the comment. */
static void altitude(char *s, aprs_packet_t *p)
{
    char *a = strstr(s, "/A=");
    if (!a) {
        return;
    }
    const bool neg = a[3] == '-';
    const int v = strlen(a) >= 9 ? number(a + 3 + neg, 6 - (size_t)neg) : -1;
    if (v >= 0) {
        p->alt_m = (float)(neg ? -v : v) * FOOT_M;
        p->has |= APRS_HAS_ALT;
        cut(a, 9);
    }
}

/* "!W33!" or "!w11!": what the hundredths of a minute leave out. */
static void finer(char *s, aprs_packet_t *p)
{
    char *at = NULL;
    for (char *q = s; (q = strchr(q, '!')) != NULL; q++) {
        if (strlen(q) >= 5 && q[4] == '!' && lower(q[1]) >= 'a' && lower(q[1]) <= 'z') {
            at = q;
        }
    }
    if (!at) {
        return;
    }
    double y = 0;
    double x = 0;
    if (at[1] >= 'A' && at[1] <= 'Z' && digit(at[2]) && digit(at[3])) {
        y = (at[2] - '0') / 1000.0;
        x = (at[3] - '0') / 1000.0;
    } else if (at[1] >= 'a' && at[2] >= '!' && at[2] <= '{' && at[3] >= '!' && at[3] <= '{') {
        y = (at[2] - '!') / 91.0 / 100;
        x = (at[3] - '!') / 91.0 / 100;
    } else if (at[2] != ' ' || at[3] != ' ') {
        return;
    }
    p->lat += (p->lat < 0 ? -y : y) / 60;
    p->lon += (p->lon < 0 ? -x : x) / 60;
    cut(at, 5);
}

/* "|ss1122|": telemetry in base 91 at the end of a comment. */
static void telemetry(char *s)
{
    char *a = strchr(s, '|');
    char *b = a ? strrchr(s, '|') : NULL;
    if (!a || b - a < 5 || b - a > 15 || (b - a) % 2 == 0) {
        return;
    }
    for (const char *q = a + 1; q < b; q++) {
        if (*q < '!' || *q > '{') {
            return;
        }
    }
    cut(a, (size_t)(b - a) + 1);
}

/* --- frequencies ----------------------------------------------------------- */

/* A number with decimals like "438.200", in millionths, and how long it is. */
static size_t mhz(const char *s, uint32_t *hz)
{
    size_t i = 0;
    uint32_t v = 0;
    while (digit(s[i]) && i < 5) {
        v = v * 10 + (uint32_t)(s[i++] - '0');
    }
    if (i == 0 || i > 4 || v > 4000 || s[i] != '.' || !digit(s[i + 1])) {
        return 0;
    }
    i++;
    uint32_t scale = 1000000;
    v *= scale;
    for (; digit(s[i]); i++) {
        scale /= 10;
        v += (uint32_t)(s[i] - '0') * scale;
    }
    *hz = v;
    return i;
}

static bool starts(const char *s, const char *what)
{
    return find(s, what) == s;
}

/* The standard tones by their whole hertz, as the format writes them. */
static uint16_t ctcss(int whole)
{
    static const uint16_t TONES[] = {670, 693, 719, 744, 770, 797, 825, 854, 885, 915, 948, 974, 1000, 1035, 1072,
        1109, 1148, 1188, 1230, 1273, 1318, 1365, 1413, 1462, 1514, 1567, 1598, 1622, 1655, 1679, 1713, 1738, 1773,
        1799, 1835, 1862, 1899, 1928, 1966, 1995, 2035, 2065, 2107, 2181, 2257, 2291, 2336, 2418, 2503, 2541};
    for (size_t i = 0; i < sizeof TONES / sizeof TONES[0]; i++) {
        if (TONES[i] / 10 == whole) {
            return TONES[i];
        }
    }
    return 0;
}

/* One word of the ten-byte fields: "T088", "-760", "R40k". */
static void freq_word(const char *w, size_t n, aprs_packet_t *p)
{
    const char k = lower(w[0]);
    if (n != 4) {
        return;
    }
    const int v = number(w + 1, 3);
    if ((k == 't' || k == 'c') && v > 0) {
        p->tone_x10 = ctcss(v);
        p->tone = p->tone_x10 ? APRS_TONE_CTCSS : APRS_TONE_UNKNOWN;
    } else if (starts(w, "Toff")) {
        p->tone = APRS_TONE_OFF;
    } else if (k == 'd' && v > 0) {
        p->tone = APRS_TONE_DCS;
        p->tone_x10 = (uint16_t)v;
    } else if ((k == '1' || k == 'l') && v == 750) {
        p->tone = APRS_TONE_1750;
    } else if ((k == '+' || k == '-') && v >= 0) {
        p->shift_hz = (k == '-' ? -v : v) * 10000;
        p->has |= APRS_HAS_SHIFT;
    } else if (k == 'r' && digit(w[1]) && digit(w[2]) && (lower(w[3]) == 'm' || lower(w[3]) == 'k')) {
        p->range_km = (float)number(w + 1, 2) * (lower(w[3]) == 'm' ? MILE_KM : 1);
        p->has |= APRS_HAS_RANGE;
    }
}

static void frequency(aprs_packet_t *p, const char *s)
{
    /* The name of an object can be the frequency: "145.600-R". */
    uint32_t hz;
    if (p->kind == APRS_OBJECT && number(p->name, 3) > 0 && mhz(p->name, &hz) >= 6) {
        p->freq_hz = hz;
        p->freq_in_name = true;
        p->has |= APRS_HAS_FREQ;
    }
    /* "438.200MHz", "146.52 MHz"; with a sign, what a D-Star gateway writes
     * for the shift: "-7.6000MHz". */
    for (const char *q = s; *q; q++) {
        if (!digit(*q) || (q > s && (digit(q[-1]) || q[-1] == '.'))) {
            continue;
        }
        const size_t n = mhz(q, &hz);
        const char *u = q + n;
        if (!n || (!starts(u, "MHz") && !starts(u, " MHz"))) {
            continue;
        }
        const char sign = q > s ? q[-1] : ' ';
        if ((sign == '-' || sign == '+') && (p->has & APRS_HAS_FREQ)) {
            p->shift_hz = sign == '-' ? -(int32_t)hz : (int32_t)hz;
            p->has |= APRS_HAS_SHIFT;
        } else if (!(p->has & APRS_HAS_FREQ) && hz >= 1000000) {
            p->freq_hz = hz;
            p->has |= APRS_HAS_FREQ;
        }
        q = u;
    }
    if (!(p->has & APRS_HAS_FREQ)) {
        return;
    }
    for (const char *q = s; *q;) {
        const char *e = q;
        while (*e && *e != ' ') {
            e++;
        }
        freq_word(q, (size_t)(e - q), p);
        q = *e ? e + 1 : e;
    }
    static const struct {
        const char *word;
        aprs_mode_t mode;
    } MODES[] = {{"D-Star", APRS_MODE_DSTAR}, {"DStar", APRS_MODE_DSTAR}, {"DMR", APRS_MODE_DMR},
        {"C4FM", APRS_MODE_C4FM}, {"YSF", APRS_MODE_C4FM}, {"Fusion", APRS_MODE_C4FM}, {"NXDN", APRS_MODE_NXDN},
        {"P25", APRS_MODE_P25}, {"M17", APRS_MODE_M17}, {"TETRA", APRS_MODE_TETRA}, {"FM", APRS_MODE_FM}};
    for (size_t i = 0; i < sizeof MODES / sizeof MODES[0] && !p->mode; i++) {
        const char *w = find(s, MODES[i].word);
        if (w && (w == s || !alnum(w[-1])) && !alnum(w[strlen(MODES[i].word)])) {
            p->mode = MODES[i].mode;
        }
    }
    if (!p->mode && p->tone) {
        p->mode = APRS_MODE_FM; /* only FM has them */
    }
}

/* "Batt=4.12V", "13.8V" */
static void battery(aprs_packet_t *p, const char *s)
{
    for (const char *q = s; *q; q++) {
        if (!digit(*q) || (q > s && (digit(q[-1]) || q[-1] == '.'))) {
            continue;
        }
        uint32_t uv;
        const size_t n = mhz(q, &uv);
        const char *u = q + n + (n && q[n] == ' ');
        if (n && (*u == 'V' || *u == 'v') && !alnum(u[1]) && uv >= 2500000 && uv <= 60000000) {
            p->batt_mv = (uint16_t)((uv + 500) / 1000);
            p->has |= APRS_HAS_BATT;
            return;
        }
    }
}

static void trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) {
        s[--n] = '\0';
    }
    size_t i = 0;
    while (s[i] == ' ' || s[i] == '/') {
        i++;
    }
    memmove(s, s + i, n - i + 1);
}

static void comment(aprs_packet_t *p, const char *s, size_t n)
{
    char t[APRS_INFO_MAX];
    copy(t, sizeof t, s, n);
    char *q = t;
    /* The seven bytes that can come first. */
    if (p->code == '_') {
        if (strlen(q) >= 7 && q[3] == '/') {
            int dir;
            int speed;
            if (wx_field(q, 3, &dir) && wx_field(q + 4, 3, &speed)) {
                if (dir >= 0 && speed >= 0) {
                    p->wind_dir = (uint16_t)dir;
                    p->wind_kmh = (float)speed * MPH_KMH;
                    p->has |= APRS_HAS_WIND;
                }
                q += 7;
            }
        } else if (p->has & APRS_HAS_MOVE) {
            p->wind_dir = p->course; /* a packed position carries the wind there */
            p->wind_kmh = p->speed_kmh;
            p->has |= APRS_HAS_WIND;
        }
        p->has &= ~(uint32_t)APRS_HAS_MOVE;
        q = weather(q, p, false);
    } else if (strlen(q) >= 7 && q[3] == '/' && number(q, 3) >= 0 && number(q + 4, 3) >= 0) {
        p->course = (uint16_t)number(q, 3);
        p->speed_kmh = (float)number(q + 4, 3) * KNOT_KMH;
        p->has |= APRS_HAS_MOVE;
        q += 7;
    } else if (strncmp(q, "RNG", 3) == 0 && strlen(q) >= 7 && number(q + 3, 4) >= 0) {
        p->range_km = (float)number(q + 3, 4) * MILE_KM;
        p->has |= APRS_HAS_RANGE;
        q += 7;
    } else if ((strncmp(q, "PHG", 3) == 0 || strncmp(q, "DFS", 3) == 0) && strlen(q) >= 7 && number(q + 3, 4) >= 0) {
        q += 7;
    }
    altitude(q, p);
    telemetry(q);
    finer(q, p);
    trim(q);
    clean(q, strlen(q), p->comment, sizeof p->comment);
    frequency(p, q);
    battery(p, q);
}

/* A position and what follows it. */
static bool position(aprs_packet_t *p, const char *s, size_t n)
{
    if (n && (digit(s[0]) || s[0] == ' ')) {
        if (!pos_plain(s, n, p)) {
            return false;
        }
        p->has |= APRS_HAS_POS;
        comment(p, s + 19, n - 19);
        return true;
    }
    if (!pos_packed(s, n, p)) {
        return false;
    }
    p->has |= APRS_HAS_POS;
    comment(p, s + 13, n - 13);
    return true;
}

/* --- Mic-E --------------------------------------------------------------------
 * The latitude is in the destination's six letters and the rest in bytes that
 * are partly not text. */

/* The latitude's six digits, and how many of the last are blurred: those get
 * the middle of what they can be. */
static bool mic_e_digits(const char *dest, char *t, size_t *blurred_out)
{
    size_t blurred = 0;
    for (size_t i = 0; i < 6; i++) {
        const char c = dest[i];
        if (digit(c)) {
            t[i] = c;
        } else if (c >= 'A' && c <= 'J' && i < 3) {
            t[i] = (char)(c - 'A' + '0');
        } else if (c >= 'P' && c <= 'Y') {
            t[i] = (char)(c - 'P' + '0');
        } else if (c == 'L' || c == 'Z' || (c == 'K' && i < 3)) {
            t[i] = '0';
            if (!blurred) {
                t[i] = i == 2 ? '3' : '5';
            }
            blurred++;
            continue;
        } else {
            return false;
        }
        if (blurred) {
            return false;
        }
    }
    *blurred_out = blurred;
    return blurred <= 4;
}

static bool mic_e(aprs_packet_t *p, const char *dest, const char *s, size_t n)
{
    char t[8];
    size_t blurred;
    if (n < 8 || strlen(dest) < 6 || (dest[6] && dest[6] != '-') || !mic_e_digits(dest, t, &blurred) ||
        !table_ok(s[7])) {
        return false;
    }
    for (size_t i = 0; i < 7; i++) {
        if ((uint8_t)s[i] < 0x1C || (uint8_t)s[i] > 0x7F) {
            return false;
        }
    }
    p->lat = number(t, 2) + (number(t + 2, 2) + number(t + 4, 2) / 100.0) / 60;
    p->lat = dest[3] >= 'P' ? p->lat : -p->lat;

    int deg = s[0] - 28 + (dest[4] >= 'P' ? 100 : 0);
    if (deg >= 180 && deg <= 189) {
        deg -= 80;
    } else if (deg >= 190 && deg <= 199) {
        deg -= 190;
    }
    int min = s[1] - 28;
    min = min >= 60 ? min - 60 : min;
    int cent = s[2] - 28; /* hundredths of a minute */
    if (blurred == 4) {
        min = 30;
        cent = 0;
    } else if (blurred == 3) {
        min = min / 10 * 10 + 5;
        cent = 0;
    } else if (blurred == 2) {
        cent = 50;
    } else if (blurred == 1) {
        cent = cent / 10 * 10 + 5;
    }
    p->lon = deg + (min + cent / 100.0) / 60;
    p->lon = dest[5] >= 'P' ? -p->lon : p->lon;

    const int dc = s[4] - 28;
    int speed = (s[3] - 28) * 10 + dc / 10;
    int course = dc % 10 * 100 + s[5] - 28;
    speed = speed >= 800 ? speed - 800 : speed;
    course = course >= 400 ? course - 400 : course;
    p->code = s[6];
    p->table = s[7];
    if (!in_range(p) || deg < 0 || min < 0) {
        return false;
    }
    p->has |= APRS_HAS_POS | APRS_HAS_MOVE;
    p->speed_kmh = (float)speed * KNOT_KMH;
    p->course = (uint16_t)course;

    char text[APRS_INFO_MAX];
    copy(text, sizeof text, s + 8, n - 8);
    for (char *q = text; strlen(q) >= 4; q++) {
        int32_t alt;
        if (q[3] == '}' && base91(q, 3, &alt)) {
            p->alt_m = (float)(alt - 10000);
            p->has |= APRS_HAS_ALT;
            cut(q, 4);
            break;
        }
    }
    comment(p, text, strlen(text));
    return true;
}

/* --- the information, by its first character ---------------------------------- */

static bool timestamp(const char *s, size_t n)
{
    return n >= 7 && number(s, 6) >= 0 && (s[6] == 'z' || s[6] == 'h' || s[6] == '/');
}

static void named(aprs_packet_t *p, const char *s, size_t n)
{
    while (n && s[n - 1] == ' ') {
        n--;
    }
    clean(s, n, p->name, sizeof p->name);
}

static void information(aprs_packet_t *p, const char *dest, const char *s, size_t n)
{
    if (!n) {
        return;
    }
    const char k = s[0];
    const char *const at = s + 1;
    const size_t left = n - 1;
    if (k == '!' || k == '=') {
        p->kind = position(p, at, left) ? APRS_POSITION : APRS_OTHER;
    } else if ((k == '/' || k == '@') && timestamp(at, left)) {
        p->kind = position(p, at + 7, left - 7) ? APRS_POSITION : APRS_OTHER;
    } else if (k == ';' && left > 17 && (at[9] == '*' || at[9] == '_') && timestamp(at + 10, left - 10)) {
        p->kind = APRS_OBJECT;
        p->killed = at[9] == '_';
        named(p, at, 9);
        if (!position(p, at + 17, left - 17) || !p->name[0]) {
            p->kind = APRS_OTHER;
        }
    } else if (k == ')' && left > 4) {
        size_t i = 0;
        while (i < left && i < 10 && at[i] != '!' && at[i] != '_') {
            i++;
        }
        if (i >= 3 && i <= 9 && i < left) {
            p->kind = APRS_OBJECT;
            p->killed = at[i] == '_';
            named(p, at, i);
            if (!position(p, at + i + 1, left - i - 1) || !p->name[0]) {
                p->kind = APRS_OTHER;
            }
        }
    } else if (k == '`' || k == '\'') {
        p->kind = mic_e(p, dest, at, left) ? APRS_POSITION : APRS_OTHER;
    } else if (k == '>') {
        p->kind = APRS_STATUS;
        const size_t skip = timestamp(at, left) ? 7 : 0;
        clean(at + skip, left - skip, p->comment, sizeof p->comment);
        trim(p->comment);
        battery(p, p->comment);
    } else if (k == '_' && left > 8 && number(at, 8) >= 0) {
        p->kind = APRS_WEATHER;
        char t[APRS_INFO_MAX];
        copy(t, sizeof t, at + 8, left - 8);
        weather(t, p, true);
        p->table = '/';
        p->code = '_';
    } else if (k == ':' && left > 10 && at[9] == ':') {
        p->kind = APRS_MESSAGE;
    }
    if (p->kind == APRS_OTHER) {
        /* What a position half read may have left. */
        p->has = 0;
        p->table = p->code = 0;
        p->killed = false;
        p->comment[0] = '\0';
        copy(p->name, sizeof p->name, p->from, strlen(p->from));
    }
}

/* --- the header ----------------------------------------------------------------- */

static bool call_ok(const char *s, size_t n)
{
    if (n < 3 || n >= APRS_CALL_LEN) {
        return false;
    }
    bool dash = false;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '-' && i && !dash && i + 1 < n) {
            dash = true;
        } else if (!alnum(s[i])) {
            return false;
        }
    }
    return true;
}

/* Words of the path that are no station: how far to repeat it, and the
 * marks of having come by the internet. */
static bool alias(const char *s, size_t n)
{
    static const char *const ANY[] = {"TCPIP", "TCPXX", "NOGATE", "RFONLY", "RELAY", "GATE", "ECHO"};
    if (n >= 5 && (strncmp(s, "WIDE", 4) == 0 || strncmp(s, "TRACE", 5) == 0)) {
        return true;
    }
    for (size_t i = 0; i < sizeof ANY / sizeof ANY[0]; i++) {
        if (strlen(ANY[i]) == n && strncmp(s, ANY[i], n) == 0) {
            return true;
        }
    }
    return n == 3 && s[0] == 'q' && s[1] == 'A';
}

/* "FROM>DEST,PATH:information". `relay` gets the last station of the path
 * that sent it on: '*' marks that one, and all before it did too. */
static bool header(const char *s, size_t n, char *from, char *dest, char *relay, const char **info, size_t *info_n)
{
    const char *colon = char_in(s, n, ':');
    const char *gt = char_in(s, n, '>');
    if (!colon || !gt || gt > colon || !call_ok(s, (size_t)(gt - s))) {
        return false;
    }
    copy(from, APRS_CALL_LEN, s, (size_t)(gt - s));
    relay[0] = '\0';
    char last[APRS_CALL_LEN] = "";
    const char *q = gt + 1;
    for (int i = 0; q <= colon; i++) {
        const char *e = q;
        while (e < colon && *e != ',') {
            e++;
        }
        size_t m = (size_t)(e - q);
        const bool sent = i && m && q[m - 1] == '*';
        m -= sent;
        if (!m || m >= APRS_CALL_LEN) {
            return false;
        }
        if (i == 0) {
            for (size_t k = 0; k < m; k++) {
                if (!alnum(q[k]) && q[k] != '-') {
                    return false;
                }
            }
            copy(dest, APRS_CALL_LEN, q, m);
        } else if (call_ok(q, m) && !alias(q, m)) {
            copy(last, sizeof last, q, m);
        }
        if (sent) {
            copy(relay, APRS_CALL_LEN, last, strlen(last));
        }
        q = e + 1;
    }
    *info = colon + 1;
    *info_n = n - (size_t)(colon + 1 - s);
    return true;
}

bool aprs_parse(const uint8_t *raw, size_t len, aprs_packet_t *out)
{
    memset(out, 0, sizeof *out);
    if (!has_header(raw, len) || len - 3 > APRS_INFO_MAX) {
        return false;
    }
    const char *info;
    size_t n;
    char dest[APRS_CALL_LEN] = "";
    if (!header((const char *)raw + 3, len - 3, out->from, dest, out->relay, &info, &n)) {
        return false;
    }
    if (n && info[0] == '}') {
        /* A packet inside a packet: a gateway sends on what came from
         * elsewhere. Its author is the one inside; the signal is the outer's. */
        char relay[APRS_CALL_LEN];
        char inner[APRS_CALL_LEN];
        const char *i2;
        size_t n2;
        if (header(info + 1, n - 1, inner, dest, relay, &i2, &n2)) {
            if (!out->relay[0]) {
                copy(out->relay, sizeof out->relay, out->from, strlen(out->from));
            }
            copy(out->from, sizeof out->from, inner, strlen(inner));
            info = i2;
            n = n2;
        }
    }
    while (n && (info[n - 1] == '\r' || info[n - 1] == '\n' || info[n - 1] == '\0')) {
        n--;
    }
    if (strcmp(out->relay, out->from) == 0) {
        out->relay[0] = '\0';
    }
    copy(out->name, sizeof out->name, out->from, strlen(out->from));
    out->hash = hash_add(hash_add(2166136261u, out->from, strlen(out->from) + 1), info, n);
    information(out, dest, info, n);
    return true;
}

/* --- symbols ---------------------------------------------------------------- */

aprs_sym_t aprs_symbol(char table, char code)
{
    /* Both tables, and the second's with a letter or a digit over it. */
    switch (code) {
    case '#': return APRS_SYM_DIGI;
    case '&': return APRS_SYM_IGATE;
    case '_': return APRS_SYM_WEATHER;
    case '-': return APRS_SYM_HOUSE;
    case '>':
    case 'k':
    case 'v': return code == 'k' && table == '/' ? APRS_SYM_TRUCK : APRS_SYM_CAR;
    case 'u': return APRS_SYM_TRUCK;
    case 's': return APRS_SYM_BOAT;
    case '^': return APRS_SYM_AIRCRAFT;
    default: break;
    }
    if (table != '/') {
        return code == 'a' && table == 'D' ? APRS_SYM_REPEATER : APRS_SYM_STATION; /* a D-Star one */
    }
    switch (code) {
    case 'r': return APRS_SYM_REPEATER;
    case '[': return APRS_SYM_PERSON;
    case 'b': return APRS_SYM_BIKE;
    case '<': return APRS_SYM_MOTORBIKE;
    case 'j':
    case 'P':
    case '!':
    case 'R':
    case 'U':
    case 'a': return APRS_SYM_CAR;
    case 'f': return APRS_SYM_TRUCK;
    case 'Y':
    case 'C': return APRS_SYM_BOAT;
    case '\'':
    case 'X':
    case 'g': return APRS_SYM_AIRCRAFT;
    case 'O': return APRS_SYM_BALLOON;
    case 'W': return APRS_SYM_WEATHER;
    default: return APRS_SYM_STATION;
    }
}

bool aprs_is_repeater(const aprs_packet_t *p)
{
    if (!(p->has & APRS_HAS_FREQ)) {
        return false;
    }
    if (aprs_symbol(p->table, p->code) == APRS_SYM_REPEATER) {
        return true;
    }
    if (p->kind != APRS_OBJECT) {
        return false; /* a car's "QRV 145.500MHz" is where it listens */
    }
    return p->has & APRS_HAS_SHIFT ? p->shift_hz != 0 : p->freq_in_name;
}
