#include "cs_logic.h"

#include <stdio.h>
#include <string.h>

/* ----------------------------------------------------- resistor colour code */

/* IEC 60062:2016. Tolerance in hundredths of a percent; -1: not a tolerance. */
static const int16_t TOL[CS_COLOURS] = {
    [CS_BLACK] = -1, [CS_BROWN] = 100, [CS_RED] = 200, [CS_ORANGE] = 5, [CS_YELLOW] = 2,
    [CS_GREEN] = 50, [CS_BLUE] = 25,   [CS_VIOLET] = 10, [CS_GREY] = 1, [CS_WHITE] = -1,
    [CS_GOLD] = 500, [CS_SILVER] = 1000,
};

/* Temperature coefficient in ppm/K; -1: not a coefficient. */
static const int16_t PPM[CS_COLOURS] = {
    [CS_BLACK] = 250, [CS_BROWN] = 100, [CS_RED] = 50, [CS_ORANGE] = 15, [CS_YELLOW] = 25,
    [CS_GREEN] = 20,  [CS_BLUE] = 10,   [CS_VIOLET] = 5, [CS_GREY] = 1,  [CS_WHITE] = -1,
    [CS_GOLD] = -1,   [CS_SILVER] = -1,
};

/* IEC 60063: E24 as two digits, E96 as three. */
static const uint8_t E24[24] = {
    10, 11, 12, 13, 15, 16, 18, 20, 22, 24, 27, 30, 33, 36, 39, 43, 47, 51, 56, 62, 68, 75, 82, 91,
};
static const uint16_t E96[96] = {
    100, 102, 105, 107, 110, 113, 115, 118, 121, 124, 127, 130, 133, 137, 140, 143,
    147, 150, 154, 158, 162, 165, 169, 174, 178, 182, 187, 191, 196, 200, 205, 210,
    215, 221, 226, 232, 237, 243, 249, 255, 261, 267, 274, 280, 287, 294, 301, 309,
    316, 324, 332, 340, 348, 357, 365, 374, 383, 392, 402, 412, 422, 432, 442, 453,
    464, 475, 487, 499, 511, 523, 536, 549, 562, 576, 590, 604, 619, 634, 649, 665,
    681, 698, 715, 732, 750, 768, 787, 806, 825, 845, 866, 887, 909, 931, 953, 976,
};

static int digit_bands(int n)
{
    return n == 4 ? 2 : 3;
}

cs_role_t cs_res_role(int n, int pos)
{
    const int nd = digit_bands(n);
    if (pos < nd) {
        return CS_ROLE_DIGIT;
    }
    if (pos == nd) {
        return CS_ROLE_MULT;
    }
    return pos == nd + 1 ? CS_ROLE_TOL : CS_ROLE_TCR;
}

int cs_res_tol_of(int colour)
{
    return colour >= 0 && colour < CS_COLOURS ? TOL[colour] : -1;
}

int cs_res_ppm_of(int colour)
{
    return colour >= 0 && colour < CS_COLOURS ? PPM[colour] : -1;
}

int cs_res_tol_colour(int tol)
{
    for (int c = 0; c < CS_COLOURS; c++) {
        if (TOL[c] == tol) {
            return c;
        }
    }
    return -1;
}

bool cs_res_allowed(int n, int pos, int colour)
{
    if (colour < 0 || colour >= CS_COLOURS) {
        return false;
    }
    switch (cs_res_role(n, pos)) {
    case CS_ROLE_DIGIT: return colour <= CS_WHITE && !(pos == 0 && colour == CS_BLACK);
    case CS_ROLE_MULT:  return true;
    case CS_ROLE_TOL:   return TOL[colour] >= 0;
    default:            return PPM[colour] >= 0;
    }
}

static int mult_exp(int colour)
{
    if (colour == CS_GOLD) {
        return -1;
    }
    return colour == CS_SILVER ? -2 : colour;
}

static void trim_zeros(uint32_t *mant, int *exp)
{
    while (*mant != 0 && *mant % 10 == 0) {
        *mant /= 10;
        (*exp)++;
    }
}

bool cs_res_decode(const int8_t *bands, int n, cs_res_t *out)
{
    if (n < 4 || n > CS_BANDS_MAX) {
        return false;
    }
    for (int i = 0; i < n; i++) {
        if (!cs_res_allowed(n, i, bands[i])) {
            return false;
        }
    }

    const int nd = digit_bands(n);
    uint32_t m = 0;
    for (int i = 0; i < nd; i++) {
        m = m * 10 + (uint32_t)bands[i];
    }
    out->mant = m;
    out->exp = mult_exp(bands[nd]);
    trim_zeros(&out->mant, &out->exp);
    out->tol = TOL[bands[nd + 1]];
    out->ppm = n == 6 ? PPM[bands[nd + 2]] : 0;
    return true;
}

static uint64_t pow10u(int e)
{
    uint64_t p = 1;
    while (e-- > 0) {
        p *= 10;
    }
    return p;
}

static int digits_of(uint64_t v)
{
    int k = 1;
    while (v >= 10) {
        v /= 10;
        k++;
    }
    return k;
}

bool cs_res_parse(const char *s, int unit_exp, uint32_t *mant, int *exp)
{
    uint64_t acc = 0;
    int sig = 0;
    int frac = 0;
    bool point = false, any = false;

    for (; *s; s++) {
        if (*s == '.') {
            if (point) {
                return false;
            }
            point = true;
            continue;
        }
        if (*s < '0' || *s > '9') {
            return false;
        }
        any = true;
        const int d = *s - '0';
        if (point) {
            frac++;
        }
        if (acc == 0 && d == 0) {
            continue;
        }
        if (++sig > 18) {
            return false;
        }
        acc = acc * 10 + (uint64_t)d;
    }
    if (!any || acc == 0) {
        return false;
    }

    int e = unit_exp - frac;
    while (acc % 10 == 0) {
        acc /= 10;
        e++;
    }
    if (acc > 999999999u) {
        return false;
    }
    *mant = (uint32_t)acc;
    *exp = e;
    return true;
}

cs_enc_t cs_res_encode(uint32_t mant, int exp, int n, int8_t *bands)
{
    const int nd = digit_bands(n);
    if (mant == 0) {
        return CS_ENC_RANGE;
    }

    const int k = digits_of(mant);
    uint64_t m = mant;
    int e = exp;
    bool rounded = false;

    if (k > nd) {
        const uint64_t div = pow10u(k - nd);
        m = mant / div;
        rounded = mant % div != 0;
        if ((mant % div) * 2 >= div) {
            m++;
        }
        e += k - nd;
        if (m == pow10u(nd)) {
            m /= 10;
            e++;
        }
    } else if (k < nd) {
        m = mant * pow10u(nd - k);
        e -= nd - k;
    }

    if (e < -2 || e > 9) {
        return CS_ENC_RANGE;
    }

    for (int i = nd - 1; i >= 0; i--) {
        bands[i] = (int8_t)(m % 10);
        m /= 10;
    }
    const int below_one = e == -1 ? CS_GOLD : CS_SILVER;
    bands[nd] = (int8_t)(e >= 0 ? e : below_one);
    return rounded ? CS_ENC_ROUNDED : CS_ENC_OK;
}

int cs_res_series(uint32_t mant)
{
    const int k = digits_of(mant);
    if (mant == 0 || k > 3) {
        return 0;
    }
    const uint32_t m3 = mant * (uint32_t)pow10u(3 - k);

    for (size_t i = 0; i < sizeof E24; i++) {
        if (E24[i] * 10u == m3) {
            return 24;
        }
    }
    for (size_t i = 0; i < sizeof E96 / sizeof E96[0]; i++) {
        if (E96[i] == m3) {
            return 96;
        }
    }
    return 0;
}

void cs_res_nearest(uint32_t mant, int exp, int series, uint32_t *out_mant, int *out_exp)
{
    const int k = digits_of(mant);
    const int decade = exp + k - 1;

    /* The value as a 6-digit number whose first digit is the decade's. */
    uint64_t v6;
    if (k <= 6) {
        v6 = (uint64_t)mant * pow10u(6 - k);
    } else {
        const uint64_t div = pow10u(k - 6);
        v6 = ((uint64_t)mant + div / 2) / div;
    }

    /* Candidates, ascending, as 6-digit numbers of the same decade: the top of
     * the decade below, the decade itself, the bottom of the one above. */
    const int count = series == 24 ? 24 : 96;
    uint64_t best_diff = UINT64_MAX;
    int best_dec = decade;
    uint32_t best_c = 100;

    for (int i = -1; i <= count; i++) {
        uint32_t c;
        int dec = decade;
        uint64_t cand;
        if (i < 0) {
            c = series == 24 ? E24[23] * 10u : E96[95];
            dec = decade - 1;
            cand = c * 100ull;
        } else if (i == count) {
            c = 100;
            dec = decade + 1;
            cand = c * 10000ull;
        } else {
            c = series == 24 ? E24[i] * 10u : E96[i];
            cand = c * 1000ull;
        }
        const uint64_t diff = cand > v6 ? cand - v6 : v6 - cand;
        if (diff < best_diff) {
            best_diff = diff;
            best_dec = dec;
            best_c = c;
        }
    }

    uint32_t m = best_c;
    int e = best_dec - 2;
    trim_zeros(&m, &e);
    *out_mant = m;
    *out_exp = e;
}

int cs_res_prefix(uint32_t mant, int exp)
{
    const int lead = exp + digits_of(mant) - 1;
    if (lead < 3) {
        return 0;
    }
    return lead >= 9 ? 3 : lead / 3;
}

void cs_fmt_scaled(uint64_t mant, int exp, int unit_exp, char *out, size_t out_len)
{
    char digits[24];
    char text[64];
    size_t n = 0;

    snprintf(digits, sizeof digits, "%llu", (unsigned long long)mant);
    const int len = (int)strlen(digits);
    const int shift = exp - unit_exp;

    if (mant == 0) {
        text[n++] = '0';
    } else if (shift >= 0) {
        memcpy(text, digits, (size_t)len);
        n = (size_t)len;
        for (int i = 0; i < shift && n < sizeof text - 1; i++) {
            text[n++] = '0';
        }
    } else {
        const int frac = -shift;
        char fr[48];
        int fl = 0;
        if (len > frac) {
            memcpy(text, digits, (size_t)(len - frac));
            n = (size_t)(len - frac);
            memcpy(fr, digits + len - frac, (size_t)frac);
            fl = frac;
        } else {
            text[n++] = '0';
            for (int i = 0; i < frac - len && fl < (int)sizeof fr - len; i++) {
                fr[fl++] = '0';
            }
            memcpy(fr + fl, digits, (size_t)len);
            fl += len;
        }
        while (fl > 0 && fr[fl - 1] == '0') {
            fl--;
        }
        if (fl > 0) {
            text[n++] = '.';
            memcpy(text + n, fr, (size_t)fl);
            n += (size_t)fl;
        }
    }
    text[n] = '\0';
    snprintf(out, out_len, "%s", text);
}

void cs_res_range(uint32_t mant, int exp, int tol, int unit_exp, char *lo, char *hi, size_t len)
{
    cs_fmt_scaled((uint64_t)mant * (uint64_t)(10000 - tol), exp - 4, unit_exp, lo, len);
    cs_fmt_scaled((uint64_t)mant * (uint64_t)(10000 + tol), exp - 4, unit_exp, hi, len);
}

/* ------------------------------------------------------------ Wi-Fi channels */

bool cs_wifi_width_ok(cs_band_t band, int width)
{
    switch (band) {
    case CS_B24: return width == 20 || width == 40;
    case CS_B5:  return width == 20 || width == 40 || width == 80 || width == 160;
    default:     return width == 20 || width == 40 || width == 80 || width == 160 || width == 320;
    }
}

int cs_wifi_centre(cs_band_t band, int ch)
{
    switch (band) {
    case CS_B24: return ch == 14 ? 2484 : 2407 + 5 * ch;
    case CS_B5:  return 5000 + 5 * ch;
    default:     return ch == 2 ? 5935 : 5950 + 5 * ch;
    }
}

static const uint8_t C5_20[] = {36,  40,  44,  48,  52,  56,  60,  64,  100, 104, 108, 112, 116,
                                120, 124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165};
static const uint8_t C5_40[] = {38, 46, 54, 62, 102, 110, 118, 126, 134, 142, 151, 159};
static const uint8_t C5_80[] = {42, 58, 106, 122, 138, 155};
static const uint8_t C5_160[] = {50, 114};

/* Adds the channel when it lies inside [min, max] MHz. */
static int add(cs_wifi_ch_t *out, int count, int max, cs_band_t band, int ch, int width, int min_mhz,
               int max_mhz)
{
    const int centre = cs_wifi_centre(band, ch);
    const int f_lo = centre - width / 2;
    const int f_hi = centre + width / 2;
    if (f_lo < min_mhz || f_hi > max_mhz || count >= max) {
        return count;
    }

    const int half = (width / 20 - 1) * 2;
    cs_wifi_ch_t *c = &out[count];
    c->ch = (uint16_t)ch;
    c->lo = (uint16_t)(ch - half);
    c->hi = (uint16_t)(ch + half);
    c->f_lo = (uint16_t)f_lo;
    c->f_hi = (uint16_t)f_hi;
    c->dfs = band == CS_B5 && f_hi > 5250 && f_lo < 5725;
    c->set = 0;
    if (width == 320) {
        c->set = ((ch - 31) / 32) % 2 == 0 ? 1 : 2;
    }
    return count + 1;
}

static int channels_5(int width, bool eu, cs_wifi_ch_t *out, int max)
{
    static const struct {
        int width;
        const uint8_t *list;
        size_t len;
    } PLAN[] = {{20, C5_20, sizeof C5_20}, {40, C5_40, sizeof C5_40}, {80, C5_80, sizeof C5_80},
        {160, C5_160, sizeof C5_160}};
    int n = 0;
    for (size_t p = 0; p < sizeof PLAN / sizeof PLAN[0]; p++) {
        for (size_t i = 0; PLAN[p].width == width && i < PLAN[p].len; i++) {
            n = add(out, n, max, CS_B5, PLAN[p].list[i], width, 5150, eu ? 5725 : 5835);
        }
    }
    return n;
}

static int channels_6(int width, bool eu, cs_wifi_ch_t *out, int max)
{
    const int lo = eu ? 5945 : 5925;
    const int hi = eu ? 6425 : 7125;
    int n = 0;
    /* Channel 2, the 20 MHz channel below channel 1, fits only the US band. */
    if (width == 20) {
        n = add(out, n, max, CS_B6, 2, 20, lo, hi);
    }
    /* 1, 3, 7 and 15: the middle of the first 20, 40, 80 and 160 MHz. */
    const int first = width == 320 ? 31 : width / 10 - 1;
    const int step = width == 320 ? 32 : width / 20 * 4;
    for (int ch = first; cs_wifi_centre(CS_B6, ch) + width / 2 <= hi; ch += step) {
        n = add(out, n, max, CS_B6, ch, width, lo, hi);
    }
    return n;
}

int cs_wifi_channels(cs_band_t band, int width, bool eu, cs_wifi_ch_t *out, int max)
{
    if (!cs_wifi_width_ok(band, width)) {
        return 0;
    }
    if (band == CS_B5) {
        return channels_5(width, eu, out, max);
    }
    if (band != CS_B24) {
        return channels_6(width, eu, out, max);
    }
    int n = 0;
    const int first = width == 20 ? 1 : 3;
    const int last = (eu ? 13 : 11) - (first - 1);
    for (int ch = first; ch <= last; ch++) {
        n = add(out, n, max, band, ch, width, 2400, 2484);
    }
    return n;
}

/* ---------------------------------------------------------------- frequencies */

uint32_t cs_pmr_hz(int n)
{
    return n >= 1 && n <= 16 ? 446006250u + 12500u * (uint32_t)(n - 1) : 0;
}

uint32_t cs_dpmr_hz(int n)
{
    return n >= 1 && n <= 32 ? 446003125u + 6250u * (uint32_t)(n - 1) : 0;
}

void cs_fmt_mhz(uint32_t hz, char *out, size_t out_len)
{
    char frac[8];
    snprintf(frac, sizeof frac, "%06u", (unsigned)(hz % 1000000u));
    int len = 6;
    while (len > 3 && frac[len - 1] == '0') {
        len--;
    }
    frac[len] = '\0';
    snprintf(out, out_len, "%u.%s", (unsigned)(hz / 1000000u), frac);
}
