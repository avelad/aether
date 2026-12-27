/* Broadcast messages' contents (cl_rrc.h). */
#include <string.h>

#include "cl_rrc.h"

typedef struct {
    const uint8_t *b;
    int n, i;
    bool bad;
} rd_t;

static uint32_t u(rd_t *r, int bits)
{
    if (bits > r->n - r->i) {
        r->bad = true;
        r->i = r->n;
        return 0;
    }
    uint32_t v = 0;
    while (bits--) {
        v = v << 1 | r->b[r->i++];
    }
    return v;
}
static bool flag(rd_t *r)
{
    return u(r, 1);
}
/* `n` presence bits, the first in bit n - 1. */
#define HAS(p, n, i) ((p) >> ((n) - 1 - (i)) & 1)
static void skip(rd_t *r, int bits)
{
    if (bits < 0 || bits > r->n - r->i) {
        r->bad = true;
        r->i = r->n;
        return;
    }
    r->i += bits;
}
static void opt(rd_t *r, bool there, int bits)
{
    if (there) {
        skip(r, bits);
    }
}
/* An open type's length in octets. */
static int octets(rd_t *r)
{
    if (!flag(r)) {
        return (int)u(r, 7);
    }
    if (flag(r)) {
        r->bad = true; /* fragmented: past 16 KB */
        return 0;
    }
    return (int)u(r, 14);
}
typedef void (*ext_fn)(rd_t *r, int group, cl_info_t *o);
/* Extension additions: each present group is an open type, 1 on. */
static void extensions(rd_t *r, ext_fn fn, cl_info_t *o)
{
    if (flag(r)) {
        r->bad = true; /* more than 64 of them */
        return;
    }
    const int count = (int)u(r, 6) + 1;
    uint8_t there[64];
    for (int i = 0; i < count; i++) {
        there[i] = flag(r);
    }
    for (int i = 0; i < count && !r->bad; i++) {
        if (!there[i]) {
            continue;
        }
        const int bits = 8 * octets(r);
        const int from = r->i;
        skip(r, bits);
        if (fn && !r->bad) {
            rd_t g = {r->b, from + bits, from, false};
            fn(&g, i + 1, o);
        }
    }
}

/* ---- frequencies ---- */

typedef struct {
    uint16_t band;
    uint32_t khz, first, last;
} lte_band_t;
/* TS 36.101 table 5.7.3-1, downlink. */
static const lte_band_t LTE_BANDS[] = {{1, 2110000, 0, 599}, {2, 1930000, 600, 1199},
    {3, 1805000, 1200, 1949}, {4, 2110000, 1950, 2399}, {5, 869000, 2400, 2649}, {7, 2620000, 2750, 3449},
    {8, 925000, 3450, 3799}, {12, 729000, 5010, 5179}, {13, 746000, 5180, 5279}, {17, 734000, 5730, 5849},
    {20, 791000, 6150, 6449}, {25, 1930000, 8040, 8689}, {26, 859000, 8690, 9039}, {28, 758000, 9210, 9659},
    {32, 1452000, 9920, 10359}, {38, 2570000, 37750, 38249}, {39, 1880000, 38250, 38649},
    {40, 2300000, 38650, 39649}, {41, 2496000, 39650, 41589}, {42, 3400000, 41590, 43589},
    {43, 3600000, 43590, 45589}, {66, 2110000, 66436, 67335}, {71, 617000, 68586, 68935}};

uint32_t cl_earfcn_khz(uint32_t earfcn, uint16_t *band)
{
    for (unsigned i = 0; i < sizeof LTE_BANDS / sizeof LTE_BANDS[0]; i++) {
        const lte_band_t *b = &LTE_BANDS[i];
        if (earfcn >= b->first && earfcn <= b->last) {
            *band = b->band;
            return b->khz + 100 * (earfcn - b->first);
        }
    }
    *band = 0;
    return 0;
}
/* TS 38.104 table 5.4.2.1-1. */
uint32_t cl_nrarfcn_khz(uint32_t arfcn)
{
    if (arfcn < 600000) {
        return arfcn * 5;
    }
    return arfcn < 2016667 ? 3000000 + (arfcn - 600000) * 15 : 0;
}
uint16_t cl_band_of(uint32_t khz, bool nr)
{
    /* TS 38.104 table 5.2-1: those in use, the common one first where they overlap. */
    static const struct {
        uint16_t band;
        uint32_t lo, hi;
    } NR[] = {{28, 758000, 803000}, {20, 791000, 821000}, {5, 869000, 894000}, {8, 925000, 960000},
        {3, 1805000, 1880000}, {2, 1930000, 1990000}, {1, 2110000, 2170000}, {66, 2110000, 2200000},
        {40, 2300000, 2400000}, {38, 2570000, 2620000}, {41, 2496000, 2690000}, {7, 2620000, 2690000},
        {78, 3300000, 3800000}, {77, 3300000, 4200000}, {79, 4400000, 5000000}, {71, 617000, 652000}};
    if (nr) {
        for (unsigned i = 0; i < sizeof NR / sizeof NR[0]; i++) {
            if (khz >= NR[i].lo && khz <= NR[i].hi) {
                return NR[i].band;
            }
        }
        return 0;
    }
    for (unsigned i = 0; i < sizeof LTE_BANDS / sizeof LTE_BANDS[0]; i++) {
        const lte_band_t *b = &LTE_BANDS[i];
        if (khz >= b->khz && khz <= b->khz + 100 * (b->last - b->first + 1)) {
            return b->band;
        }
    }
    return 0;
}

/* The entry of a frequency, made if it is new; a spare when there is no room. */
static cl_nb_t *neighbour(cl_info_t *o, uint8_t tech, uint32_t khz, uint16_t band)
{
    static cl_nb_t spare;
    for (int i = 0; i < o->nb_count; i++) {
        if (o->nb[i].tech == tech && o->nb[i].khz == khz && !o->nb[i].same) {
            return &o->nb[i];
        }
    }
    cl_nb_t *x = o->nb_count < CL_NB_MAX && khz ? &o->nb[o->nb_count++] : &spare;
    memset(x, 0, sizeof *x);
    x->tech = tech;
    x->khz = x->khz_top = khz;
    x->band = band;
    x->channels = 1;
    return x;
}
static void add_pci(cl_nb_t *x, uint16_t pci)
{
    for (int i = 0; i < x->pci_count; i++) {
        if (x->pci[i] == pci) {
            return;
        }
    }
    if (x->pci_count < CL_PCI_MAX) {
        x->pci[x->pci_count++] = pci;
    }
}

/* ---- shared ---- */

static uint16_t digits(rd_t *r, int n)
{
    uint16_t v = 0;
    while (n--) {
        const uint32_t d = u(r, 4);
        if (d > 9) {
            r->bad = true;
        }
        v = (uint16_t)(v * 10 + d);
    }
    return v;
}
/* A network's identity; the country is left out when it is the last one's. */
static cl_plmn_t plmn(rd_t *r, uint16_t *mcc)
{
    cl_plmn_t p = {0};
    if (flag(r)) {
        *mcc = digits(r, 3);
    }
    p.mcc = *mcc;
    p.mnc_digits = (uint8_t)(2 + u(r, 1));
    p.mnc = digits(r, p.mnc_digits);
    return p;
}
static void pci_range(rd_t *r, int bits)
{
    const bool range = flag(r);
    skip(r, bits);
    opt(r, range, 4);
}

/* ---- 4G ---- */

bool cl_rrc_lte_sib1(const uint8_t *b, int n, cl_info_t *o)
{
    rd_t r = {b, n, 0, false};
    if (u(&r, 2) != 1) {
        return false; /* not a SIB1 */
    }
    const uint32_t p = u(&r, 3); /* p-Max, tdd-Config, nonCriticalExtension */
    const bool csg = flag(&r);
    const int count = (int)u(&r, 3) + 1;
    uint16_t mcc = 0;
    o->plmn_count = 0;
    for (int i = 0; i < count; i++) {
        cl_plmn_t q = plmn(&r, &mcc);
        skip(&r, 1); /* cellReservedForOperatorUse */
        if (i < CL_PLMN_MAX) {
            o->plmn[o->plmn_count++] = q;
        }
    }
    o->has_tac = true;
    o->tac = u(&r, 16);
    o->cell_id = u(&r, 28);
    o->barred = !flag(&r);
    skip(&r, 2);
    opt(&r, csg, 27);
    const bool off = flag(&r);
    skip(&r, 6);
    opt(&r, off, 3);
    opt(&r, HAS(p, 3, 0), 6);
    o->band = (uint16_t)(u(&r, 6) + 1);
    const int si = (int)u(&r, 5) + 1;
    o->si_count = 0;
    for (int i = 0; i < si; i++) {
        cl_si_t s = {.period = (uint16_t)(8 << u(&r, 3)), .sibs = i ? 0 : 1u << 2};
        const int types = (int)u(&r, 5);
        for (int k = 0; k < types; k++) {
            if (flag(&r)) {
                /* sibType19, 20, 21, 24, 25, 26: the ones past the first sixteen */
                static const uint8_t EXT[6] = {19, 20, 21, 24, 25, 26};
                const uint32_t x = u(&r, 7);
                s.sibs |= x < 6 ? 1u << EXT[x] : 0;
            } else {
                s.sibs |= 1u << (3 + u(&r, 4));
            }
        }
        if (i < CL_SI_MAX) {
            o->si[o->si_count++] = s;
        }
    }
    opt(&r, HAS(p, 3, 1), 7);
    static const uint8_t W[8] = {1, 2, 5, 10, 15, 20, 40, 0};
    o->si_window = W[u(&r, 3)];
    o->sib1 = !r.bad && o->si_window;
    return o->sib1;
}

/* SIB2's tenth addition (release 15): 5G on offer, one bit a network. */
static void sib2_ext(rd_t *r, int group, cl_info_t *o)
{
    if (group != 10 || !flag(r)) {
        return;
    }
    const int count = (int)u(r, 3) + 1;
    for (int i = 0; i < count; i++) {
        const bool on = flag(r);
        if (!r->bad && i < o->plmn_count) {
            o->plmn[i].five_g = on;
        }
    }
}
static void sib2(rd_t *r, cl_info_t *o)
{
    const bool ext = flag(r);
    const bool access = flag(r);
    const bool mbsfn = flag(r);
    if (access) {
        const bool sig = flag(r);
        const bool data = flag(r);
        skip(r, 1);
        opt(r, sig, 12);
        opt(r, data, 12);
    }
    const bool common_ext = flag(r);
    skip(r, 1); /* rach-ConfigCommon's extension bit: its additions are not sent here */
    const bool group_a = flag(r);
    skip(r, 4);
    if (group_a) {
        const bool more = flag(r);
        skip(r, 9);
        if (more) {
            r->bad = true;
        }
    }
    skip(r, 6 + 10 + 3 + 2 + 5 + 28);
    o->ref_power = (int8_t)((int)u(r, 7) - 60);
    o->has_power = !r->bad;
    skip(r, 2);
    skip(r, 2 + 1 + 7 + 1 + 1 + 5 + 1 + 3); /* PUSCH */
    skip(r, 2 + 7 + 3 + 11);                /* PUCCH */
    if (flag(r)) {                          /* sounding */
        const bool pts = flag(r);
        skip(r, 3 + 4 + 1);
        opt(r, pts, 0);
    }
    skip(r, 8 + 3 + 5 + 10 + 3 + 1); /* uplink power, prefix */
    if (common_ext) {
        extensions(r, NULL, o);
    }
    const bool timers_ext = flag(r);
    skip(r, 18);
    if (timers_ext) {
        extensions(r, NULL, o);
    }
    const bool ul = flag(r);
    const bool ul_bw = flag(r);
    opt(r, ul, 16);
    opt(r, ul_bw, 3);
    skip(r, 5);
    if (mbsfn) {
        const int count = (int)u(r, 3) + 1;
        for (int i = 0; i < count; i++) {
            skip(r, 6);
            skip(r, flag(r) ? 24 : 6);
        }
    }
    skip(r, 3);
    if (ext) {
        extensions(r, sib2_ext, o);
    }
}
static void sib3(rd_t *r, cl_info_t *o)
{
    const bool ext = flag(r);
    const bool speed = flag(r);
    skip(r, 4);
    opt(r, speed, 18);
    opt(r, flag(r), 5);
    skip(r, 5 + 3);
    const uint32_t p = u(r, 4);
    skip(r, 6);
    opt(r, HAS(p, 4, 0), 6);
    opt(r, HAS(p, 4, 1), 5);
    opt(r, HAS(p, 4, 2), 3);
    skip(r, 6);
    opt(r, HAS(p, 4, 3), 4);
    if (ext) {
        extensions(r, NULL, o);
    }
}
/* The lists of cells on the cell's own frequency, 4G's and NB-IoT's: those to
 * go to, then those not to. */
static void same_cells(rd_t *r, cl_info_t *o, uint8_t tech, bool near, bool excluded)
{
    if (near) {
        cl_nb_t *x = NULL;
        for (int i = 0; i < o->nb_count; i++) {
            x = o->nb[i].same ? &o->nb[i] : x;
        }
        if (!x) {
            x = neighbour(o, tech, 1, 0);
            x->same = true;
            x->khz = x->khz_top = 0;
        }
        const int count = (int)u(r, 4) + 1;
        for (int i = 0; i < count; i++) {
            skip(r, 1);
            const uint16_t pci = (uint16_t)u(r, 9);
            skip(r, 5);
            if (!r->bad) {
                add_pci(x, pci);
            }
        }
    }
    if (excluded) {
        const int count = (int)u(r, 4) + 1;
        for (int i = 0; i < count; i++) {
            pci_range(r, 9);
        }
    }
}
static void sib4(rd_t *r, cl_info_t *o)
{
    const bool ext = flag(r);
    const uint32_t p = u(r, 3);
    same_cells(r, o, 4, HAS(p, 3, 0), HAS(p, 3, 1));
    if (HAS(p, 3, 2)) {
        pci_range(r, 9);
    }
    if (ext) {
        extensions(r, NULL, o);
    }
}
static void sib5(rd_t *r, cl_info_t *o)
{
    const bool ext = flag(r);
    const int count = (int)u(r, 3) + 1;
    for (int i = 0; i < count && !r->bad; i++) {
        const uint32_t p =
            u(r, 7); /* extension, p-Max, t-ReselectionSF, priority, q-Offset, cells, blocked */
        uint16_t band;
        const uint32_t khz = cl_earfcn_khz(u(r, 16), &band);
        skip(r, 6);
        opt(r, HAS(p, 7, 1), 6);
        skip(r, 3);
        opt(r, HAS(p, 7, 2), 4);
        skip(r, 10 + 3 + 1);
        opt(r, HAS(p, 7, 3), 3);
        skip(r, 2);
        opt(r, HAS(p, 7, 4), 5);
        if (r->bad) {
            return;
        }
        cl_nb_t *x = neighbour(o, 4, khz, band);
        if (HAS(p, 7, 5)) {
            const int cells = (int)u(r, 4) + 1;
            for (int k = 0; k < cells; k++) {
                const uint16_t pci = (uint16_t)u(r, 9);
                skip(r, 5);
                if (!r->bad) {
                    add_pci(x, pci);
                }
            }
        }
        if (HAS(p, 7, 6)) {
            const int cells = (int)u(r, 4) + 1;
            for (int k = 0; k < cells; k++) {
                pci_range(r, 9);
            }
        }
        if (HAS(p, 7, 0)) {
            extensions(r, NULL, o);
        }
    }
    if (ext) {
        extensions(r, NULL, o);
    }
}
/* 3G, FDD (TS 25.101 5.4.4). */
static uint32_t uarfcn_khz(uint32_t n, uint16_t *band)
{
    if (n >= 10562 && n <= 10838) {
        *band = 1;
        return n * 200;
    }
    if (n >= 2937 && n <= 3088) {
        *band = 8;
        return n * 200 + 340000;
    }
    if (n >= 4357 && n <= 4458) {
        *band = 5;
        return n * 200;
    }
    if (n >= 9662 && n <= 9938) {
        *band = 2;
        return n * 200;
    }
    *band = 0;
    return 0;
}
static void sib6(rd_t *r, cl_info_t *o)
{
    const bool ext = flag(r);
    const uint32_t p = u(r, 3);
    if (HAS(p, 3, 0)) {
        const int count = (int)u(r, 4) + 1;
        for (int i = 0; i < count && !r->bad; i++) {
            const bool more = flag(r);
            const bool prio = flag(r);
            uint16_t band;
            const uint32_t khz = uarfcn_khz(u(r, 14), &band);
            opt(r, prio, 3);
            skip(r, 10 + 6 + 7 + 5);
            if (more) {
                extensions(r, NULL, o);
            }
            if (!r->bad) {
                neighbour(o, 3, khz, band);
            }
        }
    }
    if (HAS(p, 3, 1)) {
        const int count = (int)u(r, 4) + 1; /* 3G TDD: not kept */
        for (int i = 0; i < count && !r->bad; i++) {
            const bool more = flag(r);
            const bool prio = flag(r);
            skip(r, 14);
            opt(r, prio, 3);
            skip(r, 10 + 6 + 7);
            if (more) {
                extensions(r, NULL, o);
            }
        }
    }
    skip(r, 3);
    opt(r, HAS(p, 3, 2), 4);
    if (ext) {
        extensions(r, NULL, o);
    }
}
/* 2G (TS 45.005 clause 2): a channel number needs the band the list says for 512 to 810. */
static uint32_t arfcn_khz(uint32_t n, bool pcs, uint16_t *band)
{
    if (n <= 124 || n >= 975) {
        *band = 900;
        return n <= 124 ? 935000 + 200 * n : 935000 - 200 * (1024 - n);
    }
    if (n >= 128 && n <= 251) {
        *band = 850;
        return 869200 + 200 * (n - 128);
    }
    if (n >= 512 && n <= 885) {
        *band = pcs ? 1900 : 1800;
        return (pcs ? 1930200 : 1805200) + 200 * (n - 512);
    }
    *band = 0;
    return 0;
}
static void gsm(cl_info_t *o, uint32_t n, bool pcs)
{
    uint16_t band;
    const uint32_t khz = arfcn_khz(n % 1024, pcs, &band);
    if (!khz) {
        return;
    }
    for (int i = 0; i < o->nb_count; i++) {
        cl_nb_t *x = &o->nb[i];
        if (x->tech == 2 && x->band == band) {
            x->khz = khz < x->khz ? khz : x->khz;
            x->khz_top = khz > x->khz_top ? khz : x->khz_top;
            x->channels += x->channels < 255;
            return;
        }
    }
    neighbour(o, 2, khz, band);
}
static void sib7(rd_t *r, cl_info_t *o)
{
    const bool ext = flag(r);
    const uint32_t p = u(r, 2);
    /* A second reading would count the channels again. */
    for (int i = 0; i < o->nb_count; i++) {
        if (o->nb[i].tech == 2) {
            o->nb[i--] = o->nb[--o->nb_count];
        }
    }
    skip(r, 3);
    opt(r, HAS(p, 2, 0), 4);
    if (HAS(p, 2, 1)) {
        const int count = (int)u(r, 4) + 1;
        for (int i = 0; i < count && !r->bad; i++) {
            const bool more = flag(r);
            const uint32_t first = u(r, 10);
            const bool pcs = flag(r);
            const uint32_t kind = u(r, 2);
            gsm(o, first, pcs);
            if (kind == 0) { /* a list */
                const int m = (int)u(r, 5);
                for (int k = 0; k < m; k++) {
                    const uint32_t f = u(r, 10);
                    if (!r->bad) {
                        gsm(o, f, pcs);
                    }
                }
            } else if (kind == 1) { /* evenly spaced */
                const uint32_t step = u(r, 3) + 1;
                const int m = (int)u(r, 5);
                for (int k = 1; k <= m; k++) {
                    gsm(o, first + step * (uint32_t)k, pcs);
                }
            } else if (kind == 2) { /* a bitmap */
                const int m = 8 * ((int)u(r, 4) + 1);
                for (int k = 1; k <= m; k++) {
                    if (flag(r)) {
                        gsm(o, first + (uint32_t)k, pcs);
                    }
                }
            } else {
                r->bad = true;
            }
            const bool prio = flag(r);
            const bool pmax = flag(r);
            opt(r, prio, 3);
            skip(r, 8 + 6);
            opt(r, pmax, 6);
            skip(r, 10);
            if (more) {
                extensions(r, NULL, o);
            }
        }
    }
    if (ext) {
        extensions(r, NULL, o);
    }
}
static void nr_bands(rd_t *r)
{
    const int count = (int)u(r, 5) + 1;
    skip(r, 10 * count);
}
/* 5G neighbours (release 15). Each carrier's frequency comes first in its
 * entry; the fields after it are walked to reach the next. */
static void sib24(rd_t *r, cl_info_t *o)
{
    skip(r, 1); /* the message's own extension bit */
    const uint32_t p = u(r, 3);
    if (!HAS(p, 3, 0)) {
        return;
    }
    const int count = (int)u(r, 3) + 1;
    for (int i = 0; i < count && !r->bad; i++) {
        const bool more = flag(r);
        /* bands, SUL bands, timing, RSSI, priority, sub-priority, threshold
         * Q, SUL level, power list, quality, index count, index threshold */
        const uint32_t q = u(r, 12);
        const uint32_t khz = cl_nrarfcn_khz(u(r, 22));
        if (r->bad) {
            return;
        }
        neighbour(o, 5, khz, cl_band_of(khz, true));
        if (HAS(q, 12, 0)) {
            nr_bands(r);
        }
        if (HAS(q, 12, 1)) {
            nr_bands(r);
        }
        if (HAS(q, 12, 2)) {
            const uint32_t k = u(r, 3);
            skip(r, 3 + (int)k);
            skip(r, 3);
        }
        skip(r, 2); /* the block's subcarrier spacing */
        if (HAS(q, 12, 3) || HAS(q, 12, 8) || HAS(q, 12, 11) || more) {
            return; /* not walked: the carriers so far are kept */
        }
        opt(r, HAS(q, 12, 4), 3);
        opt(r, HAS(q, 12, 5), 2);
        skip(r, 10);
        opt(r, HAS(q, 12, 6), 10);
        skip(r, 6);
        opt(r, HAS(q, 12, 7), 6);
        skip(r, 6);
        opt(r, HAS(q, 12, 9), 5);
        skip(r, 1);
        opt(r, HAS(q, 12, 10), 4);
    }
}
bool cl_rrc_lte_si(const uint8_t *b, int n, cl_info_t *o)
{
    rd_t r = {b, n, 0, false};
    if (u(&r, 3) != 0) {
        return false; /* not a SystemInformation of release 8 */
    }
    skip(&r, 1);
    const int count = (int)u(&r, 5) + 1;
    for (int i = 0; i < count && !r.bad; i++) {
        if (flag(&r)) {
            const uint32_t t = u(&r, 7); /* sib12 is 0; sib24 follows sib21 */
            const int bits = 8 * octets(&r);
            const int from = r.i;
            skip(&r, bits);
            if (t == 10 && !r.bad) {
                rd_t g = {b, from + bits, from, false};
                sib24(&g, o);
                o->sibs |= g.bad ? 0 : 1u << 24;
            }
            continue;
        }
        const uint32_t t = u(&r, 4) + 2;
        switch (t) {
        case 2:
            sib2(&r, o);
            break;
        case 3:
            sib3(&r, o);
            break;
        case 4:
            sib4(&r, o);
            break;
        case 5:
            sib5(&r, o);
            break;
        case 6:
            sib6(&r, o);
            break;
        case 7:
            sib7(&r, o);
            break;
        default:
            return true; /* not of interest, and nothing says where it ends */
        }
        if (!r.bad) {
            o->sibs |= 1u << t;
        }
    }
    return !r.bad;
}

/* ---- NB-IoT (TS 36.331 6.7) ---- */

static void nb_multi_bands(rd_t *r)
{
    const int count = (int)u(r, 3) + 1;
    for (int i = 0; i < count && !r->bad; i++) {
        const bool band = flag(r);
        const bool limits = flag(r);
        opt(r, band, 8);
        if (limits) {
            const int k = (int)u(r, 2) + 1;
            for (int j = 0; j < k; j++) {
                skip(r, flag(r) ? 11 : 5);
            }
        }
    }
}
bool cl_rrc_nb_sib1(const uint8_t *b, int n, cl_info_t *o, cl_nb_sched_t *s)
{
    static const uint16_t BITS[8] = {56, 120, 208, 256, 328, 440, 552, 680};
    static const uint8_t WINDOW[8] = {16, 32, 48, 64, 96, 128, 160, 0};
    static const uint8_t SIB[8] = {3, 4, 5, 14, 16, 15, 20, 22};
    rd_t r = {b, n, 0, false};
    if (u(&r, 2) != 1) {
        return false;
    }
    const uint32_t p = u(&r, 10);
    skip(&r, 8); /* the hyperframe */
    const int nets = (int)u(&r, 3) + 1;
    uint16_t mcc = 0;
    cl_info_t x = *o;
    x.plmn_count = 0;
    for (int i = 0; i < nets && !r.bad; i++) {
        skip(&r, 1);
        const cl_plmn_t one = plmn(&r, &mcc);
        skip(&r, 1);
        if (x.plmn_count < CL_PLMN_MAX) {
            x.plmn[x.plmn_count++] = one;
        }
    }
    x.tac = u(&r, 16);
    x.has_tac = true;
    x.cell_id = u(&r, 28);
    x.barred = !flag(&r);
    skip(&r, 1 + 6 + 5);
    opt(&r, HAS(p, 10, 0), 6);
    x.band = (uint16_t)(u(&r, 8) + 1);
    if (HAS(p, 10, 1)) {
        const int k = (int)u(&r, 2) + 1;
        for (int j = 0; j < k; j++) {
            skip(&r, flag(&r) ? 11 : 5);
        }
    }
    if (HAS(p, 10, 2)) {
        nb_multi_bands(&r);
    }
    memset(s, 0, sizeof *s);
    if (HAS(p, 10, 3)) {
        s->map_len = flag(&r) ? 40 : 10;
        for (int i = 0; i < s->map_len; i++) {
            s->map |= (uint64_t)flag(&r) << i;
        }
    }
    s->control = HAS(p, 10, 4) ? (uint8_t)(u(&r, 2) + 1) : 0;
    opt(&r, HAS(p, 10, 5), 4);
    s->count = (uint8_t)(u(&r, 3) + 1);
    for (int i = 0; i < s->count; i++) {
        s->si[i].period = (uint16_t)(64u << u(&r, 3));
        s->si[i].every = (uint8_t)(2u << u(&r, 2));
        s->si[i].sibs = i ? 0 : 1u << 2;
        for (int k = (int)u(&r, 5); k > 0; k--) {
            s->si[i].sibs |= 1u << SIB[u(&r, 3)];
        }
        s->si[i].bits = BITS[u(&r, 3)];
    }
    s->window = WINDOW[u(&r, 3)];
    s->offset = HAS(p, 10, 6) ? (uint8_t)(u(&r, 4) + 1) : 0;
    if (r.bad || !s->window) {
        return false;
    }
    x.sib1 = true;
    *o = x;
    return true;
}
static uint32_t nb_carrier(rd_t *r)
{
    const bool offset = flag(r);
    const uint32_t earfcn = u(r, 18);
    opt(r, offset, 5); /* kilohertz: less than what is shown */
    return earfcn;
}
static void nb_sib2(rd_t *r, cl_info_t *o)
{
    const bool ext = flag(r);
    const bool multi = flag(r);
    const bool late = flag(r);
    const bool common_ext = flag(r);
    const bool gap = flag(r);
    const bool rach_ext = flag(r);
    const bool rach_offset = flag(r);
    skip(r, 4 + 2 + 4);
    skip(r, 6 * ((int)u(r, 2) + 1));
    opt(r, rach_offset, 4);
    if (rach_ext) {
        extensions(r, NULL, o);
    }
    skip(r, 2 + 2 + 4 + 4); /* BCCH, PCCH */
    const bool limits = flag(r);
    skip(r, 1);
    if (limits) {
        skip(r, 7 * ((int)u(r, 1) + 1));
    }
    const uint8_t levels = (uint8_t)(u(r, 2) + 1);
    skip(r, 28 * levels);
    const int8_t power = (int8_t)((int)u(r, 7) - 60);
    if (!r->bad) {
        o->levels = levels;
        o->ref_power = power;
        o->has_power = true;
    }
    const bool srs = flag(r);
    const bool dmrs = flag(r);
    skip(r, 3 * ((int)u(r, 2) + 1));
    opt(r, srs, 4);
    if (dmrs) {
        const bool three = flag(r);
        const bool six = flag(r);
        const bool twelve = flag(r);
        opt(r, three, 4);
        skip(r, 2);
        opt(r, six, 4);
        skip(r, 2);
        opt(r, twelve, 5);
    }
    skip(r, 6);
    opt(r, gap, 6);
    skip(r, 8 + 3 + 3);
    if (common_ext) {
        extensions(r, NULL, o);
    }
    const bool timers_ext = flag(r);
    skip(r, 18);
    if (timers_ext) {
        extensions(r, NULL, o);
    }
    /* The uplink's channel numbers are the downlink's 18000 on (TS 36.101 5.7.3). */
    if (flag(r)) {
        const uint32_t up = nb_carrier(r);
        uint16_t band;
        const uint32_t down = up >= 18000 ? cl_earfcn_khz(up - 18000, &band) : 0;
        if (down && band == 20 && !r->bad) {
            o->up_khz = down + 41000;
        }
    }
    skip(r, 5 + 3);
    if (multi) {
        skip(r, 5 * ((int)u(r, 3) + 1));
    }
    if (late) {
        skip(r, 8 * octets(r));
    }
    if (ext) {
        extensions(r, NULL, o);
    }
}
static void nb_sib3(rd_t *r, cl_info_t *o)
{
    const uint32_t p = u(r, 4);
    skip(r, 4 + 5);
    const bool quality = flag(r);
    const bool power = flag(r);
    skip(r, 6);
    opt(r, quality, 5);
    opt(r, power, 6);
    skip(r, 5 + 3);
    if (HAS(p, 4, 1)) {
        const int k = (int)u(r, 2) + 1;
        for (int j = 0; j < k; j++) {
            skip(r, flag(r) ? 11 : 5);
        }
    }
    if (HAS(p, 4, 2)) {
        const int count = (int)u(r, 3) + 1;
        for (int i = 0; i < count && !r->bad; i++) {
            const int k = (int)u(r, 2) + 1;
            for (int j = 0; j < k; j++) {
                skip(r, flag(r) ? 11 : 5);
            }
        }
    }
    if (HAS(p, 4, 3)) {
        skip(r, 8 * octets(r));
    }
    if (HAS(p, 4, 0)) {
        extensions(r, NULL, o);
    }
}
static void nb_sib4(rd_t *r, cl_info_t *o)
{
    const bool ext = flag(r);
    const uint32_t p = u(r, 3);
    same_cells(r, o, CL_IOT, HAS(p, 3, 0), HAS(p, 3, 1));
    if (HAS(p, 3, 2)) {
        skip(r, 8 * octets(r));
    }
    if (ext) {
        extensions(r, NULL, o);
    }
}
static void nb_sib5(rd_t *r, cl_info_t *o)
{
    const bool ext = flag(r);
    const bool late = flag(r);
    const int count = (int)u(r, 3) + 1;
    for (int i = 0; i < count && !r->bad; i++) {
        const uint32_t p = u(r, 7);
        const uint32_t earfcn = nb_carrier(r);
        skip(r, 6);
        opt(r, HAS(p, 7, 1), 5);
        opt(r, HAS(p, 7, 2), 6);
        opt(r, HAS(p, 7, 3), 5);
        uint16_t pci[CL_PCI_MAX];
        int cells = 0;
        if (HAS(p, 7, 4)) {
            cells = (int)u(r, 4) + 1;
            for (int k = 0; k < cells; k++) {
                pci[k] = (uint16_t)u(r, 9);
            }
        }
        if (HAS(p, 7, 5)) {
            skip(r, 9 * ((int)u(r, 4) + 1));
        }
        if (HAS(p, 7, 6)) {
            nb_multi_bands(r);
        }
        if (HAS(p, 7, 0)) {
            extensions(r, NULL, o);
        }
        if (r->bad) {
            return;
        }
        uint16_t band;
        const uint32_t khz = cl_earfcn_khz(earfcn, &band);
        cl_nb_t *x = neighbour(o, CL_IOT, khz, band);
        for (int k = 0; k < cells; k++) {
            add_pci(x, pci[k]);
        }
    }
    skip(r, 3);
    if (late) {
        skip(r, 8 * octets(r));
    }
    if (ext) {
        extensions(r, NULL, o);
    }
}
bool cl_rrc_nb_si(const uint8_t *b, int n, cl_info_t *o)
{
    rd_t r = {b, n, 0, false};
    if (u(&r, 3) != 0) {
        return false; /* not a SystemInformation-NB of release 13 */
    }
    skip(&r, 2);
    const int count = (int)u(&r, 5) + 1;
    for (int i = 0; i < count && !r.bad; i++) {
        const uint32_t t = u(&r, 4); /* the extension bit, and which: SIB2 is 0 */
        switch (t) {
        case 0:
            nb_sib2(&r, o);
            break;
        case 1:
            nb_sib3(&r, o);
            break;
        case 2:
            nb_sib4(&r, o);
            break;
        case 3:
            nb_sib5(&r, o);
            break;
        default:
            return true; /* not of interest, and it may not say where it ends */
        }
        if (!r.bad) {
            o->sibs |= 1u << (t + 2);
        }
    }
    return !r.bad;
}

/* ---- 5G ---- */

static void nr_thresholds(rd_t *r)
{
    const uint32_t p = u(r, 3);
    for (int i = 0; i < 3; i++) {
        opt(r, HAS(p, 3, i), 7);
    }
}
static void nr_smtc(rd_t *r)
{
    skip(r, 3 + (int)u(r, 3));
    skip(r, 3);
}
static void nr_to_measure(rd_t *r)
{
    if (flag(r)) {
        static const uint8_t LEN[4] = {4, 8, 64, 0};
        skip(r, LEN[u(r, 2)]);
    }
}
static void nr_band_list(rd_t *r)
{
    const int count = (int)u(r, 3) + 1;
    for (int i = 0; i < count && !r->bad; i++) {
        const bool band = flag(r);
        const bool power = flag(r);
        opt(r, band, 10);
        if (power) {
            const int m = (int)u(r, 3) + 1;
            for (int k = 0; k < m; k++) {
                opt(r, flag(r), 6);
                skip(r, 3);
            }
        }
    }
}
static void nr_rssi(rd_t *r)
{
    static const uint8_t LEN[16] = {1, 2, 5, 10, 20, 40, 80, 20, 40, 80};
    skip(r, LEN[u(r, 4)]);
    skip(r, 2);
}

enum {
    NR_SPACES = 41 /* search spaces, by number */
};

/* The carrier's bands, the first kept. */
static void nr_own_bands(rd_t *r, cl_info_t *o)
{
    const int bands = (int)u(r, 3) + 1;
    for (int i = 0; i < bands && !r->bad; i++) {
        const bool there = flag(r);
        const bool power = flag(r);
        if (there) {
            const uint16_t band = (uint16_t)(u(r, 10) + 1);
            o->band = i ? o->band : band;
        }
        if (power) {
            const int m = (int)u(r, 3) + 1;
            for (int k = 0; k < m; k++) {
                opt(r, flag(r), 6);
                skip(r, 3);
            }
        }
    }
}

/* Its place and width, for each spacing, the first kept. */
static void nr_carriers(rd_t *r, cl_info_t *o)
{
    const int carriers = (int)u(r, 3) + 1;
    for (int i = 0; i < carriers; i++) {
        const bool more = flag(r);
        const uint16_t off = (uint16_t)u(r, 12);
        const uint8_t scs = (uint8_t)(15u << (u(r, 3) & 3)); /* 15 to 120 kHz */
        const uint16_t rb = (uint16_t)(u(r, 9) + 1);
        if (more) {
            extensions(r, NULL, o);
        }
        if (!i) {
            o->carrier_off = off;
            o->carrier_scs = scs;
            o->carrier_rb = rb;
        }
    }
}

/* One search space; sym[its number] = its first symbol. False if not read. */
static bool nr_search_space(rd_t *r, uint8_t *sym)
{
    const uint32_t v = u(r, 6);
    const uint32_t id = u(r, 6); /* coreset, period, duration, symbols, candidates, type */
    opt(r, HAS(v, 6, 0), 4);
    if (HAS(v, 6, 1)) {
        static const uint8_t LEN[16] = {0, 1, 2, 3, 3, 4, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0};
        skip(r, LEN[u(r, 4)]);
    }
    opt(r, HAS(v, 6, 2), 12);
    if (HAS(v, 6, 3)) {
        const uint32_t s = u(r, 14);
        int first = 0;
        while (first < 13 && !(s >> (13 - first) & 1)) {
            first++;
        }
        if (id < NR_SPACES) {
            sym[id] = (uint8_t)first;
        }
    }
    opt(r, HAS(v, 6, 4), 15);
    if (HAS(v, 6, 5)) {
        if (flag(r)) {
            return false; /* a device's own */
        }
        const uint32_t w = u(r, 6);
        opt(r, HAS(w, 6, 1), 1); /* format 0-0 / 1-0's extension bit */
    }
    return true;
}

/* Where the other messages' PDCCH is. False if not read. */
static bool nr_pdcch_common(rd_t *r, cl_info_t *o)
{
    if (!flag(r)) {
        return false; /* released */
    }
    /* extension, CORESET 0, common CORESET, search space 0, list, SIB1, others, paging, random access */
    const uint32_t c = u(r, 9);
    opt(r, HAS(c, 9, 1), 4);
    if (HAS(c, 9, 2)) {
        return false; /* a CORESET of its own: not read */
    }
    opt(r, HAS(c, 9, 3), 4);
    uint8_t sym[NR_SPACES] = {0};
    if (HAS(c, 9, 4)) {
        const int m = (int)u(r, 2) + 1;
        for (int i = 0; i < m && !r->bad; i++) {
            if (!nr_search_space(r, sym)) {
                return false;
            }
        }
    }
    opt(r, HAS(c, 9, 5), 6);
    if (HAS(c, 9, 6)) {
        const uint32_t id = u(r, 6);
        o->osi_sym = id < NR_SPACES ? sym[id] : 0;
        o->osi_sym |= id ? 0 : 0x80; /* search space 0: SIB1's */
    }
    opt(r, HAS(c, 9, 7), 6);
    opt(r, HAS(c, 9, 8), 6);
    if (HAS(c, 9, 0)) {
        extensions(r, NULL, o);
    }
    return true;
}

/* The symbols their PDSCH can take. */
static void nr_pdsch_common(rd_t *r, cl_info_t *o)
{
    skip(r, 1);
    if (!flag(r)) {
        return;
    }
    const int m = (int)u(r, 4) + 1;
    for (int i = 0; i < m; i++) {
        opt(r, flag(r), 6);
        o->tda_b[i] = (uint8_t)u(r, 1);
        /* TS 38.214 5.1.2.1: first symbol and length in one number */
        const int v = (int)u(r, 7);
        const int a = v / 14;
        const int c = v % 14;
        o->tda[i][0] = (uint8_t)(a + 1 + c <= 14 ? c : 13 - c);
        o->tda[i][1] = (uint8_t)(a + 1 + c <= 14 ? a + 1 : 15 - a);
    }
}

/* SIB1 from the serving cell's settings on: the carrier, and how the other
 * messages are scheduled. */
static bool nr_serving(rd_t *r, cl_info_t *o)
{
    skip(r, 5 + 1); /* presence bits, downlinkConfigCommon's frequency part has none but its extension */
    nr_own_bands(r, o);
    o->point_a = (uint16_t)u(r, 12);
    nr_carriers(r, o);
    const uint32_t p = u(r, 3); /* extension, PDCCH, PDSCH */
    skip(r, 1 + 16 + 3);        /* the initial part: prefix, place, spacing */
    if (r->bad) {
        return false;
    }
    if (HAS(p, 3, 1) && !nr_pdcch_common(r, o)) {
        return false;
    }
    if (HAS(p, 3, 2) && flag(r)) {
        nr_pdsch_common(r, o);
    }
    return !r->bad;
}

bool cl_rrc_nr_sib1(const uint8_t *b, int n, cl_info_t *o)
{
    rd_t r = {b, n, 0, false};
    if (u(&r, 2) != 1) {
        return false;
    }
    /* cellSelectionInfo, connection failure, schedule, serving cell, emergency,
     * eCall, timers, access control, full resume id, late, more */
    const uint32_t p = u(&r, 11);
    if (HAS(p, 11, 0)) {
        const uint32_t q = u(&r, 4);
        skip(&r, 6);
        opt(&r, HAS(q, 4, 0), 3);
        opt(&r, HAS(q, 4, 1), 6);
        opt(&r, HAS(q, 4, 2), 5);
        opt(&r, HAS(q, 4, 3), 3);
    }
    const bool access_ext = flag(&r);
    skip(&r, 1);
    const int groups = (int)u(&r, 4) + 1;
    uint16_t mcc = 0;
    o->plmn_count = 0;
    for (int g = 0; g < groups && !r.bad; g++) {
        const bool ext = flag(&r);
        const bool tac = flag(&r);
        const bool ran = flag(&r);
        const int count = (int)u(&r, 4) + 1;
        for (int i = 0; i < count; i++) {
            const cl_plmn_t q = plmn(&r, &mcc);
            if (o->plmn_count < CL_PLMN_MAX) {
                o->plmn[o->plmn_count++] = q;
            }
        }
        const uint32_t area = tac ? u(&r, 24) : 0;
        opt(&r, ran, 8);
        const uint64_t hi = u(&r, 4);
        const uint64_t id = hi << 32 | u(&r, 32);
        skip(&r, 1);
        if (ext) {
            extensions(&r, NULL, o);
        }
        if (!g) {
            o->has_tac = tac;
            o->tac = area;
            o->cell_id = id;
        }
    }
    if (access_ext) {
        extensions(&r, NULL, o);
    }
    if (r.bad) {
        return false;
    }
    o->sib1 = true;
    if (HAS(p, 11, 1)) {
        const bool offset = flag(&r);
        skip(&r, 5);
        opt(&r, offset, 4);
    }
    o->si_count = 0;
    if (HAS(p, 11, 2)) {
        const uint32_t q = u(&r, 4); /* extension, request, SUL request, area */
        const int count = (int)u(&r, 5) + 1;
        for (int i = 0; i < count && !r.bad; i++) {
            cl_si_t s = {0};
            s.on_demand = flag(&r);
            s.period = (uint16_t)(8 << u(&r, 3));
            const int types = (int)u(&r, 5) + 1;
            for (int k = 0; k < types; k++) {
                const uint32_t v = u(&r, 2);
                if (flag(&r)) {
                    return true; /* a type past the first sixteen */
                }
                s.sibs |= 1u << (u(&r, 4) + 2);
                opt(&r, HAS(v, 2, 0), 5);
            }
            if (i < CL_SI_MAX) {
                o->si[o->si_count++] = s;
            }
        }
        o->si_window = (uint16_t)(5 << u(&r, 4));
        if (HAS(q, 4, 1) || HAS(q, 4, 2)) {
            o->si_count = 0;
            return true; /* the request's settings are not walked */
        }
        opt(&r, HAS(q, 4, 3), 24);
        if (HAS(q, 4, 0)) {
            extensions(&r, NULL, o);
        }
    }
    if (!HAS(p, 11, 3) || !nr_serving(&r, o)) {
        o->si_count = 0; /* where they are sent is not known */
    }
    return true;
}

static void nr_sib2(rd_t *r, cl_info_t *o)
{
    const bool ext = flag(r);
    uint32_t p = u(r, 5); /* extension, beams, threshold, range, speed */
    opt(r, HAS(p, 5, 1), 4);
    if (HAS(p, 5, 2)) {
        nr_thresholds(r);
    }
    opt(r, HAS(p, 5, 3), 5);
    skip(r, 4);
    opt(r, HAS(p, 5, 4), 18);
    if (HAS(p, 5, 0)) {
        extensions(r, NULL, o);
    }
    p = u(r, 5);
    opt(r, HAS(p, 5, 1), 5);
    opt(r, HAS(p, 5, 2), 5);
    skip(r, 5);
    opt(r, HAS(p, 5, 3), 5);
    skip(r, 3);
    opt(r, HAS(p, 5, 4), 2);
    if (HAS(p, 5, 0)) {
        extensions(r, NULL, o);
    }
    p = u(r, 10);
    skip(r, 6);
    opt(r, HAS(p, 10, 1), 6);
    opt(r, HAS(p, 10, 2), 5);
    skip(r, 5);
    opt(r, HAS(p, 10, 3), 5);
    skip(r, 3);
    if (HAS(p, 10, 4)) {
        nr_band_list(r);
    }
    if (HAS(p, 10, 5)) {
        nr_band_list(r);
    }
    opt(r, HAS(p, 10, 6), 6);
    if (HAS(p, 10, 7)) {
        nr_smtc(r);
    }
    if (HAS(p, 10, 8)) {
        nr_rssi(r);
    }
    if (HAS(p, 10, 9)) {
        nr_to_measure(r);
    }
    skip(r, 1);
    if (HAS(p, 10, 0)) {
        extensions(r, NULL, o);
    }
    if (ext) {
        extensions(r, NULL, o);
    }
}
/* SIB4's cells with an offset of their own. */
static void nr_offset_cells(rd_t *r, cl_info_t *o, cl_nb_t *x)
{
    const int cells = (int)u(r, 4) + 1;
    for (int k = 0; k < cells && !r->bad; k++) {
        const uint32_t q = u(r, 4);
        const uint16_t pci = (uint16_t)u(r, 10);
        skip(r, 5);
        for (int j = 1; j < 4; j++) {
            opt(r, HAS(q, 4, j), 3);
        }
        if (HAS(q, 4, 0)) {
            extensions(r, NULL, o);
        }
        if (!r->bad) {
            add_pci(x, pci);
        }
    }
}

static void nr_sib4(rd_t *r, cl_info_t *o)
{
    const bool ext = flag(r);
    const bool late = flag(r);
    const int count = (int)u(r, 3) + 1;
    for (int i = 0; i < count && !r->bad; i++) {
        const bool more = flag(r);
        const uint32_t p = u(r, 17);
        const uint32_t khz = cl_nrarfcn_khz(u(r, 22));
        if (r->bad) {
            return;
        }
        cl_nb_t *x = neighbour(o, 5, khz, cl_band_of(khz, true));
        if (HAS(p, 17, 0)) {
            nr_band_list(r);
        }
        if (HAS(p, 17, 1)) {
            nr_band_list(r);
        }
        opt(r, HAS(p, 17, 2), 4);
        if (HAS(p, 17, 3)) {
            nr_thresholds(r);
        }
        if (HAS(p, 17, 4)) {
            nr_smtc(r);
        }
        skip(r, 3);
        if (HAS(p, 17, 5)) {
            nr_to_measure(r);
        }
        skip(r, 1);
        if (HAS(p, 17, 6)) {
            nr_rssi(r);
        }
        skip(r, 6);
        opt(r, HAS(p, 17, 7), 6);
        opt(r, HAS(p, 17, 8), 5);
        opt(r, HAS(p, 17, 9), 6);
        skip(r, 3);
        opt(r, HAS(p, 17, 10), 4);
        skip(r, 10);
        opt(r, HAS(p, 17, 11), 10);
        opt(r, HAS(p, 17, 12), 3);
        opt(r, HAS(p, 17, 13), 2);
        opt(r, HAS(p, 17, 14), 5);
        if (HAS(p, 17, 15)) {
            nr_offset_cells(r, o, x);
        }
        if (HAS(p, 17, 16)) {
            const int cells = (int)u(r, 4) + 1;
            for (int k = 0; k < cells; k++) {
                pci_range(r, 10);
            }
        }
        if (more) {
            extensions(r, NULL, o);
        }
    }
    if (late) {
        skip(r, 8 * octets(r));
    }
    if (ext) {
        extensions(r, NULL, o);
    }
}
/* A 4G carrier's other bands, with their power limits. */
static void nr_lte_bands(rd_t *r)
{
    const int m = (int)u(r, 3) + 1;
    for (int k = 0; k < m && !r->bad; k++) {
        const bool power = flag(r);
        skip(r, 8);
        if (power) {
            const int c = (int)u(r, 3) + 1;
            for (int j = 0; j < c; j++) {
                opt(r, flag(r), 6);
                skip(r, 9);
            }
        }
    }
}

static void nr_sib5(rd_t *r, cl_info_t *o)
{
    const bool ext = flag(r);
    const uint32_t p = u(r, 3);
    if (HAS(p, 3, 0)) {
        const int count = (int)u(r, 3) + 1;
        for (int i = 0; i < count && !r->bad; i++) {
            const uint32_t q = u(r, 6);
            uint16_t band;
            const uint32_t khz = cl_earfcn_khz(u(r, 18), &band);
            if (r->bad) {
                return;
            }
            cl_nb_t *x = neighbour(o, 4, khz, band);
            if (HAS(q, 6, 0)) {
                nr_lte_bands(r);
            }
            if (HAS(q, 6, 1)) {
                const int cells = (int)u(r, 3) + 1;
                for (int k = 0; k < cells; k++) {
                    const bool a = flag(r);
                    const bool c = flag(r);
                    const uint16_t pci = (uint16_t)u(r, 9);
                    skip(r, 5);
                    opt(r, a, 3);
                    opt(r, c, 3);
                    if (!r->bad) {
                        add_pci(x, pci);
                    }
                }
            }
            if (HAS(q, 6, 2)) {
                const int cells = (int)u(r, 4) + 1;
                for (int k = 0; k < cells; k++) {
                    pci_range(r, 9);
                }
            }
            skip(r, 4);
            opt(r, HAS(q, 6, 3), 3);
            opt(r, HAS(q, 6, 4), 2);
            skip(r, 10 + 6 + 5 + 6);
            opt(r, HAS(q, 6, 5), 10);
        }
    }
    skip(r, 3);
    opt(r, HAS(p, 3, 1), 4);
    if (HAS(p, 3, 2)) {
        skip(r, 8 * octets(r));
    }
    if (ext) {
        extensions(r, NULL, o);
    }
}
bool cl_rrc_nr_si(const uint8_t *b, int n, cl_info_t *o)
{
    rd_t r = {b, n, 0, false};
    if (u(&r, 3) != 0) {
        return false;
    }
    skip(&r, 2);
    const int count = (int)u(&r, 5) + 1;
    for (int i = 0; i < count && !r.bad; i++) {
        if (flag(&r)) {
            skip(&r, 7);
            skip(&r, 8 * octets(&r));
            continue;
        }
        const uint32_t t = u(&r, 3) + 2;
        if (t == 2) {
            nr_sib2(&r, o);
        } else if (t == 4) {
            nr_sib4(&r, o);
        } else if (t == 5) {
            nr_sib5(&r, o);
        } else {
            return true; /* nothing says where it ends */
        }
        if (!r.bad) {
            o->sibs |= 1u << t;
        }
    }
    return !r.bad;
}
