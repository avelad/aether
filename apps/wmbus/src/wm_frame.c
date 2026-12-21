/*
 * A wM-Bus frame taken apart (wm_frame.h). The layer order and the security
 * modes follow EN 13757-4/-7 as wmbusmeters reads them (src/wmbus.cc,
 * src/wmbus_utils.cc): ELL, then AFL, then the TPL; mode 5 decrypts with an
 * IV of the address and the access number, mode 7 with a key derived by
 * AES-CMAC from the message counter and the address, and an IV of zeros; the
 * ELL's own AES-CTR is checked by its payload CRC.
 */
#include "wm_frame.h"

#include <string.h>

#include "wm_aes.h"

#define MFCT(a, b, c) ((uint16_t)((((a) - 64) << 10) | (((b) - 64) << 5) | ((c) - 64)))

static uint16_t crc16(const uint8_t *b, size_t n)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint16_t)(b[i] << 8);
        for (int k = 0; k < 8; k++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x3D65) : (uint16_t)(crc << 1);
        }
    }
    return (uint16_t)~crc;
}

void wm_mfct(uint16_t m, char out[4])
{
    out[0] = (char)('@' + ((m >> 10) & 0x1F));
    out[1] = (char)('@' + ((m >> 5) & 0x1F));
    out[2] = (char)('@' + (m & 0x1F));
    out[3] = '\0';
}

void wm_id_text(const uint8_t a[6], char out[9])
{
    static const char hex[] = "0123456789ABCDEF";
    for (int i = 0; i < 4; i++) {
        out[2 * i] = hex[a[3 - i] >> 4];
        out[2 * i + 1] = hex[a[3 - i] & 0xF];
    }
    out[8] = '\0';
}

void wm_meter_address(const wm_frame_t *f, uint16_t *m, const uint8_t **a)
{
    if (f->tpl_long) {
        *m = f->tpl_m;
        *a = f->tpl_a;
    } else {
        *m = f->m;
        *a = f->a;
    }
}

wm_medium_t wm_medium(uint16_t m, uint8_t type)
{
    if (m == MFCT('T', 'C', 'H')) {
        switch (type) {
        case 0x43: return WM_MEDIUM_HEAT;
        case 0x62: return WM_MEDIUM_WARM_WATER;
        case 0x72: return WM_MEDIUM_WATER;
        case 0x80: return WM_MEDIUM_HCA;
        case 0xF0: return WM_MEDIUM_SMOKE;
        default: break;
        }
    }
    switch (type) {
    case 0x02: return WM_MEDIUM_ELECTRICITY;
    case 0x03: return WM_MEDIUM_GAS;
    case 0x04:
    case 0x0C:
    case 0x0D: return WM_MEDIUM_HEAT;
    case 0x06:
    case 0x15: return WM_MEDIUM_WARM_WATER;
    case 0x07:
    case 0x16:
    case 0x17:
    case 0x28: return WM_MEDIUM_WATER;
    case 0x08: return WM_MEDIUM_HCA;
    case 0x0A:
    case 0x0B: return WM_MEDIUM_COOLING;
    case 0x1A: return WM_MEDIUM_SMOKE;
    case 0x1B:
    case 0x18:
    case 0x2A: return WM_MEDIUM_SENSOR;
    case 0x36:
    case 0x37: return WM_MEDIUM_CONVERTER;
    case 0x32:
    case 0x33: return WM_MEDIUM_REPEATER;
    default: return WM_MEDIUM_OTHER;
    }
}

/* ------------------------------------------------------------- the records */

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

/* The value of the data, false when it is marked invalid or unreadable. */
static bool data_value(uint8_t dif, const uint8_t *d, int n, double *out)
{
    const int t = dif & 0x0F;
    if (t >= 9 && t <= 0x0E && t != 0x0D) {
        /* BCD, least significant byte first; an F in the top digit is a minus. */
        double v = 0;
        bool neg = false;
        for (int i = n - 1; i >= 0; i--) {
            uint8_t hi = (uint8_t)(d[i] >> 4);
            const uint8_t lo = (uint8_t)(d[i] & 0x0F);
            if (i == n - 1 && hi == 0x0F) {
                neg = true;
                hi = 0;
            }
            if (hi > 9 || lo > 9) {
                return false;
            }
            v = v * 100 + hi * 10 + lo;
        }
        *out = neg ? -v : v;
        return true;
    }
    if (t == 5) {
        const uint32_t u = (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
        float fl;
        memcpy(&fl, &u, sizeof fl);
        *out = fl;
        return true;
    }
    if (n == 0 || n > 8) {
        return false;
    }
    uint64_t u = 0;
    for (int i = n - 1; i >= 0; i--) {
        u = (u << 8) | d[i];
    }
    if (n < 8 && (u >> (8 * n - 1)) & 1) {
        u |= ~0ULL << (8 * n); /* sign-extend */
    }
    *out = (double)(int64_t)u;
    return true;
}

/* EN 13757-3 table 10, the primary VIFs this app shows. */
static wm_quantity_t vif_quantity(uint8_t vif, int *exp10)
{
    const int n = vif & 7;
    const int n3 = vif & 3;
    if (vif <= 0x07) {
        *exp10 = n - 3;
        return WM_Q_ENERGY;
    }
    if (vif <= 0x0F) {
        *exp10 = n; /* J; parse_records turns it into Wh */
        return WM_Q_ENERGY;
    }
    if (vif <= 0x17) {
        *exp10 = n - 6;
        return WM_Q_VOLUME;
    }
    if (vif <= 0x1F) {
        *exp10 = n - 3;
        return WM_Q_MASS;
    }
    if (vif >= 0x28 && vif <= 0x2F) {
        *exp10 = n - 3;
        return WM_Q_POWER;
    }
    if (vif >= 0x38 && vif <= 0x3F) {
        *exp10 = n - 6;
        return WM_Q_FLOW;
    }
    if (vif >= 0x58 && vif <= 0x5B) {
        *exp10 = n3 - 3;
        return WM_Q_FLOW_TEMP;
    }
    if (vif >= 0x5C && vif <= 0x5F) {
        *exp10 = n3 - 3;
        return WM_Q_RETURN_TEMP;
    }
    if (vif >= 0x60 && vif <= 0x63) {
        *exp10 = n3 - 3;
        return WM_Q_TEMP_DIFF;
    }
    if (vif >= 0x64 && vif <= 0x67) {
        *exp10 = n3 - 3;
        return WM_Q_EXT_TEMP;
    }
    if (vif >= 0x68 && vif <= 0x6B) {
        *exp10 = n3 - 3;
        return WM_Q_PRESSURE;
    }
    *exp10 = 0;
    if (vif == 0x6C) {
        return WM_Q_DATE;
    }
    if (vif == 0x6D) {
        return WM_Q_DATETIME;
    }
    if (vif == 0x6E) {
        return WM_Q_HCA;
    }
    return WM_Q_NONE;
}

/* Type G: day, month and year in two bytes. */
static uint32_t date_g(const uint8_t *d)
{
    const uint32_t day = d[0] & 0x1F;
    const uint32_t month = d[1] & 0x0F;
    const uint32_t year = 2000u + (((d[0] & 0xE0u) >> 5) | ((d[1] & 0xF0u) >> 1));
    return year * 10000u + month * 100u + day;
}

typedef enum { DIB_OK, DIB_END, DIB_BAD } dib_t;

/* The data information block: DIF and DIFEs. DIB_END at a manufacturer's
 * data or "more records follow"; DIB_BAD where no meter's response goes. */
static dib_t read_dib(const uint8_t *b, size_t *p, size_t end, uint8_t *dif, uint32_t *storage, uint8_t *function)
{
    *dif = b[(*p)++];
    if ((*dif & 0x0F) == 0x0F) {
        return DIB_END;
    }
    if ((*dif & 0x07) == 0) {
        return DIB_BAD; /* "no data" and "selection for readout": a request's, not a meter's */
    }
    *storage = (*dif >> 6) & 1;
    *function = (uint8_t)((*dif >> 4) & 3);
    uint8_t dife = *dif;
    int shift = 1;
    while ((dife & 0x80) && *p < end) {
        if (shift > 1 + 4 * 10) {
            return DIB_BAD; /* ten DIFEs at most */
        }
        dife = b[(*p)++];
        if (shift < 29) {
            *storage |= (uint32_t)(dife & 0x0F) << shift;
        }
        shift += 4;
    }
    return *p < end ? DIB_OK : DIB_BAD;
}

/* The value information block: VIF and VIFEs. known is false for what this
 * app does not show (plain-text units, the extension tables, manufacturer
 * VIFs). */
static bool read_vib(const uint8_t *b, size_t *p, size_t end, uint8_t *primary, bool *known)
{
    uint8_t vif = b[(*p)++];
    *primary = (uint8_t)(vif & 0x7F);
    *known = true;
    if (*primary == 0x7C) {
        if (*p >= end) {
            return false;
        }
        *p += 1u + b[*p]; /* plain-text unit */
        *known = false;
    } else if (vif == 0xFD || vif == 0xFB) {
        if (*p >= end) {
            return false;
        }
        *known = false;
        vif = b[(*p)++];
    } else if (*primary == 0x7F) {
        *known = false;
    }
    while ((vif & 0x80) && *p < end) {
        vif = b[(*p)++]; /* VIF extensions: not shown */
    }
    return true;
}

/* One record's value from its n bytes at d; false when it cannot be one. */
static bool record_value(wm_record_t *r, uint8_t dif, uint8_t primary, int exp10, const uint8_t *d, int n)
{
    if (r->q == WM_Q_DATE || r->q == WM_Q_DATETIME) {
        if (r->q == WM_Q_DATE && n == 2) {
            r->value = date_g(d);
            return true;
        }
        if (r->q == WM_Q_DATETIME && n == 4) {
            r->value = date_g(d + 2);
            r->minutes = (uint16_t)((d[1] & 0x1F) * 60 + (d[0] & 0x3F));
            return true;
        }
        return false;
    }
    double v = 0;
    if (!data_value(dif, d, n, &v)) {
        return false;
    }
    if (primary >= 0x08 && primary <= 0x0F) {
        v /= 3600.0; /* J to Wh */
    }
    r->value = v * pow10i(exp10);
    return true;
}

/* The records, or none: a walk that runs off the end or meets a length that
 * cannot be is a manufacturer's own layout read as if it were DIF/VIF
 * (Apator's, for one), and what it found on the way only looks like values. */
static bool walk_records(wm_frame_t *f)
{
    const uint8_t *b = f->data;
    size_t p = f->data_at;
    const size_t end = f->data_at + f->data_len;
    while (p < end && f->records < WM_RECORDS_MAX) {
        if (b[p] == 0x2F) {
            p++; /* filler */
            continue;
        }
        uint8_t dif;
        uint32_t storage = 0;
        uint8_t function = 0;
        const dib_t dib = read_dib(b, &p, end, &dif, &storage, &function);
        if (dib != DIB_OK) {
            return dib == DIB_END;
        }
        uint8_t primary;
        bool known;
        if (!read_vib(b, &p, end, &primary, &known)) {
            return false;
        }
        int n = data_len(dif);
        if (n == -1) {
            if (p >= end || b[p] >= 0xC0) {
                return false;
            }
            n = b[p++];
            known = false;
        }
        if (n < 0 || p + (size_t)n > end) {
            return false;
        }
        int exp10 = 0;
        const wm_quantity_t q = known ? vif_quantity(primary, &exp10) : WM_Q_NONE;
        if (q != WM_Q_NONE && n > 0) {
            wm_record_t *r = &f->rec[f->records];
            memset(r, 0, sizeof *r);
            r->q = q;
            r->function = function;
            r->storage = storage;
            if (record_value(r, dif, primary, exp10, b + p, n)) {
                f->records++;
            }
        }
        p += (size_t)n;
    }
    return p == end || f->records == WM_RECORDS_MAX;
}

static void parse_records(wm_frame_t *f)
{
    if (!walk_records(f)) {
        f->records = 0;
    }
}

/* ------------------------------------------------------------------ layers */

static bool compact5_type(uint8_t ver, uint8_t type)
{
    return (ver == 0x45 && (type == 0x04 || type == 0xC3 || type == 0x43)) ||
           (ver == 0x22 && type == 0x43) || (ver == 0x39 && type == 0x43);
}

static void derive(const uint8_t key[16], uint8_t dc, const uint8_t mcr[4], const uint8_t id[4], uint8_t out[16])
{
    uint8_t in[16];
    in[0] = dc;
    memcpy(in + 1, mcr, 4);
    memcpy(in + 5, id, 4);
    memset(in + 9, 0x07, 7);
    wm_aes_cmac(key, in, sizeof in, out);
}

/* The ELL's AES-CTR over everything after its session number; the payload
 * CRC that follows the session number checks the key. */
static bool ell_ctr(wm_frame_t *f, size_t sn_at, const uint8_t *key, size_t n)
{
    uint8_t iv[16];
    iv[0] = (uint8_t)f->m;
    iv[1] = (uint8_t)(f->m >> 8);
    memcpy(iv + 2, f->a, 6);
    iv[8] = (uint8_t)(f->ell_cc & ~0x12);
    memcpy(iv + 9, f->data + sn_at, 4);
    iv[13] = iv[14] = iv[15] = 0;
    wm_aes_t a;
    wm_aes_init(&a, key);
    for (size_t at = sn_at + 4; at < n; at += 16) {
        uint8_t ks[16];
        wm_aes_encrypt(&a, iv, ks);
        for (size_t i = 0; i < 16 && at + i < n; i++) {
            f->data[at + i] ^= ks[i];
        }
        for (int i = 15; i >= 0 && ++iv[i] == 0; i--) {
        }
    }
    const size_t crc_at = sn_at + 4;
    const uint16_t want = (uint16_t)(f->data[crc_at] | (f->data[crc_at + 1] << 8));
    return crc16(f->data + crc_at + 2, n - crc_at - 2) == want;
}

static size_t parse_ell(wm_frame_t *f, size_t p, size_t n, const uint8_t *key, bool *stop)
{
    static const uint8_t LEN[4] = {2, 8, 10, 16}; /* 8C, 8D, 8E, 8F */
    f->ell = true;
    f->ell_ci = f->data[p];
    const size_t len = LEN[f->ell_ci - 0x8C];
    if (p + 1 + len > n) {
        *stop = true;
        return n;
    }
    f->ell_cc = f->data[p + 1];
    f->ell_acc = f->data[p + 2];
    const bool has_sn = f->ell_ci == 0x8D || f->ell_ci == 0x8F;
    if (has_sn) {
        const size_t sn_at = p + 1 + (f->ell_ci == 0x8F ? 10 : 2);
        const int sec = f->data[sn_at + 3] >> 5;
        if (sec == 1) {
            if (!key) {
                f->sec = WM_ENCRYPTED;
                *stop = true;
            } else if (ell_ctr(f, sn_at, key, n)) {
                f->sec = WM_DECRYPTED;
            } else {
                f->sec = WM_BAD_KEY;
                *stop = true;
            }
        } else if (sec != 0) {
            f->sec = WM_UNSUPPORTED;
            *stop = true;
        }
    }
    return p + 1 + len;
}

static size_t parse_afl(wm_frame_t *f, size_t p, size_t n, bool *stop)
{
    if (p + 2 > n) {
        *stop = true;
        return n;
    }
    const size_t len = f->data[p + 1];
    const size_t next = p + 2 + len;
    if (next > n || len < 2) {
        *stop = true;
        return n;
    }
    f->afl = true;
    size_t q = p + 2;
    f->afl_fc = (uint16_t)(f->data[q] | (f->data[q + 1] << 8));
    q += 2;
    if ((f->afl_fc & 0x2000) && q < next) {
        f->afl_mcl = f->data[q++];
    }
    if (f->afl_fc & 0x0200) {
        q += 2; /* key information */
    }
    if ((f->afl_fc & 0x0800) && q + 4 <= next) {
        memcpy(f->afl_mcr, f->data + q, 4);
        f->afl_has_mcr = true;
        q += 4;
    }
    if (f->afl_fc & 0x0400) {
        static const uint8_t MAC_LEN[16] = {0, 0, 0, 2, 4, 8, 12, 16, 12};
        const uint8_t ml = MAC_LEN[f->afl_mcl & 0x0F];
        if (ml && q + ml <= next) {
            memcpy(f->afl_mac, f->data + q, ml);
            f->afl_mac_len = ml;
        }
    }
    return next;
}

/* The TPL header: the address (long), ACC, STS and the configuration word. */
static size_t parse_tpl(wm_frame_t *f, size_t p, size_t n, bool *stop)
{
    f->tpl_ci = f->data[p];
    f->tpl_at = p;
    p++;
    if (f->tpl_ci == 0x72) {
        if (p + 8 > n) {
            *stop = true;
            return n;
        }
        f->tpl_long = true;
        memcpy(f->tpl_a, f->data + p, 4);
        f->tpl_m = (uint16_t)(f->data[p + 4] | (f->data[p + 5] << 8));
        f->tpl_a[4] = f->data[p + 6];
        f->tpl_a[5] = f->data[p + 7];
        p += 8;
    } else if (f->tpl_ci != 0x7A) {
        return p; /* 0x78: no header; the manufacturer's CIs: their own layout */
    }
    if (p + 4 > n) {
        *stop = true;
        return n;
    }
    f->acc = f->data[p];
    f->sts = f->data[p + 1];
    f->cfg = (uint16_t)(f->data[p + 2] | (f->data[p + 3] << 8));
    p += 4;
    f->sec_mode = (uint8_t)((f->cfg >> 8) & 0x1F);
    if (f->sec_mode == 5 || f->sec_mode == 7) {
        f->enc_blocks = (uint8_t)((f->cfg >> 4) & 0x0F);
    }
    if (f->sec_mode == 7) {
        if (p >= n) {
            *stop = true;
            return n;
        }
        f->cfg_ext = f->data[p++];
    }
    return p;
}

/* Mode 5 or 7 over data[p..n). */
static void decrypt_tpl(wm_frame_t *f, const uint8_t *frame, size_t p, size_t n, const uint8_t *key)
{
    size_t bytes = f->enc_blocks ? (size_t)f->enc_blocks * 16 : n - p;
    if (bytes > n - p) {
        bytes = n - p;
    }
    bytes -= bytes % 16;
    if (bytes < 16) {
        f->sec = WM_BAD_KEY;
        return;
    }
    uint16_t m;
    const uint8_t *a;
    wm_meter_address(f, &m, &a);
    uint8_t iv[16] = {0};
    uint8_t k[16];
    if (f->sec_mode == 5) {
        iv[0] = (uint8_t)m;
        iv[1] = (uint8_t)(m >> 8);
        memcpy(iv + 2, a, 6);
        memset(iv + 8, f->acc, 8);
        memcpy(k, key, 16);
    } else {
        const int kdf = (f->cfg_ext >> 4) & 3;
        if (kdf != 1 || !f->afl_has_mcr) {
            f->sec = WM_UNSUPPORTED;
            return;
        }
        derive(key, 0x00, f->afl_mcr, a, k);
        if (f->afl_mac_len) {
            uint8_t kmac[16];
            derive(key, 0x01, f->afl_mcr, a, kmac);
            uint8_t in[WM_FRAME_MAX + 5];
            in[0] = f->afl_mcl;
            memcpy(in + 1, f->afl_mcr, 4);
            memcpy(in + 5, frame + f->tpl_at, n - f->tpl_at);
            uint8_t mac[16];
            wm_aes_cmac(kmac, in, 5 + n - f->tpl_at, mac);
            f->mac_ok = memcmp(mac, f->afl_mac, f->afl_mac_len) == 0;
        }
    }
    wm_aes_t aes;
    wm_aes_init(&aes, k);
    wm_aes_cbc_decrypt(&aes, iv, f->data + p, f->data + p, bytes);
    if (f->data[p] == 0x2F && f->data[p + 1] == 0x2F) {
        f->sec = WM_DECRYPTED;
        f->data_len = bytes; /* what follows the encrypted part is not data */
    } else {
        f->sec = WM_BAD_KEY;
    }
}

bool wm_frame_parse(const uint8_t *frame, size_t n, const uint8_t *key, wm_frame_t *f)
{
    memset(f, 0, sizeof *f);
    if (n < 10) {
        return false;
    }
    if (n > WM_FRAME_MAX) {
        n = WM_FRAME_MAX;
    }
    memcpy(f->data, frame, n);
    f->c = frame[0];
    f->m = (uint16_t)(frame[1] | (frame[2] << 8));
    memcpy(f->a, frame + 3, 6);
    f->ci = frame[9];
    f->sec = WM_PLAIN;

    bool stop = false;
    size_t p = 9;
    if (f->data[p] >= 0x8C && f->data[p] <= 0x8F) {
        p = parse_ell(f, p, n, key, &stop);
    }
    if (!stop && p < n && f->data[p] == 0x90) {
        p = parse_afl(f, p, n, &stop);
    }
    if (stop || p >= n) {
        return true;
    }
    p = parse_tpl(f, p, n, &stop);
    if (stop) {
        return true;
    }
    f->data_at = p;
    f->data_len = n - p;

    if (f->tpl_ci >= 0xA0 && f->tpl_ci <= 0xB7) {
        /* Techem Compact V: 3 bytes, the last period (3), 1, this one (3). */
        if (f->m == MFCT('T', 'C', 'H') && compact5_type(f->a[4], f->a[5]) && n - p >= 10) {
            const uint8_t *d = f->data + p;
            f->compact5 = true;
            f->c5_previous = (uint32_t)d[3] | ((uint32_t)d[4] << 8) | ((uint32_t)d[5] << 16);
            f->c5_current = (uint32_t)d[7] | ((uint32_t)d[8] << 8) | ((uint32_t)d[9] << 16);
        }
        return true;
    }
    if (f->sec_mode == 5 || f->sec_mode == 7) {
        if (n - p >= 2 && f->data[p] == 0x2F && f->data[p + 1] == 0x2F) {
            f->sec = WM_PLAIN; /* says encrypted, is not */
        } else if (!key) {
            f->sec = WM_ENCRYPTED;
            return true;
        } else {
            decrypt_tpl(f, frame, p, n, key);
            if (f->sec != WM_DECRYPTED) {
                return true;
            }
        }
    } else if (f->sec_mode != 0) {
        f->sec = WM_UNSUPPORTED;
        return true;
    }
    if (f->tpl_ci == 0x72 || f->tpl_ci == 0x7A || f->tpl_ci == 0x78) {
        parse_records(f);
    }
    return true;
}

/* ------------------------------------------------------------------- keys */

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

/* n hex digits at s into out (n / 2 bytes, in order); false unless all are. */
static bool hex_bytes(const char *s, size_t n, uint8_t *out)
{
    for (size_t i = 0; i < n; i++) {
        const int v = hexval(s[i]);
        if (v < 0) {
            return false;
        }
        if (i % 2 == 0) {
            out[i / 2] = (uint8_t)(v << 4);
        } else {
            out[i / 2] |= (uint8_t)v;
        }
    }
    return true;
}

static const char *skip_space(const char *s)
{
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    return s;
}

static size_t token(const char *s)
{
    size_t n = 0;
    while (s[n] && s[n] != ' ' && s[n] != '\t' && s[n] != '\n' && s[n] != '\r' && s[n] != '#') {
        n++;
    }
    return n;
}

int wm_keys_parse(const char *text, wm_key_t *keys, int max)
{
    int count = 0;
    const char *line = text;
    while (line && *line && count < max) {
        const char *s = skip_space(line);
        const char *eol = strchr(s, '\n');
        wm_key_t k;
        memset(&k, 0, sizeof k);
        const size_t idn = token(s);
        uint8_t id_be[4];
        if (idn == 8 && hex_bytes(s, 8, id_be)) {
            for (int i = 0; i < 4; i++) {
                k.id[i] = id_be[3 - i];
            }
            const char *ks = skip_space(s + idn);
            if (token(ks) == 32 && hex_bytes(ks, 32, k.key)) {
                const char *ls = skip_space(ks + 32);
                size_t ln = 0;
                while (ls[ln] && ls[ln] != '\n' && ls[ln] != '\r' && ls[ln] != '#' && ln + 1 < sizeof k.label) {
                    k.label[ln] = ls[ln];
                    ln++;
                }
                while (ln && (k.label[ln - 1] == ' ' || k.label[ln - 1] == '\t')) {
                    k.label[--ln] = '\0';
                }
                keys[count++] = k;
            }
        }
        line = eol ? eol + 1 : NULL;
    }
    return count;
}
