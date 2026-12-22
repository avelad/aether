/* The data records: wm_records.h. */
#include "wm_records.h"

#include <string.h>

#include "wm_compact.h"
#include "wm_status.h"

#define MFCT(a, b, c) ((uint16_t)((((a) - 64) << 10) | (((b) - 64) << 5) | ((c) - 64)))

/* ------------------------------------------------------------- the drivers */

typedef struct {
    uint16_t m;
    uint8_t version, type;
    uint8_t driver;
    const char *name; /* NULL: the driver covers meters of several names */
    wm_medium_t medium;
} oms_model_t;

typedef enum { WM_FLAGS_BITTOSTRING, WM_FLAGS_INDEXTOSTRING, WM_FLAGS_DECIMALSTOSTRING } flags_how_t;

#define KEY_MAX 8

/* A record that carries flags: by its header as sent (key), or by its VIF in
 * the FD table, with the VIFE given or none. */
typedef struct {
    uint8_t driver;
    uint8_t key_len;
    uint8_t key[KEY_MAX];
    uint8_t vif;    /* FD xx */
    uint8_t vife;   /* 0: none; 15: any of the record errors 15..1C */
    int8_t storage; /* -1: the present one */
    flags_how_t how;
    const char *rule;
    uint64_t mask;
    uint16_t first, count; /* in DRIVER_FLAGS */
} status_rule_t;

typedef struct {
    uint8_t driver;
    uint8_t mask; /* 0: the byte says nothing on this meter */
    uint16_t first, count;
} vendor_rule_t;

#define WM_PHASE_SUBUNIT 255 /* the subunit is the phase */

/* What a record is, by its header as sent (key) or by what its VIF says
 * (cls) and where it stands. -1: any. */
typedef struct {
    uint8_t driver;
    uint8_t key_len;
    uint8_t key[KEY_MAX];
    uint8_t cls; /* wm_quantity_t; a date with a time is a WM_Q_DATE too */
    int8_t subunit, tariff, storage;
    int16_t code; /* the manufacturer's VIFE, -1: none */
    uint8_t nth;  /* the nth of its kind in the frame, 0: any */
    uint8_t q;
    float scale;  /* of the number as sent, 0: the VIF's */
    uint8_t mods, phase;
    int8_t tariff_out; /* -1: as sent */
    uint8_t tag, n;
} value_rule_t;

#include "wm_drivers.inc"

#define N(a) (sizeof(a) / sizeof *(a))

int wm_oms_driver(uint16_t m, uint8_t version, uint8_t type, const char **name, wm_medium_t *medium)
{
    m &= 0x7FFF;
    for (size_t i = 0; i < N(OMS_MODELS); i++) {
        const oms_model_t *o = &OMS_MODELS[i];
        if (o->m == m && o->version == version && o->type == type) {
            if (name) {
                *name = o->name;
            }
            if (medium) {
                *medium = o->medium;
            }
            return o->driver;
        }
    }
    return WM_DRIVER_UNKNOWN;
}

/* ------------------------------------------------------------- the headers */

/* A record's header (DIF, DIFEs, VIF, VIFEs), taken apart. */
typedef struct {
    const uint8_t *key;
    size_t key_len;
    uint8_t dif;
    uint8_t function;
    uint32_t storage, subunit;
    uint32_t tariff;
    uint8_t vif;    /* the VIF, or FD/FB/7F's next byte: seven bits */
    uint8_t table;  /* 0, 0xFD, 0xFB, 0x7C (plain text) or 0x7F (the manufacturer's) */
    /* What the VIFEs say. */
    uint8_t mods, phase;
    int code;       /* the manufacturer's VIFE, -1: none */
    int ncode;      /* how many bytes follow FF */
    int exp10;      /* a correction factor */
    uint8_t vife;   /* the last VIFE that changes neither value nor meaning */
    uint8_t profile; /* 0, 0x13, 0x1E, 0x1F: a compact profile */
    bool other;     /* not the quantity's value: a limit, a rate, a duration, an error... */
} head_t;

typedef enum { DIB_OK, DIB_END, DIB_BAD } dib_t;

/* The data information block: DIF and DIFEs. DIB_END at a manufacturer's
 * data or "more records follow"; DIB_BAD where no meter's response goes. */
static dib_t read_dib(const uint8_t *b, size_t *p, size_t end, head_t *h)
{
    h->dif = b[(*p)++];
    if ((h->dif & 0x0F) == 0x0F) {
        return DIB_END;
    }
    if ((h->dif & 0x07) == 0) {
        return DIB_BAD; /* "no data" and "selection for readout": a request's, not a meter's */
    }
    h->storage = (h->dif >> 6) & 1;
    h->function = (uint8_t)((h->dif >> 4) & 3);
    uint8_t dife = h->dif;
    for (int i = 0; (dife & 0x80) && *p < end; i++) {
        if (i == 10) {
            return DIB_BAD; /* ten DIFEs at most */
        }
        dife = b[(*p)++];
        if (i < 7) {
            h->storage |= (uint32_t)(dife & 0x0F) << (1 + 4 * i);
            h->tariff |= (uint32_t)((dife >> 4) & 3) << (2 * i);
            h->subunit |= (uint32_t)((dife >> 6) & 1) << i;
        }
    }
    return *p < end ? DIB_OK : DIB_BAD;
}

/* One VIFE (seven bits) of EN 13757-3 table 15, those that take no more
 * bytes. */
static void vife_apply(head_t *h, uint8_t e)
{
    if (e == 0x00 || e == 0x1D || e == 0x3A || e == 0x3B || (e >= 0x20 && e <= 0x26 && h->function == 1)) {
        /* No error, standard conformant, uncorrected, forward; or a maximum
         * "per month": the period it is of, not a rate. */
        h->vife = e;
    } else if (e == 0x12) {
        h->mods |= WM_MOD_AVERAGE;
    } else if (e == 0x13 || e == 0x1E || e == 0x1F) {
        h->profile = e;
    } else if (e == 0x3C) {
        h->mods |= WM_MOD_REVERSE;
    } else if (e == 0x3E) {
        h->mods |= WM_MOD_BASE;
    } else if (e >= 0x70 && e <= 0x77) {
        h->exp10 += (e & 7) - 6;
    } else if (e == 0x7D) {
        h->exp10 += 3;
    } else {
        h->vife = e;
        h->other = true;
    }
}

/* FC xx, table 16: phases. */
static void vife_ext(head_t *h, uint8_t e)
{
    static const uint8_t PHASE[8] = {0, 1, 2, 3, WM_PHASE_N, WM_PHASE_L1L2, WM_PHASE_L2L3, WM_PHASE_L3L1};
    if (e >= 1 && e <= 7) {
        h->phase = PHASE[e];
    } else if (e == 0x0C) {
        h->mods |= WM_MOD_NET;
    } else {
        h->other = true;
    }
}

/* The value information block: VIF and VIFEs. */
static bool read_vib(const uint8_t *b, size_t *p, size_t end, head_t *h)
{
    uint8_t v = b[(*p)++];
    h->vif = v & 0x7F;
    h->code = -1;
    if (h->vif == 0x7C) {
        if (*p >= end) {
            return false;
        }
        *p += 1u + b[*p]; /* a unit in plain text */
        h->table = 0x7C;
    } else if (v == 0xFD || v == 0xFB) {
        if (*p >= end) {
            return false;
        }
        h->table = v;
        v = b[(*p)++];
        h->vif = v & 0x7F;
    } else if (h->vif == 0x7F) {
        h->table = 0x7F;
        h->vif = 0;
        if ((v & 0x80) && *p < end) {
            v = b[(*p)++];
            h->vif = v & 0x7F;
        }
    }
    bool ext = false;
    while ((v & 0x80) && *p < end) {
        v = b[(*p)++];
        const uint8_t e = v & 0x7F;
        if (h->table == 0x7F) {
            continue; /* the manufacturer's from here on */
        }
        if (h->ncode) {
            if (h->ncode++ == 1) {
                h->code = e;
            }
        } else if (ext) {
            vife_ext(h, e);
            ext = false;
        } else if (e == 0x7F) {
            h->ncode = 1;
            h->code = 0x100; /* FF with nothing after */
        } else if (e == 0x7C) {
            ext = true;
        } else {
            vife_apply(h, e);
        }
    }
    return true;
}

/* -------------------------------------------------------------- the values */

static double pow10i(int e)
{
    double v = 1.0;
    for (; e > 0; e--) {
        v *= 10.0;
    }
    for (; e < 0; e++) {
        v /= 10.0;
    }
    return v;
}

/* Bytes of data for a DIF's low nibble; -1 for variable, -2 for special. */
static int data_len(uint8_t dif)
{
    static const int8_t LEN[16] = {0, 1, 2, 3, 4, 4, 6, 8, 0, 1, 2, 3, 4, -1, 6, -2};
    return LEN[dif & 0x0F];
}

static bool is_bcd(uint8_t dif)
{
    const int t = dif & 0x0F;
    return t >= 9 && t <= 0x0E && t != 0x0D;
}

/* The bytes as an unsigned number: binary, or BCD's decimal value. */
static bool data_unsigned(uint8_t dif, const uint8_t *d, int n, uint64_t *out)
{
    uint64_t u = 0;
    if (n < 1 || n > 8) {
        return false;
    }
    for (int i = n - 1; i >= 0; i--) {
        if (!is_bcd(dif)) {
            u = (u << 8) | d[i];
        } else if ((d[i] >> 4) > 9 || (d[i] & 0x0F) > 9) {
            return false;
        } else {
            u = u * 100 + (uint64_t)(d[i] >> 4) * 10u + (d[i] & 0x0F);
        }
    }
    *out = u;
    return true;
}

/* The value of the data, false when it is marked invalid or unreadable. */
static bool data_value(uint8_t dif, const uint8_t *d, int n, double *out)
{
    uint64_t u;
    if (n < 1 || n > 8) {
        return false;
    }
    if (is_bcd(dif)) {
        /* An F in the top digit is a minus. */
        uint8_t t[8];
        memcpy(t, d, (size_t)n);
        const bool neg = (t[n - 1] >> 4) == 0x0F;
        if (neg) {
            t[n - 1] &= 0x0F;
        }
        if (!data_unsigned(dif, t, n, &u)) {
            return false;
        }
        /* Through int64_t, which holds 16 digits: an app may not import the
         * unsigned conversion. */
        *out = neg ? -(double)(int64_t)u : (double)(int64_t)u;
        return true;
    }
    if ((dif & 0x0F) == 5) {
        const uint32_t w = (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
        float fl;
        if ((w & 0x7F800000u) == 0x7F800000u) {
            return false; /* infinite, or not a number */
        }
        memcpy(&fl, &w, sizeof fl);
        *out = fl;
        return true;
    }
    (void)data_unsigned(dif, d, n, &u);
    if (n < 8 && ((u >> (8 * n - 1)) & 1)) {
        u |= ~0ULL << (8 * n); /* sign-extend */
    }
    if (n == 4 && (uint32_t)u == 0x80000000u) {
        return false; /* no value */
    }
    *out = (double)(int64_t)u;
    return true;
}

/* EN 13757-3 table 10, the primary VIFs this app shows; scale: to the
 * quantity's unit. */
static wm_quantity_t vif_primary(uint8_t vif, double *scale, uint8_t *tag)
{
    static const double HOURS[4] = {1 / 3600.0, 1 / 60.0, 1, 24};
    const int n = vif & 7;
    const int n3 = vif & 3;
    *scale = 1;
    switch (vif >> 3) {
    case 0x00: *scale = pow10i(n - 3); return WM_Q_ENERGY;
    case 0x01: *scale = pow10i(n) / 3600.0; return WM_Q_ENERGY; /* J */
    case 0x02: *scale = pow10i(n - 6); return WM_Q_VOLUME;
    case 0x03: *scale = pow10i(n - 3); return WM_Q_MASS;
    case 0x04:
        *scale = HOURS[n3];
        *tag = n < 4 ? WM_TAG_ON : WM_TAG_OPERATING;
        return WM_Q_HOURS;
    case 0x05: *scale = pow10i(n - 3); return WM_Q_POWER;
    case 0x06: *scale = pow10i(n) / 3600.0; return WM_Q_POWER; /* J/h */
    case 0x07: *scale = pow10i(n - 6); return WM_Q_FLOW;
    case 0x08: *scale = pow10i(n - 7) * 60; return WM_Q_FLOW;   /* m3/min */
    case 0x09: *scale = pow10i(n - 9) * 3600; return WM_Q_FLOW; /* m3/s */
    default: break;
    }
    switch (vif >> 2) {
    case 0x58 >> 2: *scale = pow10i(n3 - 3); return WM_Q_FLOW_TEMP;
    case 0x5C >> 2: *scale = pow10i(n3 - 3); return WM_Q_RETURN_TEMP;
    case 0x60 >> 2: *scale = pow10i(n3 - 3); return WM_Q_TEMP_DIFF;
    case 0x64 >> 2: *scale = pow10i(n3 - 3); return WM_Q_EXT_TEMP;
    case 0x68 >> 2: *scale = pow10i(n3 - 3); return WM_Q_PRESSURE;
    default: break;
    }
    switch (vif) {
    case 0x6C: return WM_Q_DATE;
    case 0x6D: return WM_Q_DATETIME;
    case 0x6E: return WM_Q_HCA;
    default: return WM_Q_NONE;
    }
}

/* Table 14, after FD. */
static wm_quantity_t vif_fd(uint8_t vif, double *scale, uint8_t *tag)
{
    *scale = 1;
    if (vif >= 0x40 && vif <= 0x4F) {
        *scale = pow10i((vif & 15) - 9);
        return WM_Q_VOLTAGE;
    }
    if (vif >= 0x50 && vif <= 0x5F) {
        *scale = pow10i((vif & 15) - 12);
        return WM_Q_CURRENT;
    }
    if (vif == 0x61 || vif == 0x3A) {
        return WM_Q_COUNTER; /* 3A: a bare number, a count only where a driver says so */
    }
    if (vif == 0x74) {
        *tag = WM_TAG_BATTERY;
        return WM_Q_DAYS;
    }
    return WM_Q_NONE;
}

/* Table 12, after FB. */
static wm_quantity_t vif_fb(uint8_t vif, double *scale)
{
    const int n = vif & 1;
    const int n3 = vif & 3;
    switch (vif & 0x7E) {
    case 0x00: *scale = pow10i(n + 5); return WM_Q_ENERGY; /* 0.1 MWh */
    case 0x02: *scale = pow10i(n + 3); return WM_Q_REACTIVE_ENERGY;
    case 0x04: *scale = pow10i(n + 3); return WM_Q_APPARENT_ENERGY;
    case 0x08: *scale = pow10i(n + 8) / 3600.0; return WM_Q_ENERGY; /* 0.1 GJ */
    case 0x0C:
    case 0x0E: *scale = pow10i(n3 - 1) * 1163.0; return WM_Q_ENERGY; /* 0.1 MCal */
    case 0x10: *scale = pow10i(n + 2); return WM_Q_VOLUME;
    case 0x14:
    case 0x16: *scale = pow10i(n3); return WM_Q_REACTIVE_POWER;
    case 0x18: *scale = pow10i(n + 5); return WM_Q_MASS;
    case 0x1A: *scale = pow10i(n - 1); return WM_Q_HUMIDITY;
    case 0x28: *scale = pow10i(n + 5); return WM_Q_POWER; /* 0.1 MW */
    case 0x2C:
    case 0x2E: *scale = pow10i(n3 - 3); return WM_Q_FREQUENCY;
    case 0x30: *scale = pow10i(n + 8) / 3600.0; return WM_Q_POWER; /* 0.1 GJ/h */
    case 0x34:
    case 0x36: *scale = pow10i(n3); return WM_Q_APPARENT_POWER;
    default: return WM_Q_NONE;
    }
}

/* Type G: day, month and year in two bytes. */
static uint32_t date_g(const uint8_t *d)
{
    const uint32_t day = d[0] & 0x1F;
    const uint32_t month = d[1] & 0x0F;
    const uint32_t year = 2000u + (((d[0] & 0xE0u) >> 5) | ((d[1] & 0xF0u) >> 1));
    return year * 10000u + month * 100u + day;
}

/* A date (types G, F and I) from its n bytes; false when it is none. */
static bool date_value(wm_record_t *r, const uint8_t *d, int n)
{
    uint32_t date;
    if (n == 2) {
        date = date_g(d);
        r->q = WM_Q_DATE;
    } else if (n == 4) {
        date = date_g(d + 2);
        r->minutes = (uint16_t)((d[1] & 0x1F) * 60 + (d[0] & 0x3F));
        r->q = WM_Q_DATETIME;
    } else if (n == 6) {
        date = date_g(d + 3); /* seconds, minutes, hours before it */
        r->minutes = (uint16_t)((d[2] & 0x1F) * 60 + (d[1] & 0x3F));
        r->q = WM_Q_DATETIME;
    } else {
        return false;
    }
    r->value = date;
    return date / 100 % 100 >= 1 && date / 100 % 100 <= 12 && date % 100 >= 1; /* FF FF: no date */
}

/* ------------------------------------------------------- the drivers' rules */

typedef struct {
    int driver;
    uint8_t seen[WM_Q_COUNT]; /* present values of each kind so far, for a rule's nth */
    wm_words_t words;
    bool flags;               /* a record carried flags */
} walk_t;

static bool key_is(const head_t *h, const uint8_t *key, size_t n)
{
    return h->key_len == n && memcmp(h->key, key, n) == 0;
}

static const value_rule_t *value_rule(const walk_t *w, const head_t *h, wm_quantity_t cls, unsigned nth)
{
    if (cls == WM_Q_DATETIME) {
        cls = WM_Q_DATE;
    }
    for (size_t i = 0; i < N(VALUE_RULES); i++) {
        const value_rule_t *r = &VALUE_RULES[i];
        if (r->driver != w->driver) {
            continue;
        }
        if (r->key_len) {
            if (key_is(h, r->key, r->key_len)) {
                return r;
            }
            continue;
        }
        if (cls != WM_Q_NONE && r->cls == cls && r->code == h->code &&
            (r->subunit < 0 || (uint32_t)r->subunit == h->subunit) &&
            (r->tariff < 0 || (uint32_t)r->tariff == h->tariff) &&
            (r->storage < 0 || (uint32_t)r->storage == h->storage) && (!r->nth || r->nth == nth)) {
            return r;
        }
    }
    return NULL;
}

/* The flags a record carries, by the driver's rules. */
static void status_record(walk_t *w, const head_t *h, const uint8_t *d, int n)
{
    uint64_t v;
    for (size_t i = 0; w->driver >= 0 && i < N(STATUS_RULES); i++) {
        const status_rule_t *r = &STATUS_RULES[i];
        if (r->driver != w->driver) {
            continue;
        }
        if (r->key_len) {
            if (!key_is(h, r->key, r->key_len)) {
                continue;
            }
        } else {
            uint8_t e = h->vife;
            if (e >= 0x15 && e <= 0x1C) {
                e = 0x15;
            } else if (e == 0x1D) {
                e = r->vife;
            }
            if (h->table != 0xFD || h->vif != r->vif || h->function != 0 || h->tariff || h->subunit || h->ncode ||
                h->storage != (r->storage < 0 ? 0u : (uint32_t)r->storage) || e != r->vife) {
                continue;
            }
        }
        if (!data_unsigned(h->dif, d, n, &v)) {
            continue;
        }
        const wm_flag_t *map = DRIVER_FLAGS + r->first;
        w->flags = true;
        switch (r->how) {
        case WM_FLAGS_INDEXTOSTRING: wm_index(&w->words, v, r->mask, map, r->count, r->rule); break;
        case WM_FLAGS_DECIMALSTOSTRING: wm_decimals(&w->words, v, r->mask, map, r->count, r->rule); break;
        case WM_FLAGS_BITTOSTRING:
        default: wm_bits(&w->words, v, r->mask, map, r->count, r->rule); break;
        }
    }
    if (w->driver < 0 && h->table == 0xFD && h->vif == 0x17 && h->function == 0 && h->storage == 0 &&
        data_unsigned(h->dif, d, n, &v)) {
        wm_bits(&w->words, v, ~0ULL, NULL, 0, "ERROR_FLAGS"); /* a meter this app does not name: the number */
    }
}

/* ------------------------------------------------------------- the records */

static wm_record_t *add(wm_frame_t *f)
{
    if (f->records >= WM_RECORDS_MAX) {
        return NULL;
    }
    wm_record_t *r = &f->rec[f->records];
    memset(r, 0, sizeof *r);
    return r;
}

/* What the header says the record is, NULL when this app does not show it;
 * *scale: from the number as sent to the quantity's unit. */
static bool classify(walk_t *w, const head_t *h, wm_record_t *r, double *scale)
{
    uint8_t tag = WM_TAG_NONE;
    wm_quantity_t q = WM_Q_NONE;
    if (h->table == 0) {
        q = vif_primary(h->vif, scale, &tag);
    } else if (h->table == 0xFD) {
        q = vif_fd(h->vif, scale, &tag);
    } else if (h->table == 0xFB) {
        q = vif_fb(h->vif, scale);
    }
    unsigned nth = 0;
    if (h->function == 0 && h->storage == 0 && !h->other && h->code < 0) {
        nth = ++w->seen[q];
    }
    const value_rule_t *rule = w->driver >= 0 ? value_rule(w, h, q, nth) : NULL;
    if (!rule && (q == WM_Q_NONE || h->other || h->code >= 0 || (h->table == 0xFD && h->vif == 0x3A))) {
        return false;
    }
    *scale *= pow10i(h->exp10);
    r->storage = h->storage;
    r->function = h->function;
    r->tariff = (uint8_t)h->tariff;
    r->subunit = (uint8_t)h->subunit;
    r->mods = h->mods;
    r->phase = h->phase;
    r->tag = tag;
    r->q = (uint8_t)q;
    if (rule) {
        if (rule->q != WM_Q_DATE) {
            r->q = rule->q;
        }
        if (rule->scale > 0) {
            *scale = (double)rule->scale;
        }
        r->mods |= rule->mods;
        if (rule->phase == WM_PHASE_SUBUNIT) {
            r->phase = r->subunit;
        } else if (rule->phase) {
            r->phase = rule->phase;
        }
        if (rule->tariff_out >= 0) {
            r->tariff = (uint8_t)rule->tariff_out;
        }
        if (rule->tag) {
            r->tag = rule->tag;
            r->n = rule->n;
        }
        r->subunit = 0; /* the rule has said what it stands for */
    }
    return r->q != WM_Q_NONE;
}

/* ------------------------------------------------------ compact profiles */

static uint32_t month_days(uint32_t y, uint32_t m)
{
    static const uint8_t DAYS[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && y % 4 == 0 ? 29 : DAYS[m - 1]; /* 2000..2127, 2100 apart */
}

/* The date by so many months or days, back or forth: a month's last day goes
 * to a month's last day. */
static uint32_t date_step(uint32_t date, int months, int days)
{
    int32_t y = (int32_t)(date / 10000);
    int32_t m = (int32_t)(date / 100 % 100) - 1;
    int32_t d = (int32_t)(date % 100);
    const bool last = (uint32_t)d == month_days((uint32_t)y, (uint32_t)m + 1);
    const int32_t t = y * 12 + m + months;
    y = t / 12;
    m = t % 12;
    const int32_t md = (int32_t)month_days((uint32_t)y, (uint32_t)m + 1);
    d = months && (last || d > md) ? md : d;
    for (; days > 0; days--) {
        if (++d > (int32_t)month_days((uint32_t)y, (uint32_t)m + 1)) {
            d = 1;
            m = (m + 1) % 12;
            y += m == 0;
        }
    }
    for (; days < 0; days++) {
        if (--d < 1) {
            m = (m + 11) % 12;
            y -= m == 11;
            d = (int32_t)month_days((uint32_t)y, (uint32_t)m + 1);
        }
    }
    return (uint32_t)(y * 10000 + (m + 1) * 100 + d);
}

/* How far apart a profile's values are: months, or days, or neither when it
 * is a time this app does not date. False when the bytes are reserved. */
static bool profile_step(uint8_t control, uint8_t spacing, int *months, int *days)
{
    const int unit = (control >> 4) & 3;
    *months = 0;
    *days = 0;
    if (spacing == 254 && unit > 0) {
        if (unit == 1) {
            *months = 6;
        } else {
            *months = unit == 2 ? 3 : 1;
        }
        return true;
    }
    if (spacing > 250) {
        return spacing == 253 && unit == 3; /* half months */
    }
    *days = unit == 3 ? spacing : 0;
    return true;
}

/* What a compact profile counts from: the reading and the date that share its
 * storage number. */
typedef struct {
    double base;
    uint32_t date;
    uint16_t minutes;
    bool has_base;
} profile_from_t;

static profile_from_t profile_from(const wm_frame_t *f, const wm_record_t *as)
{
    profile_from_t from = {0};
    for (int i = 0; i < f->records; i++) {
        const wm_record_t *r = &f->rec[i];
        if (r->storage != as->storage || r->tariff != as->tariff || r->subunit != as->subunit) {
            continue;
        }
        if (r->q == as->q && r->mods == as->mods && r->phase == as->phase && r->function == as->function) {
            from.base = r->value;
            from.has_base = true;
        } else if (r->q == WM_Q_DATE || r->q == WM_Q_DATETIME) {
            from.date = (uint32_t)r->value;
            from.minutes = r->minutes;
        }
    }
    return from;
}

/* One reading of a profile, and its date when there is one. */
static void profile_put(wm_frame_t *f, const wm_record_t *rec, uint32_t date, uint16_t minutes)
{
    wm_record_t *r = add(f);
    if (!r) {
        return;
    }
    *r = *rec;
    f->records++;
    r = date ? add(f) : NULL;
    if (r) {
        r->q = WM_Q_DATE;
        r->storage = rec->storage;
        r->tariff = rec->tariff;
        r->subunit = rec->subunit;
        r->value = date;
        r->minutes = minutes;
        f->records++;
    }
}

static bool all_ff(const uint8_t *s, int len)
{
    for (int k = 0; k < len; k++) {
        if (s[k] != 0xFF) {
            return false;
        }
    }
    return true;
}

/* A compact profile (EN 13757-3 annex F): one record with the readings of a
 * run of earlier dates, after the one with its storage number, expanded into
 * a record each as wmbusmeters does (dvparser.cc,
 * addSyntheticCompactProfileEntriesFor). */
static void profile(wm_frame_t *f, const head_t *h, const wm_record_t *as, double scale, const uint8_t *d, size_t n)
{
    int months;
    int days;
    if (n < 2 || !profile_step(d[0], d[1], &months, &days)) {
        return;
    }
    const uint8_t dif = d[0] & 0x0F;
    const int mode = d[0] >> 6; /* 0 absolute, 1 increments, 2 decrements, 3 signed difference */
    const int len = data_len(dif);
    if (len <= 0 || dif == 5 || (n - 2) % (size_t)len != 0) {
        return;
    }
    const bool inverse = h->profile == 0x13;
    profile_from_t from = profile_from(f, as);
    /* Only an inverse profile's steps go back from the present reading; any
     * other's say what each period used, which is what Techem's FHKV sends. */
    const bool steps = mode && inverse && from.has_base;
    if (days == 0 && months == 0) {
        from.date = 0;
    }
    wm_record_t rec = *as;
    if (mode && !steps) {
        rec.tag = WM_TAG_PERIOD;
    }
    const size_t slots = (n - 2) / (size_t)len;
    for (size_t i = 0; i < slots; i++) {
        /* 1F has the oldest value last, 13 and 1E the nearest first. */
        const uint8_t *s = d + 2 + (h->profile == 0x1F ? slots - 1 - i : i) * (size_t)len;
        const bool none = all_ff(s, len);
        double v = 0;
        bool ok = false;
        if (!none && (mode == 1 || mode == 2)) {
            uint64_t u = 0;
            ok = data_unsigned(dif, s, len, &u);
            v = (double)(int64_t)u;
        } else if (!none) {
            ok = data_value(dif, s, len, &v);
        }
        if (!ok && mode) {
            return; /* every later one counts from this */
        }
        if (none) {
            continue;
        }
        v *= scale;
        if (steps) {
            from.base += mode == 2 ? v : -v;
            v = from.base;
        }
        rec.storage++;
        if (from.date) {
            from.date = date_step(from.date, inverse ? -months : months, inverse ? -days : days);
        }
        if (ok) {
            rec.value = v;
            profile_put(f, &rec, from.date, from.minutes);
        }
    }
}

/* The headers of a walk, one after another, for the compact frames. */
typedef struct {
    uint8_t b[WM_FORMAT_MAX + 1];
    size_t len;
} format_t;

static void format_add(format_t *t, const head_t *h)
{
    if (t->len + h->key_len < sizeof t->b) {
        memcpy(t->b + t->len, h->key, h->key_len);
        t->len += h->key_len;
    } else {
        t->len = sizeof t->b; /* too long to remember */
    }
}

/* What some records say beside their value, and the headers some meters get
 * wrong. */
static void record_quirks(wm_frame_t *f, head_t *h, const uint8_t *d, int n)
{
    if (h->table == 0xFD && n > 0 && n <= 4 &&
        (h->vif == 0x17 || (f->layout == WM_L_QCALORIC && h->vif == 0x73))) {
        /* Error flags (Qundis's Q caloric sends them as FD 73). */
        f->err = 0;
        for (int i = n - 1; i >= 0; i--) {
            f->err = (f->err << 8) | d[i];
        }
        f->has_err = true;
    }
    if (h->table == 0 && h->vif == 0x79 && n == 8) {
        memcpy(f->eid, d, 8); /* enhanced identification */
        f->has_eid = true;
    }
    if (f->layout == WM_L_MINOMESS && h->dif == 0x8C && h->table == 0 && h->vif == 0x13 && h->storage == 8 &&
        n == 4) {
        /* Minomess marks its target BCD and sends it binary; FF FF FF FF is none. */
        if (d[3] != 0xFF) {
            h->dif = 0x84;
        }
    }
    if (f->layout == WM_L_QWATER && h->table == 0 && h->vif >> 3 == 7 && h->vife >= 0x54 && h->vife <= 0x57) {
        h->other = false; /* Q water marks its present flow as a duration */
    }
}

/* The bytes of data after a header, *p moved onto them; -1 when they cannot be
 * or run off the end. */
static int record_len(wm_frame_t *f, const head_t *h, size_t *p, size_t end)
{
    int n = data_len(h->dif);
    if (n == -1) {
        if (*p >= end || f->data[*p] >= 0xF0) {
            return -1;
        }
        n = f->data[(*p)++];
        n -= wm_lvar_base(n); /* a long number: its length alone */
        if (h->table == 0x7F && h->vif == 0x5F) {
            f->wbds_at = *p; /* Qundis's walk-by data set */
            f->wbds_len = (size_t)n;
        }
    }
    return n < 0 || *p + (size_t)n > end ? -1 : n;
}

/* The records, or none: a walk that runs off the end or meets a length that
 * cannot be is a manufacturer's own layout read as if it were DIF/VIF
 * (Apator's, for one), and what it found on the way only looks like values. */
static bool walk_records(wm_frame_t *f, walk_t *w)
{
    static const int PROFILES = 4;
    struct {
        head_t h;
        wm_record_t as;
        double scale;
        size_t at, n;
    } prof[4];
    int profs = 0;
    const uint8_t *b = f->data;
    size_t p = f->data_at;
    const size_t end = f->data_at + f->data_len;
    bool whole = true;
    format_t format = {0};
    while (p < end && f->records < WM_RECORDS_MAX) {
        if (b[p] == 0x2F) {
            p++; /* filler */
            continue;
        }
        head_t h = {0};
        const size_t at = p;
        const dib_t dib = read_dib(b, &p, end, &h);
        if (dib != DIB_OK) {
            if (dib == DIB_END && h.dif == 0x0F) {
                f->mfct_at = p; /* the manufacturer's data, to the end */
                f->mfct_len = end - p;
            }
            whole = dib == DIB_END;
            break;
        }
        if (!read_vib(b, &p, end, &h)) {
            whole = false;
            break;
        }
        h.key = b + at;
        h.key_len = p - at;
        format_add(&format, &h);
        const bool variable = data_len(h.dif) == -1;
        const int n = record_len(f, &h, &p, end);
        if (n < 0) {
            whole = false;
            break;
        }
        const uint8_t *d = b + p;
        p += (size_t)n;
        record_quirks(f, &h, d, n);
        if (n > 0 && !variable) {
            status_record(w, &h, d, n);
        }
        wm_record_t *r = add(f);
        double scale = 1;
        if (n == 0 || !r || !classify(w, &h, r, &scale)) {
            continue;
        }
        if (variable) {
            if (h.profile && profs < PROFILES) {
                prof[profs].h = h;
                prof[profs].as = *r;
                prof[profs].scale = scale;
                prof[profs].at = (size_t)(d - b);
                prof[profs++].n = (size_t)n;
            }
            continue;
        }
        if (r->q == WM_Q_DATE || r->q == WM_Q_DATETIME) {
            f->records += date_value(r, d, n);
        } else if (data_value(h.dif, d, n, &r->value)) {
            r->value *= scale;
            f->records++;
        }
    }
    if (whole && p >= end) {
        wm_compact_learn(format.b, format.len);
    }
    for (int i = 0; i < profs; i++) {
        profile(f, &prof[i].h, &prof[i].as, prof[i].scale, b + prof[i].at, prof[i].n);
    }
    return whole;
}

void wm_records_parse(wm_frame_t *f, int driver)
{
    walk_t w = {.driver = driver};
    const bool whole = walk_records(f, &w);
    if (!whole && f->layout == WM_L_NONE && driver == WM_DRIVER_UNKNOWN) {
        f->records = 0; /* not records at all; a meter known by its model keeps those before the end broke off */
        return;
    }
    if (f->layout != WM_L_NONE) {
        return; /* wm_layout.c tells its status */
    }
    if (!whole && f->records == 0 && w.words.n == 0) {
        return; /* nothing read: no saying it has no warnings */
    }
    const vendor_rule_t *v = NULL;
    for (size_t i = 0; driver >= 0 && i < N(VENDOR_RULES); i++) {
        if (VENDOR_RULES[i].driver == driver) {
            v = &VENDOR_RULES[i];
        }
    }
    if (!v) {
        wm_tpl_words(&w.words, f->sts, NULL, 0, 0xE0);
    } else if (v->mask) {
        wm_tpl_words(&w.words, f->sts, DRIVER_FLAGS + v->first, v->count, v->mask);
    }
    if (driver != WM_DRIVER_UNKNOWN || w.words.n) {
        wm_status_set(f, &w.words);
    }
}
