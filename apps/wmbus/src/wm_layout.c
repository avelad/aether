/*
 * The manufacturers' own layouts (wm_layout.h). Each decoder follows the
 * wmbusmeters driver it is named for, field by field: its ixml grammar for
 * where the bytes are, its calculate formulas for what they mean, and its
 * lookups for the status flags, which keep wmbusmeters' names so that a
 * reading here can be compared with one from wmbusmeters.
 */
#include "wm_layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wm_aes.h"

#define MFCT(a, b, c) ((uint16_t)((((a) - 64) << 10) | (((b) - 64) << 5) | ((c) - 64)))

/* ----------------------------------------------------------------- helpers */

static uint32_t le16(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8);
}

static uint32_t le24(const uint8_t *b)
{
    return le16(b) | ((uint32_t)b[2] << 16);
}

static uint32_t le32(const uint8_t *b)
{
    return le24(b) | ((uint32_t)b[3] << 24);
}

static uint32_t be32(const uint8_t *b)
{
    return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
}

/* Two BCD digits as the drivers' formulas read them: (hi * 10) + lo. */
static uint32_t bcd2(uint8_t b)
{
    return (uint32_t)(b >> 4) * 10u + (b & 0x0Fu);
}

/* Eight BCD digits, least significant byte first; false when one is not a digit. */
static bool bcd8(const uint8_t *b, double *out)
{
    double v = 0;
    for (int i = 3; i >= 0; i--) {
        if ((b[i] >> 4) > 9 || (b[i] & 0x0F) > 9) {
            return false;
        }
        v = v * 100 + bcd2(b[i]);
    }
    *out = v;
    return true;
}

/* year * 10000 + month * 100 + day, or 0 for a date that cannot be. */
static uint32_t ymd(int year, uint32_t month, uint32_t day)
{
    if (year < 1900 || month < 1 || month > 12 || day < 1 || day > 31) {
        return 0;
    }
    return (uint32_t)year * 10000u + month * 100u + day;
}

/* Type G (EN 13757-3): day, month and year in two bytes. */
static uint32_t date_g(const uint8_t *d)
{
    return ymd(2000 + (int)(((d[0] & 0xE0u) >> 5) | ((d[1] & 0xF0u) >> 1)), d[1] & 0x0Fu, d[0] & 0x1Fu);
}

/* The date of a count of days since 1970-01-01 (H. Hinnant's civil_from_days). */
static uint32_t date_of_days(int64_t z)
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const uint32_t doe = (uint32_t)(z - era * 146097);
    const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const uint32_t mp = (5 * doy + 2) / 153;
    const uint32_t d = doy - (153 * mp + 2) / 5 + 1;
    const uint32_t m = mp < 10 ? mp + 3 : mp - 9;
    return ymd((int)(yoe + era * 400 + (m <= 2)), m, d);
}

/* Its inverse, for a date that is one. */
static int64_t days_of_date(uint32_t date)
{
    const int64_t m = date / 100 % 100, d = date % 100;
    const int64_t y = (int64_t)(date / 10000) - (m <= 2);
    const int64_t era = y / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static wm_record_t *rec(wm_frame_t *f, wm_quantity_t q, double v, uint32_t storage, wm_tag_t tag, uint8_t n)
{
    if (f->records >= WM_RECORDS_MAX) {
        return NULL;
    }
    wm_record_t *r = &f->rec[f->records++];
    memset(r, 0, sizeof *r);
    r->q = (uint8_t)q;
    r->value = v;
    r->storage = storage;
    r->tag = (uint8_t)tag;
    r->n = n;
    return r;
}

static void date_rec(wm_frame_t *f, uint32_t date, uint32_t storage, wm_tag_t tag, uint8_t n)
{
    if (date) {
        rec(f, WM_Q_DATE, date, storage, tag, n);
    }
}

static void datetime_rec(wm_frame_t *f, uint32_t date, uint32_t minutes, uint32_t storage, wm_tag_t tag)
{
    wm_record_t *r = date ? rec(f, WM_Q_DATETIME, date, storage, tag, 0) : NULL;
    if (r) {
        r->minutes = (uint16_t)minutes;
    }
}

/* ------------------------------------------------------------------ status */

/* The status is built the way wmbusmeters builds its "status" field: the
 * flags of each lookup (translatebits.cc, BitToString), the TPL status byte
 * (wmbus.cc, decodeTPLStatusByteWithMfct), sorted, without duplicates and
 * without "OK"; "OK" when nothing is left. */
typedef struct {
    uint32_t bit;
    const char *name;
} flag_t;

typedef struct {
    int n;
    char w[16][48];
} words_t;

static void word(words_t *w, const char *s)
{
    if (!s[0] || strcmp(s, "OK") == 0) {
        return;
    }
    for (int i = 0; i < w->n; i++) {
        if (strcmp(w->w[i], s) == 0) {
            return;
        }
    }
    if (w->n < (int)(sizeof w->w / sizeof *w->w)) {
        snprintf(w->w[w->n++], sizeof w->w[0], "%s", s);
    }
}

/* BitToString: each listed bit that is set, in the map's order, clears the
 * bits it names; what is left shows as <rule>_<hex>. */
static void bits(words_t *w, uint32_t v, uint32_t mask, const flag_t *map, size_t n, const char *rule)
{
    v &= mask;
    for (size_t i = 0; i < n; i++) {
        if (v & map[i].bit & mask) {
            word(w, map[i].name);
            v &= ~map[i].bit;
        }
    }
    if (v) {
        char s[48];
        snprintf(s, sizeof s, "%s_%lX", rule, (unsigned long)v);
        word(w, s);
    }
}

/* The TPL status byte: bits 0-4 are EN 13757-7's, 5-7 the manufacturer's. */
static void tpl_words(words_t *w, uint8_t sts, const flag_t *vendor, size_t nv)
{
    static const struct {
        uint8_t mask, value;
        const char *name;
    } STD[] = {
        {0x03, 0x01, "BUSY"},          {0x03, 0x02, "ERROR"},           {0x03, 0x03, "ALARM"},
        {0x04, 0x04, "POWER_LOW"},     {0x08, 0x08, "PERMANENT_ERROR"}, {0x10, 0x10, "TEMPORARY_ERROR"},
    };
    for (size_t i = 0; i < sizeof STD / sizeof *STD; i++) {
        if ((sts & STD[i].mask) == STD[i].value) {
            word(w, STD[i].name);
        }
    }
    if (sts & 0xE0) {
        if (vendor) {
            bits(w, sts & 0xE0u, 0xE0, vendor, nv, "TPL_STS");
        } else {
            char s[24];
            snprintf(s, sizeof s, "TPL_STS_%u", (unsigned)(sts & 0xE0));
            word(w, s);
        }
    }
}

static int word_cmp(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

static void status_set(wm_frame_t *f, words_t *w)
{
    qsort(w->w, (size_t)w->n, sizeof w->w[0], word_cmp);
    size_t o = 0;
    f->status[0] = '\0';
    for (int i = 0; i < w->n && o < sizeof f->status; i++) {
        o += (size_t)snprintf(f->status + o, sizeof f->status - o, "%s%s", o ? " " : "", w->w[i]);
    }
    if (!f->status[0]) {
        snprintf(f->status, sizeof f->status, "OK");
    }
}

#define N(a) (sizeof(a) / sizeof *(a))

/* ------------------------------------------------------------------ Apator */

/* apator08, apator172: a counter of thirds, litres for one and m3 for the other. */
static void apator_thirds(wm_frame_t *f, const uint8_t *d, size_t n, double unit)
{
    if (n >= 4) {
        rec(f, WM_Q_VOLUME, le32(d) / 3.0 * unit, 0, WM_TAG_NONE, 0);
    }
}

/* Apator's date: day in bits 0-4, month in 5-8, years since 2000 from bit 9. */
static uint32_t apator_date(uint32_t raw, uint32_t years)
{
    return ymd(2000 + (int)((raw >> 9) % years), (raw >> 5) % 16, raw % 32);
}

/* E-ITN's frame, after one of its three openings: as it is, after an A0, or
 * after a count of bytes to skip and an A0. */
static const uint8_t *eitn_frame(const uint8_t *d, size_t n, size_t len)
{
    if (n == len) {
        return d;
    }
    if (n == len + 1 && d[0] == 0xA0) {
        return d + 1;
    }
    if (n >= 2 && d[0] <= 0x0F && n == 2u + d[0] + len && d[1 + d[0]] == 0xA0) {
        return d + 2 + d[0];
    }
    return NULL;
}

/* Apator's E-ITN temperatures: whole degrees in the high byte, 1/256 in the low. */
static double eitn_temp(uint32_t raw)
{
    return (double)(raw >> 8) + (raw % 256) / 256.0;
}

static void eitn(wm_frame_t *f, const uint8_t *d0, size_t n)
{
    const uint8_t *d = eitn_frame(d0, n, 15);
    if (!d) {
        return;
    }
    const uint32_t esb = le16(d + 5);
    rec(f, WM_Q_HCA, le16(d + 7), 0, WM_TAG_NONE, 0);
    rec(f, WM_Q_HCA, le16(d + 3), 0, WM_TAG_TARGET, 0);
    date_rec(f, apator_date(le16(d + 9), 32), 0, WM_TAG_NONE, 0);
    date_rec(f, apator_date(160u * 256u + d[0], 32), 0, WM_TAG_SEASON, 0);
    if (esb) {
        date_rec(f, apator_date(esb, 32), 0, WM_TAG_TAMPER, 0);
    }
    rec(f, WM_Q_EXT_TEMP, eitn_temp(le16(d + 13)), 0, WM_TAG_NONE, 0);
    rec(f, WM_Q_EXT_TEMP, eitn_temp(le16(d + 11)), 0, WM_TAG_TARGET, 0);
    static const flag_t SEAL[] = {{0xFFFF, "SEAL_BROKEN"}};
    words_t w = {0};
    bits(&w, esb, 0xFFFF, SEAL, N(SEAL), "STATUS");
    status_set(f, &w);
}

static void eitn40(wm_frame_t *f, const uint8_t *d0, size_t n)
{
    const uint8_t *d = eitn_frame(d0, n, 54);
    if (!d) {
        return;
    }
    rec(f, WM_Q_HCA, le16(d + 40), 0, WM_TAG_NONE, 0);
    rec(f, WM_Q_HCA, le16(d + 42), 0, WM_TAG_TARGET, 0);
    rec(f, WM_Q_FLOW_TEMP, (int16_t)le16(d + 4) / 16.0, 0, WM_TAG_NONE, 0);
    rec(f, WM_Q_EXT_TEMP, (int16_t)le16(d + 6) / 16.0, 0, WM_TAG_NONE, 0);
    date_rec(f, apator_date(le16(d + 48), 128), 0, WM_TAG_NONE, 0);
    date_rec(f, apator_date(le16(d + 2), 32), 0, WM_TAG_SEASON, 0);
    rec(f, WM_Q_HCA, le16(d + 44), 0, WM_TAG_YEARS_AGO, 2);
    rec(f, WM_Q_HCA, le16(d + 46), 0, WM_TAG_YEARS_AGO, 3);
    rec(f, WM_Q_HCA, le16(d + 8), 0, WM_TAG_MONTHS_AGO, 0);
    for (int i = 1; i <= 15; i++) {
        rec(f, WM_Q_HCA, le16(d + 8 + 2 * i), 0, WM_TAG_MONTHS_AGO, (uint8_t)i);
    }
    static const flag_t SEAL[] = {
        {0x0001, "SENSOR_RADIATOR_OPEN"}, {0x0002, "SENSOR_RADIATOR_SHORT"}, {0x0004, "SENSOR_ROOM_OPEN"},
        {0x0008, "SENSOR_ROOM_SHORT"},    {0x0010, "LOW_BATTERY"},           {0x0020, "EEPROM_ERROR"},
        {0x0040, "OPTICAL_TAMPER"},       {0xFFFF, "SEAL_BROKEN"},
    };
    words_t w = {0};
    bits(&w, le16(d + 52), 0xFFFF, SEAL, N(SEAL), "STATUS");
    status_set(f, &w);
}

/* NA-1: the access number, a frame status, and 16 bytes of AES-CBC with the
 * mode 5 IV (transform tpl_aes_cbc_iv,2,16,0). The first plaintext byte is
 * always 2F, which tells a right key from a wrong one; without the meter's
 * key the factory's (all zeros) is tried. */
static void na1(wm_frame_t *f, const uint8_t *d, size_t n, const uint8_t *key)
{
    if (n < 18) {
        return;
    }
    static const uint8_t FACTORY[16] = {0};
    const uint8_t *keys[2] = {key, FACTORY};
    uint8_t p[16];
    int used = -1;
    for (int k = 0; k < 2 && used < 0; k++) {
        if (!keys[k]) {
            continue;
        }
        uint8_t iv[16];
        iv[0] = (uint8_t)f->m;
        iv[1] = (uint8_t)(f->m >> 8);
        memcpy(iv + 2, f->a, 6);
        memset(iv + 8, d[0], 8);
        wm_aes_t aes;
        wm_aes_init(&aes, keys[k]);
        wm_aes_cbc_decrypt(&aes, iv, d + 2, p, 16);
        if (p[0] == 0x2F) {
            used = k;
        }
    }
    if (used < 0) {
        f->sec = key ? WM_BAD_KEY : WM_ENCRYPTED;
        return;
    }
    f->sec = used == 0 ? WM_DECRYPTED : WM_PLAIN;
    const uint32_t packed = le32(p + 1);
    static const double MULT[4] = {1, 10, 100, 1000};
    const double mult = MULT[(packed >> 4) & 3];
    const double total = ((double)(packed >> 8) * 16 + (packed & 0x0F)) * mult / 1000.0;
    const uint32_t secs = le32(p + 5);
    const uint32_t age_h = (uint32_t)(p[10] >> 2) * 256u + p[9];
    const uint32_t delta = ((uint32_t)p[13] << 18) + ((uint32_t)p[12] << 10) + ((uint32_t)p[11] << 2) + (p[10] & 3u);
    const int64_t then = (int64_t)secs - (int64_t)age_h * 3600;
    rec(f, WM_Q_VOLUME, total, 0, WM_TAG_NONE, 0);
    datetime_rec(f, date_of_days(10957 + secs / 86400), secs % 86400 / 60, 0, WM_TAG_NONE);
    rec(f, WM_Q_VOLUME, total - delta * mult / 1000.0, 0, WM_TAG_TARGET, 0);
    if (then >= 0) {
        datetime_rec(f, date_of_days(10957 + then / 86400), (uint32_t)(then % 86400 / 60), 0, WM_TAG_TARGET);
    }
    static const flag_t CUR[] = {
        {0x80, "MINIMUM_FLOW"}, {0x40, "MAXIMUM_FLOW"},        {0x20, "REVERSE_FLOW"},   {0x10, "MEASUREMENT_UNCHANGED"},
        {0x08, "LEAK"},         {0x04, "DEVICE_DISCONNECTED"}, {0x02, "MAGNETIC_FIELD"}, {0x01, "BATTERY_LOW"},
    };
    words_t w = {0};
    bits(&w, p[14], 0xFF, CUR, N(CUR), "CURRENT_STATUS_FLAGS");
    status_set(f, &w);
}

/* AT-WMBUS-16-2: after the byte that opens it (DIF 0F), the date and time,
 * a status, then fields each opened by a tag, then FF padding and a
 * checksum. A tag this does not know, or a tail that is not one, and the
 * frame is not read at all (the grammar does not match). */
static int apator162_len(uint8_t tag)
{
    if (tag >= 0x70 && tag <= 0x7C) {
        return 1 + 4 + 4 * (tag - 0x70);
    }
    if (tag >= 0xB6 && tag <= 0xBF) {
        return 3;
    }
    if (tag >= 0xC0 && tag <= 0xC7) {
        return 3;
    }
    switch (tag) {
    case 0x00: return 4;
    case 0x01: return 3;
    case 0x10: return 4;
    case 0x11: return 2;
    case 0x40: return 6;
    case 0x41: return 2;
    case 0x42: return 4;
    case 0x43: return 2;
    case 0x44: return 3;
    case 0x80:
    case 0x81:
    case 0x82:
    case 0x83:
    case 0x84:
    case 0x86:
    case 0x87: return 10;
    case 0x85:
    case 0x88:
    case 0x8F: return 11;
    case 0x8A: return 9;
    case 0x8B:
    case 0x8C: return 6;
    case 0x8E: return 7;
    case 0xA0:
    case 0xA1:
    case 0xA4: return 4;
    case 0xA2:
    case 0xA5:
    case 0xA9:
    case 0xAF: return 1;
    case 0xA3: return 7;
    case 0xA6: return 3;
    case 0xA7:
    case 0xA8:
    case 0xAA:
    case 0xAB:
    case 0xAC:
    case 0xAD: return 2;
    case 0xB0: return 5;
    case 0xB1:
    case 0xB3: return 8;
    case 0xB2:
    case 0xB5: return 16;
    case 0xB4: return 2;
    case 0xD0:
    case 0xD3: return 3;
    case 0xF0: return 4;
    default: return -1;
    }
}

/* The tail: a checksum (two bytes, not FF FF), alone or after FF padding and
 * then perhaps two more bytes. */
static bool apator162_tail(const uint8_t *t, size_t n)
{
    if (n == 2) {
        return !(t[0] == 0xFF && t[1] == 0xFF);
    }
    if (n < 3 || t[0] != 0xFF) {
        return false;
    }
    for (size_t pad = 1; pad < n; pad++) {
        if (t[pad - 1] != 0xFF) {
            return false;
        }
        const size_t rest = n - pad;
        if ((rest == 2 || rest == 4) && !(t[pad] == 0xFF && t[pad + 1] == 0xFF)) {
            return true;
        }
    }
    return false;
}

static void apator162(wm_frame_t *f, const uint8_t *d, size_t n)
{
    if (n < 7) {
        return;
    }
    bool has_total = false, has_days = false;
    uint32_t total = 0, days = 0;
    const uint8_t *hist = NULL; /* the last 7x field: target, then h1.. */
    int hist_n = 0;
    size_t p = 7;
    for (;;) {
        const size_t rest = n - p;
        if (rest == 2 || (rest > 0 && d[p] == 0xFF)) {
            if (!apator162_tail(d + p, rest)) {
                return;
            }
            break;
        }
        if (rest == 0) {
            return;
        }
        const uint8_t tag = d[p];
        const int len = apator162_len(tag);
        if (len < 0 || (size_t)len + 1 > rest) {
            return;
        }
        const uint8_t *v = d + p + 1;
        if (tag == 0x10) {
            total = le32(v);
            has_total = true;
        } else if (tag == 0x43) {
            days = le16(v);
            has_days = true;
        } else if (tag >= 0x70 && tag <= 0x7C) {
            hist = v + 1;
            hist_n = tag - 0x70;
        }
        p += 1 + (size_t)len;
    }
    const uint32_t raw = le32(d);
    uint32_t date = ymd(2000 + (int)((raw >> 24) & 31), (raw >> 16) & 15, (raw >> 8) & 31);
    uint32_t minutes = ((raw & 255) >> 3) * 60 + ((raw & 7) << 3) + (((raw >> 8) & 255) >> 5);
    if (date && minutes >= 1440) {
        date = date_of_days(days_of_date(date) + 1); /* hours run to 31: 28 is 4 the next day */
        minutes -= 1440;
    }
    datetime_rec(f, date, minutes, 0, WM_TAG_NONE);
    if (has_total) {
        rec(f, WM_Q_VOLUME, total / 1000.0, 0, WM_TAG_NONE, 0);
    }
    if (hist) {
        rec(f, WM_Q_VOLUME, le32(hist) / 1000.0, 0, WM_TAG_TARGET, 0);
        for (int i = 1; i <= hist_n; i++) {
            rec(f, WM_Q_VOLUME, le32(hist + 4 * i) / 1000.0, 0, WM_TAG_MONTHS_AGO, (uint8_t)(i + 1));
        }
    }
    if (has_days) {
        rec(f, WM_Q_DAYS, days, 0, WM_TAG_OPERATING, 0);
    }
}

/* -------------------------------------------------------------------- BFW */

/* 240 Radio: after 2F 2F and two bytes, the last period's and this one's
 * units big-endian, two bytes, eighteen months of history packed two by
 * two in three bytes (oldest first), and the date in BCD. */
static void bfw240(wm_frame_t *f, const uint8_t *d, size_t n)
{
    if (n < 40) {
        return;
    }
    rec(f, WM_Q_HCA, d[6] * 256u + d[7], 0, WM_TAG_NONE, 0);
    rec(f, WM_Q_HCA, d[4] * 256u + d[5], 0, WM_TAG_TARGET, 0);
    for (int k = 1; k <= 18; k++) {
        const uint8_t *t = d + 10 + 3 * (8 - (k - 1) / 2);
        const uint32_t v = (k & 1) ? (t[1] & 0x0Fu) * 256u + t[2] : (uint32_t)(t[1] >> 4) * 256u + t[0];
        rec(f, WM_Q_HCA, v, 0, WM_TAG_MONTHS_AGO, (uint8_t)k);
    }
    date_rec(f, ymd(2000 + (int)bcd2(d[39]), bcd2(d[38]), bcd2(d[37])), 0, WM_TAG_NONE, 0);
}

/* ----------------------------------------------------------------- Techem */

/* FM Radio 4: a byte, the target date (packed like Techem's last period),
 * the target, the meter's date (Techem's current packing, no year) and the
 * total, both in 1/10 m3. */
static void fmradio4(wm_frame_t *f, const uint8_t *d, size_t n)
{
    if (n < 9) {
        return;
    }
    const uint32_t t = le16(d + 1);
    const uint32_t m = le16(d + 5);
    const uint32_t td = t & 31, tm = (t >> 5) & 15;
    const int ty = 2000 + (int)(t >> 9);
    const uint32_t md = (m >> 4) & 31, mm = (m >> 9) & 15;
    const int my = ty + (mm < tm || (mm == tm && md < td));
    rec(f, WM_Q_VOLUME, le16(d + 7) / 10.0, 0, WM_TAG_NONE, 0);
    rec(f, WM_Q_VOLUME, le16(d + 3) / 10.0, 0, WM_TAG_TARGET, 0);
    date_rec(f, ymd(ty, tm, td), 0, WM_TAG_TARGET, 0);
    date_rec(f, ymd(my, mm, md), 0, WM_TAG_NONE, 0);
}

/* -------------------------------------------------------------------- GWF */

static void gwf(wm_frame_t *f)
{
    const uint8_t *d = f->data + f->mfct_at;
    const size_t n = f->mfct_len;
    words_t w = {0};
    if (n >= 1 && d[0] != 0x01) {
        bits(&w, d[0], 0xFF, NULL, 0, "UNKNOWN_MFCT_STATUS");
    } else if (n >= 3) {
        static const flag_t GWF[] = {
            {0x02, "CONTINUOUS_FLOW"}, {0x08, "BROKEN_PIPE"}, {0x20, "BATTERY_LOW"}, {0x40, "BACKFLOW"},
        };
        bits(&w, d[1], 0xFF, GWF, N(GWF), "MFCT_FLAGS");
        rec(f, WM_Q_YEARS, (d[2] / 8) * 0.5, 0, WM_TAG_BATTERY, 0);
    }
    tpl_words(&w, f->sts, NULL, 0);
    status_set(f, &w);
}

/* ---------------------------------------------------------------- BMETERS */

/* Hydroclima v2: after DIF 0F, frame 10 or 11 (frame_v10, frame_v11). */
static void hydroclima2(wm_frame_t *f)
{
    const uint8_t *d = f->data + f->mfct_at;
    const size_t n = f->mfct_len;
    words_t w = {0};
    static const flag_t ERR[] = {
        {0x0001, "NOT_CONFIGURED"},       {0x0002, "VERIFICATION_PENDING"}, {0x0100, "TAMPERING"},
        {0x0200, "HEATER_TEMPERATURE_OUT_OF_RANGE"}, {0x0400, "HEATER_TEMPERATURE_LOW"},
        {0x0800, "CONSUMPTION_OVERFLOW"}, {0x2000, "OSCILLATOR_ERROR"},     {0x8000, "POWER_FAILURE"},
    };
#define T100(o) ((int16_t)le16(d + (o)) / 100.0)
    if (n == 24 && d[0] == 0x10) {
        bits(&w, le16(d + 1), 0xFFFF, ERR, N(ERR), "ERROR_FLAGS");
        rec(f, WM_Q_EXT_TEMP, T100(7), 0, WM_TAG_NONE, 0);
        wm_record_t *r = rec(f, WM_Q_EXT_TEMP, T100(9), 0, WM_TAG_NONE, 0);
        if (r) {
            r->function = 1;
        }
        rec(f, WM_Q_EXT_TEMP, T100(15), 0, WM_TAG_MONTHS_AGO, 1);
        rec(f, WM_Q_FLOW_TEMP, T100(17), 0, WM_TAG_MONTHS_AGO, 1);
        rec(f, WM_Q_HCA, le24(d + 21), 0, WM_TAG_TOTAL, 0);
    } else if (n == 47 && d[0] == 0x11) {
        bits(&w, le16(d + 1), 0xFFFF, ERR, N(ERR), "ERROR_FLAGS");
        rec(f, WM_Q_FLOW_TEMP, T100(9), 0, WM_TAG_NONE, 0);
        rec(f, WM_Q_EXT_TEMP, T100(11), 0, WM_TAG_NONE, 0);
        wm_record_t *r = rec(f, WM_Q_EXT_TEMP, T100(13), 0, WM_TAG_NONE, 0);
        if (r) {
            r->function = 1;
        }
        rec(f, WM_Q_FLOW_TEMP, T100(17), 0, WM_TAG_MONTHS_AGO, 1);
        rec(f, WM_Q_EXT_TEMP, T100(19), 0, WM_TAG_MONTHS_AGO, 1);
        for (int i = 0; i < 4; i++) {
            rec(f, WM_Q_HCA, le16(d + 21 + 2 * i), 2u + (uint32_t)i, WM_TAG_NONE, 0);
        }
        for (int i = 0; i < 3; i++) {
            if (le16(d + 29 + 2 * i) != 0x8000) { /* no value */
                rec(f, WM_Q_EXT_TEMP, T100(29 + 2 * i), 2u + (uint32_t)i, WM_TAG_NONE, 0);
            }
        }
        rec(f, WM_Q_HCA, le24(d + 44), 0, WM_TAG_TOTAL, 0);
    }
#undef T100
    static const flag_t GROUPS[] = {{0x20, "EVENT_GROUP_A"}, {0x40, "EVENT_GROUP_B"}, {0x80, "EVENT_GROUP_C"}};
    tpl_words(&w, f->sts, GROUPS, N(GROUPS));
    status_set(f, &w);
}

/* Hydroclima v3/v4: 16-bit words scrambled with the meter's address and a
 * table row the frame's seed picks (hydroclimav34.xmq's calculate rules). */
static void hydroclima34(wm_frame_t *f, const uint8_t *b, size_t n)
{
    if (n < 13 || b[9] != 0x78 || b[10] != 0x0F) {
        return;
    }
    size_t k_at;
    if (b[12] == 0x13) {
        k_at = 43;
    } else if (b[12] == 0x12) {
        k_at = 41;
    } else {
        return; /* short frame (17): no values */
    }
    if (n < k_at + 2) {
        return;
    }
    static const uint32_t ROW[16] = {
        2641, 2591, 28160, 5283, 39804, 56424, 5228, 65303, 10694, 39854, 56477, 14183, 57667, 57823, 28745, 19734,
    };
    const uint32_t k_raw = le16(b + k_at);
    const uint32_t u = le16(b + 19), tu = le16(b + 21), c = le16(b + 23), tc = le16(b + 25);
    if (k_raw + u + c == 0) {
        return;
    }
    const uint32_t k = ROW[b[11] & 15];
    const uint32_t a = ((uint32_t)(b[3] ^ b[6]) << 8) | (uint32_t)(b[4] ^ b[5]);
    const uint32_t d = (k_raw + 65536u - ((((((2048u + a) % 65536u) ^ k) + 723u) % 65536u) ^ 31454u)) % 65536u;
#define VAL(x) ((double)((((((((((x) + 65536u - d) % 65536u) ^ 31454u) + 64813u) % 65536u) ^ k) + 65536u - a) % 65536u)))
    rec(f, WM_Q_HCA, VAL(c) / 10.0, 0, WM_TAG_NONE, 0);
    rec(f, WM_Q_HCA, VAL(u) / 10.0, 0, WM_TAG_TARGET, 0);
    rec(f, WM_Q_EXT_TEMP, VAL(tc) / 100.0, 0, WM_TAG_NONE, 0);
    rec(f, WM_Q_EXT_TEMP, VAL(tu) / 100.0, 0, WM_TAG_TARGET, 0);
#undef VAL
}

/* Hydrodigit: after DIF 0F, a byte saying which fields follow, in this
 * order: battery, fraud date, leak date, backflow, twelve months. */
static void hydrodigit(wm_frame_t *f)
{
    const uint8_t *d = f->data + f->mfct_at;
    const size_t n = f->mfct_len;
    if (n < 1) {
        return;
    }
    const uint8_t c = d[0];
    const size_t need = 1 + ((c & 0x01) ? 1 : 0) + ((c & 0x02) ? 3 : 0) + ((c & 0x80) ? 3 : 0) + ((c & 0x04) ? 4 : 0) +
                        ((c & 0x10) ? 36 : 0);
    if (n < need) {
        return;
    }
    words_t w = {0};
    size_t p = 1;
    if (c & 0x01) {
        static const double VOLTS[16] = {3.7, 1.9, 2.1, 2.2, 2.3, 2.4, 2.5, 2.65, 2.8, 2.9, 3.05, 3.2, 3.35, 3.5, 3.7, 3.7};
        rec(f, WM_Q_VOLTAGE, VOLTS[d[p] & 15], 0, WM_TAG_BATTERY, 0);
        p += 1;
    }
    if (c & 0x02) {
        date_rec(f, ymd(2000 + (int)bcd2(d[p]), d[p + 1] & 15u, bcd2(d[p + 2])), 0, WM_TAG_TAMPER, 0);
        static const flag_t FRAUD[] = {
            {0x80, "MAGNETIC_FRAUD_ATTEMPT"}, {0x40, "SENSOR_FRAUD_ATTEMPT"}, {0x20, "MODULE_REMOVED"},
        };
        bits(&w, d[p + 1], 0xE0, FRAUD, N(FRAUD), "FRAUD_TYPE");
        p += 3;
    }
    if (c & 0x80) {
        date_rec(f, ymd(2000 + (int)bcd2(d[p]), bcd2(d[p + 1]), bcd2(d[p + 2])), 0, WM_TAG_LEAK, 0);
        p += 3;
    }
    if (c & 0x04) {
        rec(f, WM_Q_VOLUME, le32(d + p) / 1000.0, 0, WM_TAG_BACKFLOW, 0);
        p += 4;
    }
    if (c & 0x10) {
        for (int i = 0; i < 12; i++) {
            const uint32_t v = le24(d + p + 3 * (size_t)i);
            rec(f, WM_Q_VOLUME, v < 10000000u ? v / 100.0 : 0, 0, WM_TAG_MONTH, (uint8_t)(i + 1));
        }
    }
    status_set(f, &w);
}

/* RFM-TX1: the total's four BCD bytes, each scrambled with the access number
 * and a table row the access number picks; the date and time in clear BCD. */
static void rfmtx1(wm_frame_t *f, const uint8_t *b, size_t n)
{
    if (n < 33) {
        return;
    }
    static const uint8_t T[4][16] = {
        {122, 112, 185, 121, 7, 50, 156, 180, 10, 240, 22, 12, 74, 119, 189, 57},
        {16, 19, 11, 7, 154, 161, 126, 196, 206, 5, 152, 201, 72, 46, 120, 111},
        {26, 34, 142, 74, 203, 57, 96, 128, 25, 165, 17, 125, 228, 138, 87, 40},
        {10, 19, 153, 22, 105, 14, 153, 163, 3, 134, 94, 162, 31, 232, 140, 5},
    };
    const uint8_t key = b[10];
    double total = 0, scale = 1;
    for (int i = 0; i < 4; i++) {
        total += bcd2((uint8_t)(b[16 + i] ^ key ^ T[i][key & 15])) * scale;
        scale *= 100;
    }
    rec(f, WM_Q_VOLUME, total / 1000.0, 0, WM_TAG_NONE, 0);
    datetime_rec(f, ymd(2000 + (int)bcd2(b[32]), bcd2(b[31]), bcd2(b[30])), bcd2(b[29]) * 60 + bcd2(b[28]), 0,
        WM_TAG_NONE);
}

/* ------------------------------------------------------------------ Diehl */

static bool diehl(uint16_t m)
{
    return m == MFCT('D', 'M', 'E') || m == MFCT('E', 'W', 'T') || m == MFCT('H', 'Y', 'D') || m == MFCT('S', 'A', 'P') ||
           m == MFCT('S', 'P', 'L');
}

/* PRIOS (CI A0..A7, and B1..B3 scrambled) from a Diehl meter that sends one. */
static bool prios(const wm_frame_t *f)
{
    return diehl(f->m) && (f->c == 0x44 || f->c == 0x46) &&
           ((f->ci >= 0xA0 && f->ci <= 0xA7) || (f->ci >= 0xB1 && f->ci <= 0xB3));
}

void wm_layout_diehl_address(wm_frame_t *f)
{
    if (!prios(f)) {
        return;
    }
    f->addr_own = true;
    f->addr_m = f->m;
    if (f->m == MFCT('S', 'A', 'P') && f->ci <= 0xA7) {
        /* The version byte is part of a 5-byte number; the type is a water meter's. */
        memcpy(f->addr, f->a, 4);
        f->addr[4] = 0x00;
        f->addr[5] = 0x07;
    } else {
        memcpy(f->addr, f->a + 2, 4);
        f->addr[4] = f->a[0];
        f->addr[5] = f->a[1];
    }
}

/* Diehl's keys for its LFSR: two 32-bit halves XORed. */
static uint32_t diehl_key(const uint8_t k[8])
{
    return be32(k) ^ be32(k + 4);
}

/* decodeDiehlLfsr with the first-byte check (0x4B): the bytes after the
 * frame's 15th (L at 0) XORed with an LFSR seeded from the key, the link
 * address as sent, and the CI and the three bytes after it. */
static bool diehl_lfsr(const uint8_t *b, size_t n, uint32_t key, uint8_t *out)
{
    key ^= be32(b + 1);  /* manufacturer, address 0-1 */
    key ^= be32(b + 5);  /* address 2-5 */
    key ^= be32(b + 9);  /* CI and three more */
    for (size_t i = 14; i < n; i++) {
        for (int j = 0; j < 8; j++) {
            const uint32_t bit = ((key >> 1) ^ (key >> 2) ^ (key >> 11) ^ (key >> 31)) & 1u;
            key = (key << 1) | bit;
        }
        out[i - 14] = (uint8_t)(b[i] ^ (key & 0xFF));
        if (i == 14 && out[0] != 0x4B) {
            return false;
        }
    }
    return true;
}

static void izar(wm_frame_t *f, const uint8_t *b, size_t n, const uint8_t *key)
{
    if (!prios(f) || n < 15) {
        return;
    }
    static const uint8_t K1[8] = {0x39, 0xBC, 0x8A, 0x10, 0xE6, 0x6D, 0x83, 0xF8};
    static const uint8_t K2[8] = {0x51, 0x72, 0x89, 0x10, 0xE6, 0x6D, 0x83, 0xF8};
    uint32_t keys[2];
    int nk = 0;
    if (key) {
        keys[nk++] = diehl_key(key);
    } else {
        keys[nk++] = diehl_key(K1);
        keys[nk++] = diehl_key(K2);
    }
    uint8_t dec[WM_FRAME_MAX];
    bool ok = false;
    for (int i = 0; i < nk && !ok; i++) {
        ok = diehl_lfsr(b, n, keys[i], dec);
    }
    if (!ok) {
        f->sec = key ? WM_BAD_KEY : WM_ENCRYPTED;
        return;
    }
    f->sec = key ? WM_DECRYPTED : WM_PLAIN;
    const size_t size = n - 14;
    if (size != 5 && size < 11) {
        return; /* neither with_billing nor without_billing */
    }
    const uint32_t alarms = le24(b + 10);
    rec(f, WM_Q_VOLUME, le32(dec + 1) / 1000.0, 0, WM_TAG_NONE, 0);
    if (size >= 11) {
        rec(f, WM_Q_VOLUME, le32(dec + 5) / 1000.0, 0, WM_TAG_TARGET, 0);
        const uint32_t raw = le16(dec + 9);
        int yoff = (int)((((raw >> 8) & 0xF0) >> 1) + ((raw >> 5) % 8));
        if (yoff > 80) {
            yoff -= 100;
        }
        date_rec(f, ymd(2000 + yoff, (raw >> 8) % 16, raw % 32), 0, WM_TAG_TARGET, 0);
    }
    rec(f, WM_Q_YEARS, ((alarms >> 8) & 31) * 0.5, 0, WM_TAG_BATTERY, 0);
    rec(f, WM_Q_SECONDS, (double)(1u << ((alarms & 15) + 2)), 0, WM_TAG_TX_PERIOD, 0);
    static const flag_t ALARMS[] = {
        {0x008000, "LEAKAGE"},          {0x002000, "METER_BLOCKED"},     {0x800000, "BACK_FLOW"},
        {0x400000, "UNDERFLOW"},        {0x200000, "OVERFLOW"},          {0x100000, "SUBMARINE"},
        {0x080000, "SENSOR_FRAUD"},     {0x020000, "MECHANICAL_FRAUD"},  {0x004000, "PREV_LEAKAGE"},
        {0x040000, "PREV_SENSOR_FRAUD"}, {0x010000, "PREV_MECHANICAL_FRAUD"},
    };
    words_t w = {0};
    bits(&w, alarms, 0xFFE000, ALARMS, N(ALARMS), "ALARMS");
    status_set(f, &w);
}

/* ----------------------------------------------------------------- Zenner */

static void minomess(wm_frame_t *f)
{
    static const flag_t ERR[] = {
        {0x8000, "BURSTING"},      {0x4000, "REMOVED"},         {0x2000, "LEAKING"},        {0x1000, "WAS_BACKFLOWING"},
        {0x0800, "BACKFLOWING"},   {0x0400, "WAS_BLOCKED"},     {0x0200, "UNDERSIZED"},     {0x0100, "OVERSIZED"},
        {0x0080, "WAS_REMOVED"},   {0x0040, "WAS_TAMPERED"},    {0x0020, "WAS_LEAKING"},    {0x0010, "TEMPORARY_ERROR"},
        {0x0008, "PERMANENT_ERROR"}, {0x0004, "BATTERY_EOL"},   {0x0002, "ABNORMAL_CONDITION"},
    };
    words_t w = {0};
    if (f->has_err) {
        bits(&w, f->err, 0xFFFF, ERR, N(ERR), "ERROR_FLAGS");
    }
    tpl_words(&w, f->sts, NULL, 0);
    status_set(f, &w);
}

/* Zenner 0B: after DIF 0F, a status, the target and the total in 1/256000 m3. */
static void zenner0b(wm_frame_t *f)
{
    const uint8_t *d = f->data + f->mfct_at;
    const size_t n = f->mfct_len;
    if (n != 12 && n != 13) {
        return;
    }
    rec(f, WM_Q_VOLUME, le32(d + 8) / 256000.0, 0, WM_TAG_NONE, 0);
    rec(f, WM_Q_VOLUME, le32(d + 4) / 256000.0, 0, WM_TAG_TARGET, 0);
    words_t w = {0};
    if (le32(d)) {
        char s[32];
        snprintf(s, sizeof s, "STATUS_%lX", (unsigned long)le32(d));
        word(&w, s);
    }
    status_set(f, &w);
}

/* ----------------------------------------------------------------- Qundis */

/* The walk-by data set in a 0D FF 5F record. Encrypted (its fifth byte
 * 0x35), the rest is AES-CBC with the mode 5 IV: the meter's address (its
 * enhanced id 07 79 when the frame has no TPL address) and the set's own
 * access number (tryDecodeQundisWalkByAes). */
static void qundis(wm_frame_t *f, wm_layout_t l, const uint8_t *key)
{
    words_t w = {0};
    uint8_t b[WM_FRAME_MAX];
    size_t n = f->wbds_len;
    bool readable = n > 0;
    if (readable) {
        memcpy(b, f->data + f->wbds_at, n);
    }
    if (readable && n >= 5 && b[0] == 0x00 && b[1] == 0x82 && b[4] == 0x35) {
        readable = false;
        f->sec = key ? WM_BAD_KEY : WM_ENCRYPTED;
        if (!key) {
            word(&w, "MISSING_KEY");
        } else if ((n - 5) % 16 == 0 && n > 5) {
            uint8_t iv[16];
            if (f->tpl_long) {
                iv[0] = (uint8_t)f->tpl_m;
                iv[1] = (uint8_t)(f->tpl_m >> 8);
                memcpy(iv + 2, f->tpl_a, 6);
            } else if (f->has_eid) {
                memcpy(iv, f->eid + 4, 2);
                memcpy(iv + 2, f->eid, 4);
                memcpy(iv + 6, f->eid + 6, 2);
            } else {
                iv[0] = (uint8_t)f->m;
                iv[1] = (uint8_t)(f->m >> 8);
                memcpy(iv + 2, f->a, 6);
            }
            memset(iv + 8, b[2], 8);
            wm_aes_t aes;
            wm_aes_init(&aes, key);
            wm_aes_cbc_decrypt(&aes, iv, b + 5, b + 5, n - 5);
            b[4] = 0x00;
            readable = true;
        }
    }
    bool read = false;
    if (readable && l == WM_L_QCALORIC && n >= 28 && b[9] == 0x6E) {
        double v;
        if (bcd8(b + 12, &v)) {
            rec(f, WM_Q_HCA, v, 0, WM_TAG_NONE, 0);
        }
        if (bcd8(b + 18, &v)) {
            rec(f, WM_Q_HCA, v, 0, WM_TAG_TARGET, 0);
        }
        date_rec(f, date_g(b + 16), 0, WM_TAG_TARGET, 0);
        if (bcd8(b + 24, &v)) {
            rec(f, WM_Q_HCA, v, 0, WM_TAG_MONTHS_AGO, 1);
        }
        date_rec(f, date_g(b + 22), 0, WM_TAG_MONTHS_AGO, 1);
        read = true;
    } else if (readable && (l == WM_L_QHEAT || l == WM_L_QWATER) && n == 53 && b[0] == 0x00 && b[1] == 0x82 &&
               b[3] == 0x00 && b[4] == 0x00) {
        wm_quantity_t q = WM_Q_NONE;
        double unit = 1;
        if (l == WM_L_QWATER && b[8] == 0xC1 && b[9] == 0x13) {
            q = WM_Q_VOLUME;
            unit = 0.001;
        } else if (l == WM_L_QHEAT && b[7] == 0x07 && b[8] == 0xC0) {
            q = WM_Q_ENERGY;
            unit = b[9] == 0x05 ? 100.0 : b[9] == 0x06 ? 1000.0 : b[9] == 0x0D ? 1e5 / 3600.0 : b[9] == 0x0E ? 1e6 / 3600.0 : 0;
            if (unit == 0) {
                q = WM_Q_NONE;
            }
        }
        if (q != WM_Q_NONE) {
            double v;
            if (bcd8(b + 12, &v)) {
                rec(f, q, v * unit, 0, WM_TAG_NONE, 0);
            }
            if (bcd8(b + 18, &v)) {
                rec(f, q, v * unit, 0, WM_TAG_TARGET, 0);
            }
            date_rec(f, date_g(b + 16), 0, WM_TAG_TARGET, 0);
            if (bcd8(b + 24, &v)) {
                rec(f, q, v * unit, 0, WM_TAG_MONTHS_AGO, 1);
            }
            date_rec(f, date_g(b + 22), 0, WM_TAG_MONTHS_AGO, 1);
            read = true;
        }
    }
    if (!read && readable && f->wbds_len >= 5 && f->data[f->wbds_at + 4] == 0x35) {
        word(&w, "FAILED_DECODE"); /* AES-CBC has no check: the layout is it */
    } else if (read && f->sec == WM_BAD_KEY) {
        f->sec = WM_DECRYPTED;
    }
    static const flag_t ERR[] = {
        {0x0001, "NO_FLOW"},          {0x0002, "SUPPLY_SENSOR_INTERRUPTED"}, {0x0004, "RETURN_SENSOR_INTERRUPTED"},
        {0x0008, "TEMPERATURE_ELECTRONICS_ERROR"}, {0x0010, "BATTERY_VOLTAGE_ERROR"},
        {0x0020, "SHORT_CIRCUIT_SUPPLY_SENSOR"},   {0x0040, "SHORT_CIRCUIT_RETURN_SENSOR"},
        {0x0080, "MEMORY_ERROR"},     {0x0100, "SABOTAGE"},                  {0x0200, "ELECTRONICS_ERROR"},
    };
    if (f->has_err) {
        if (l == WM_L_QCALORIC) {
            bits(&w, f->err, 0xFF, NULL, 0, "ERROR_FLAGS");
        } else {
            bits(&w, f->err, 0xFFFF, ERR, N(ERR), "ERROR_FLAGS");
        }
    }
    tpl_words(&w, f->sts, NULL, 0);
    status_set(f, &w);
}

/* ------------------------------------------------------------ Landis+Gyr */

static void qheat55us(wm_frame_t *f)
{
    static const flag_t ERR[] = {
        {0x000001, "F0_PREWARNING"},
        {0x000002, "F4_PREWARNING"},
        {0x000004, "WRONG_INSTALLATION_TEMPERATURE_SENSOR"},
        {0x000008, "WRONG_INSTALLATION_VOLUME_UNIT"},
        {0x000010, "NEGATIVE_TEMPERATURE_DIFFERENCE"},
        {0x000020, "NEGATIVE_FLOW"},
        {0x000100, "F8_ERROR_LONGER_THAN_8_HOURS"},
        {0x000200, "F9_INTERNAL_COMMUNICATION_ERROR"},
        {0x010000, "F0_FLOW_ERROR"},
        {0x020000, "F1_FLOW_SENSOR_INTERRUPTED"},
        {0x040000, "F2_RETURN_SENSOR_INTERRUPTED"},
        {0x080000, "F3_TEMPERATURE_ELECTRONICS_DEFECT"},
        {0x100000, "F4_BATTERY_EMPTY"},
        {0x200000, "F5_FLOW_SENSOR_SHORT_CIRCUIT"},
        {0x400000, "F6_RETURN_SENSOR_SHORT_CIRCUIT"},
        {0x800000, "F7_EEPROM_ERROR"},
    };
    words_t w = {0};
    if (f->mfct_len >= 3) {
        bits(&w, le24(f->data + f->mfct_at), 0xFF033F, ERR, N(ERR), "ERROR_FLAGS");
    }
    tpl_words(&w, f->sts, NULL, 0);
    status_set(f, &w);
}

/* ------------------------------------------------------------------ entry */

bool wm_layout_own(wm_layout_t l)
{
    switch (l) {
    case WM_L_APATOR08:
    case WM_L_APATOR172:
    case WM_L_EITN:
    case WM_L_EITN40:
    case WM_L_NA1:
    case WM_L_BFW240:
    case WM_L_FMRADIO4:
    case WM_L_HYDROCLIMA34:
    case WM_L_IZAR:
    case WM_L_RFMTX1: return true;
    default: return false;
    }
}

void wm_layout_decode(wm_frame_t *f, wm_layout_t l, const uint8_t *frame, size_t n, const uint8_t *key)
{
    const int before = f->records;
    const uint8_t *d = f->data + f->data_at;
    const size_t dn = f->data_len;
    switch (l) {
    case WM_L_APATOR08: apator_thirds(f, d, dn, 0.001); break;
    case WM_L_APATOR172: apator_thirds(f, d, dn, 1.0); break;
    case WM_L_APATOR162:
        if (f->mfct_len) {
            apator162(f, f->data + f->mfct_at, f->mfct_len);
        }
        break;
    case WM_L_EITN: eitn(f, d, dn); break;
    case WM_L_EITN40: eitn40(f, d, dn); break;
    case WM_L_NA1: na1(f, d, dn, key); break;
    case WM_L_BFW240: bfw240(f, d, dn); break;
    case WM_L_FMRADIO4: fmradio4(f, d, dn); break;
    case WM_L_GWF: gwf(f); break;
    case WM_L_HYDROCLIMA2: hydroclima2(f); break;
    case WM_L_HYDROCLIMA34: hydroclima34(f, frame, n); break;
    case WM_L_HYDRODIGIT:
        if (f->mfct_len) {
            hydrodigit(f);
        }
        break;
    case WM_L_IZAR: izar(f, frame, n, key); break;
    case WM_L_MINOMESS: minomess(f); break;
    case WM_L_QCALORIC:
    case WM_L_QHEAT:
    case WM_L_QWATER: qundis(f, l, key); break;
    case WM_L_QHEAT55US: qheat55us(f); break;
    case WM_L_RFMTX1: rfmtx1(f, frame, n); break;
    case WM_L_ZENNER0B:
        if (f->mfct_len) {
            zenner0b(f);
        }
        break;
    case WM_L_NONE:
    case WM_L_COUNT:
    default: return;
    }
    if (f->records > before || f->status[0]) {
        f->layout = (uint8_t)l;
    }
}
