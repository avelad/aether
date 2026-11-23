/* Mode S / ADS-B decoding: adsb.h has the contract.
 *
 * Field layouts are ICAO Annex 10 Vol IV and DO-260B as laid out in "The
 * 1090 MHz Riddle" (Junzi Sun, 2nd ed.). Bit numbers in the comments are
 * 1-based, as both documents write them: frame bits for DF fields, ME bits
 * (frame bit 33 onwards) for ADS-B payloads. */
#include "adsb.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

uint32_t adsb_crc(const uint8_t *msg, int nbits)
{
    uint32_t r = 0;
    for (int i = 0; i < nbits; i++) {
        r = (r << 1) | ((msg[i >> 3] >> (7 - (i & 7))) & 1u);
        if (r & 0x1000000u) {
            r ^= 0x1FFF409u;
        }
    }
    return r & 0xFFFFFFu;
}

/* `n` bits starting at 1-based frame bit `first`, MSB first. */
static uint32_t bits(const uint8_t *m, int first, int n)
{
    uint32_t v = 0;
    for (int i = first - 1; i < first - 1 + n; i++) {
        v = (v << 1) | ((m[i >> 3] >> (7 - (i & 7))) & 1u);
    }
    return v;
}

/* The same, numbered within the 56-bit ME field of a DF17/18. */
static uint32_t me(const uint8_t *m, int first, int n)
{
    return bits(m, 32 + first, n);
}

static inline int chip(const uint8_t *c, int i)
{
    return (c[i >> 3] >> (7 - (i & 7))) & 1;
}

/* Accept `f` as a frame, by its own parity or by an address we know. */
static bool accept(const adsb_frame_t *f, adsb_known_fn known, void *ctx, uint32_t *icao)
{
    const int df = adsb_df(f->b);
    const uint32_t r = adsb_crc(f->b, f->nbits);
    switch (df) {
    case 17:
    case 18:
        if (r != 0) {
            return false;
        }
        *icao = bits(f->b, 9, 24);
        return true;
    case 11:
        /* The parity is overlaid with the interrogator's code, which lives in
         * the low seven bits; anything above them is a broken frame. */
        if (r & ~0x7Fu) {
            return false;
        }
        *icao = bits(f->b, 9, 24);
        return true;
    case 0:
    case 4:
    case 5:
    case 16:
    case 20:
    case 21:
        if (!known || r == 0 || !known(ctx, r)) {
            return false;
        }
        *icao = r;
        return true;
    default:
        return false;
    }
}

/* Slices the frame at chip offset `off` into `f`: a bit whose two chips agree
 * is ambiguous and its position goes to `amb` (two at most). False when the
 * frame cannot be read there. */
static bool slice_frame(const uint8_t *chips, int nchips, int off, adsb_frame_t *f, int amb[2], int *namb)
{
    memset(f, 0, sizeof *f);
    *namb = 0;
    int maxbits = (nchips - off) / 2;
    if (maxbits > ADSB_LONG_BITS) {
        maxbits = ADSB_LONG_BITS;
    }
    /* The DF decides the length, so read the first byte before the rest. */
    int want = ADSB_SHORT_BITS;
    for (int i = 0; i < want && i < maxbits; i++) {
        const int a = chip(chips, off + 2 * i);
        const int b = chip(chips, off + 2 * i + 1);
        if (a == b) {
            if (*namb == 2) {
                return false;
            }
            amb[(*namb)++] = i;
        } else if (a) {
            f->b[i >> 3] |= (uint8_t)(0x80u >> (i & 7));
        }
        if (i == 4) {
            want = adsb_df_bits(adsb_df(f->b));
            if (want > maxbits) {
                return false;
            }
        }
    }
    f->nbits = (uint8_t)want;
    return true;
}

/* Every combination of the ambiguous bits, plain reading first. An ambiguous
 * bit inside the DF field changes the frame's length, so a combination that
 * does is not tried. */
static bool resolve_frame(const adsb_frame_t *f, const int *amb, int namb, adsb_known_fn known, void *ctx,
    adsb_frame_t *out, uint32_t *icao)
{
    for (int combo = 0; combo < (1 << namb); combo++) {
        adsb_frame_t g = *f;
        for (int j = 0; j < namb; j++) {
            if (combo & (1 << j)) {
                g.b[amb[j] >> 3] |= (uint8_t)(0x80u >> (amb[j] & 7));
            }
        }
        if (adsb_df_bits(adsb_df(g.b)) != g.nbits) {
            continue;
        }
        if (accept(&g, known, ctx, icao)) {
            *out = g;
            return true;
        }
    }
    return false;
}

bool adsb_from_chips(const uint8_t *chips, size_t nbytes, int first_offset, adsb_known_fn known, void *ctx,
    adsb_frame_t *out, uint32_t *icao, int *offset)
{
    const int nchips = (int)nbytes * 8;
    for (int k = -1; k + 2 * ADSB_SHORT_BITS <= nchips; k++) {
        const int off = k < 0 ? first_offset : k;
        if (k >= 0 && k == first_offset) {
            continue;
        }
        if (off < 0 || off + 2 * ADSB_SHORT_BITS > nchips) {
            continue;
        }
        adsb_frame_t f;
        int amb[2];
        int namb = 0;
        if (!slice_frame(chips, nchips, off, &f, amb, &namb)) {
            continue;
        }
        uint32_t a = 0;
        if (resolve_frame(&f, amb, namb, known, ctx, out, &a)) {
            if (icao) {
                *icao = a;
            }
            if (offset) {
                *offset = off;
            }
            return true;
        }
    }
    return false;
}

/* --- altitude and identity codes ----------------------------------------- */

static int gray_to_bin(uint32_t g, int n)
{
    uint32_t b = 0;
    for (int i = n - 1; i >= 0; i--) {
        const uint32_t prev = (i == n - 1) ? 0 : ((b >> (i + 1)) & 1u);
        b |= (((g >> i) & 1u) ^ prev) << i;
    }
    return (int)b;
}

bool adsb_altcode13(uint16_t ac, int32_t *ft)
{
    /* C1 A1 C2 A2 C4 A4 M B1 Q B2 D2 B4 D4, bit 12 down to bit 0. */
    ac &= 0x1FFF;
    if (ac == 0) {
        return false;
    }
    if (ac & 0x0040) {
        return false;                        /* M: metres, not used */
    }
    if (ac & 0x0010) {                                    /* Q: 25 ft steps */
        const int32_t n = ((ac & 0x1F80) >> 2) | ((ac & 0x0020) >> 1) | (ac & 0x000F);
        *ft = n * 25 - 1000;
        return true;
    }
    /* Q=0: the Gillham code of Mode C, 100 ft steps. */
#define B(i) ((ac >> (i)) & 1u)
    const uint32_t c1 = B(12);
    const uint32_t a1 = B(11);
    const uint32_t c2 = B(10);
    const uint32_t a2 = B(9);
    const uint32_t c4 = B(8);
    const uint32_t a4 = B(7);
    const uint32_t b1 = B(5);
    const uint32_t b2 = B(3);
    const uint32_t d2 = B(2);
    const uint32_t b4 = B(1);
    const uint32_t d4 = B(0);
#undef B
    const uint32_t g500 =
        (d2 << 7) | (d4 << 6) | (a1 << 5) | (a2 << 4) | (a4 << 3) | (b1 << 2) | (b2 << 1) | b4;
    const uint32_t g100 = (c1 << 2) | (c2 << 1) | c4;
    const int n500 = gray_to_bin(g500, 8);
    int n100 = gray_to_bin(g100, 3);
    if (n100 == 0 || n100 == 5 || n100 == 6) {
        return false;
    }
    if (n100 == 7) {
        n100 = 5;
    }
    if (n500 & 1) {
        n100 = 6 - n100;
    }
    *ft = n500 * 500 + n100 * 100 - 1300;
    return true;
}

bool adsb_altcode12(uint16_t ac, int32_t *ft)
{
    /* The 13-bit code with its M bit taken out: put a zero back in. */
    const uint16_t ac13 = (uint16_t)(((ac & 0x0FC0) << 1) | (ac & 0x003F));
    return adsb_altcode13(ac13, ft);
}

void adsb_squawk(uint16_t id, char out[5])
{
    /* C1 A1 C2 A2 C4 A4 X B1 D1 B2 D2 B4 D4, bit 12 down to bit 0. */
#define B(i) ((id >> (i)) & 1u)
    const unsigned a = (B(7) << 2) | (B(9) << 1) | B(11);
    const unsigned b = (B(1) << 2) | (B(3) << 1) | B(5);
    const unsigned c = (B(8) << 2) | (B(10) << 1) | B(12);
    const unsigned d = (B(0) << 2) | (B(2) << 1) | B(4);
#undef B
    out[0] = (char)('0' + a);
    out[1] = (char)('0' + b);
    out[2] = (char)('0' + c);
    out[3] = (char)('0' + d);
    out[4] = '\0';
}

/* --- CPR ------------------------------------------------------------------ */

#define CPR_NZ    15
#define CPR_SCALE 131072.0          /* 2^17 */

static double mod_pos(double a, double b)
{
    return a - b * floor(a / b);
}

int adsb_cpr_nl(double lat)
{
    lat = fabs(lat);
    if (lat < 1e-9) {
        return 59;
    }
    if (lat > 87.0) {
        return 1;
    }
    if (lat == 87.0) {
        return 2;
    }
    const double a = 1.0 - cos(M_PI / (2.0 * CPR_NZ));
    const double c = cos(M_PI / 180.0 * lat);
    return (int)floor(2.0 * M_PI / acos(1.0 - a / (c * c)));
}

bool adsb_cpr_airborne_pair(uint32_t lat_e, uint32_t lon_e, uint32_t lat_o, uint32_t lon_o, bool odd_is_newer,
    double *lat, double *lon)
{
    const double dlat_e = 360.0 / 60.0;
    const double dlat_o = 360.0 / 59.0;
    const double ye = lat_e / CPR_SCALE;
    const double yo = lat_o / CPR_SCALE;
    const double xe = lon_e / CPR_SCALE;
    const double xo = lon_o / CPR_SCALE;
    const double j = floor(59.0 * ye - 60.0 * yo + 0.5);
    double rlat_e = dlat_e * (mod_pos(j, 60.0) + ye);
    double rlat_o = dlat_o * (mod_pos(j, 59.0) + yo);
    if (rlat_e >= 270.0) {
        rlat_e -= 360.0;
    }
    if (rlat_o >= 270.0) {
        rlat_o -= 360.0;
    }
    if (fabs(rlat_e) > 90.0 || fabs(rlat_o) > 90.0) {
        return false;
    }
    if (adsb_cpr_nl(rlat_e) != adsb_cpr_nl(rlat_o)) {
        return false;
    }

    const double rlat = odd_is_newer ? rlat_o : rlat_e;
    const int nl = adsb_cpr_nl(rlat);
    int ni = odd_is_newer ? nl - 1 : nl;
    if (ni < 1) {
        ni = 1;
    }
    const double m = floor(xe * (nl - 1) - xo * nl + 0.5);
    double rlon = (360.0 / ni) * (mod_pos(m, ni) + (odd_is_newer ? xo : xe));
    if (rlon >= 180.0) {
        rlon -= 360.0;
    }
    *lat = rlat;
    *lon = rlon;
    return true;
}

static void cpr_ref(bool odd, uint32_t lat_cpr, uint32_t lon_cpr, double ref_lat, double ref_lon, double span,
    double *lat, double *lon)
{
    const double y = lat_cpr / CPR_SCALE;
    const double x = lon_cpr / CPR_SCALE;
    const double dlat = span / (odd ? 59.0 : 60.0);
    const double j = floor(ref_lat / dlat) + floor(0.5 + mod_pos(ref_lat, dlat) / dlat - y);
    const double rlat = dlat * (j + y);
    const int ni = adsb_cpr_nl(rlat) - (odd ? 1 : 0);
    const double dlon = span / (ni > 0 ? ni : 1);
    const double m = floor(ref_lon / dlon) + floor(0.5 + mod_pos(ref_lon, dlon) / dlon - x);
    *lat = rlat;
    *lon = dlon * (m + x);
}

void adsb_cpr_airborne_ref(
    bool odd, uint32_t lat_cpr, uint32_t lon_cpr, double ref_lat, double ref_lon, double *lat, double *lon)
{
    cpr_ref(odd, lat_cpr, lon_cpr, ref_lat, ref_lon, 360.0, lat, lon);
}

void adsb_cpr_surface_ref(
    bool odd, uint32_t lat_cpr, uint32_t lon_cpr, double ref_lat, double ref_lon, double *lat, double *lon)
{
    cpr_ref(odd, lat_cpr, lon_cpr, ref_lat, ref_lon, 90.0, lat, lon);
}

/* --- the frames ----------------------------------------------------------- */

static const char CALLSIGN_CHARS[] = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ##### ###############0123456789######";

static void decode_ident(const uint8_t *m, uint8_t tc, adsb_msg_t *o)
{
    /* TC 4 is set A, down to TC 1 for set D; category 0 is "no information". */
    const uint8_t ca = (uint8_t)me(m, 6, 3);
    if (ca) {
        o->category = (uint8_t)(((0xA + (4 - tc)) << 4) | ca);
    }
    char cs[9];
    int n = 0;
    for (int i = 0; i < 8; i++) {
        const char ch = CALLSIGN_CHARS[me(m, 9 + 6 * i, 6)];
        cs[n++] = ch == '#' ? ' ' : ch;
    }
    while (n > 0 && cs[n - 1] == ' ') {
        n--;
    }
    cs[n] = '\0';
    if (n == 0) {
        return;
    }
    memcpy(o->callsign, cs, sizeof cs);
    o->has_callsign = true;
}

static void decode_airborne_pos(const uint8_t *m, uint8_t tc, adsb_msg_t *o)
{
    const uint16_t alt = (uint16_t)me(m, 9, 12);
    if (tc <= 18) {
        int32_t ft;
        if (adsb_altcode12(alt, &ft)) {
            o->has_alt = true;
            o->alt_ft = ft;
        }
    } else if (alt) {
        /* TC 20-22 carry the GNSS height as plain metres. */
        o->has_gnss_alt = true;
        o->gnss_alt_ft = (int32_t)lround(alt * 3.28084);
    }
    o->has_cpr = true;
    o->cpr_odd = me(m, 22, 1);
    o->cpr_lat = me(m, 23, 17);
    o->cpr_lon = me(m, 40, 17);
}

static void decode_velocity(const uint8_t *m, adsb_msg_t *o)
{
    const uint32_t st = me(m, 6, 3);
    if (st == 1 || st == 2) {
        const uint32_t vew = me(m, 15, 10);
        const uint32_t vns = me(m, 26, 10);
        if (vew && vns) {
            const double k = st == 2 ? 4.0 : 1.0;
            const double ew = (me(m, 14, 1) ? -1.0 : 1.0) * (vew - 1) * k;
            const double ns = (me(m, 25, 1) ? -1.0 : 1.0) * (vns - 1) * k;
            o->has_velocity = true;
            o->speed_kt = (float)hypot(ew, ns);
            double trk = atan2(ew, ns) * 180.0 / M_PI;
            if (trk < 0) {
                trk += 360.0;
            }
            o->has_track = true;
            o->track_deg = (float)trk;
        }
    } else if (st == 3 || st == 4) {
        if (me(m, 14, 1)) {
            o->has_track = true;
            o->track_deg = (float)(me(m, 15, 10) * 360.0 / 1024.0);
        }
        const uint32_t as = me(m, 26, 10);
        if (as) {
            o->has_velocity = true;
            o->velocity_is_air = true;
            o->speed_kt = (float)((as - 1) * (st == 4 ? 4 : 1));
        }
    } else {
        return;
    }
    const uint32_t vr = me(m, 38, 9);
    if (vr) {
        o->has_vrate = true;
        o->vrate_fpm = (int32_t)(vr - 1) * 64 * (me(m, 37, 1) ? -1 : 1);
    }
}

bool adsb_decode(const adsb_frame_t *f, uint32_t icao, adsb_msg_t *o)
{
    memset(o, 0, sizeof *o);
    const uint8_t *m = f->b;
    o->df = (uint8_t)adsb_df(m);
    o->icao = icao;
    switch (o->df) {
    case 0:
    case 16: {
        o->on_ground = bits(m, 6, 1);
        int32_t ft;
        if (adsb_altcode13((uint16_t)bits(m, 20, 13), &ft)) {
            o->has_alt = true;
            o->alt_ft = ft;
        }
        return true;
    }
    case 4:
    case 20: {
        const uint32_t fs = bits(m, 6, 3);
        o->on_ground = (fs == 1 || fs == 3);
        int32_t ft;
        if (adsb_altcode13((uint16_t)bits(m, 20, 13), &ft)) {
            o->has_alt = true;
            o->alt_ft = ft;
        }
        return true;
    }
    case 5:
    case 21: {
        const uint32_t fs = bits(m, 6, 3);
        o->on_ground = (fs == 1 || fs == 3);
        o->has_squawk = true;
        adsb_squawk((uint16_t)bits(m, 20, 13), o->squawk);
        return true;
    }
    case 11:
        o->self_checked = true;
        o->on_ground = bits(m, 6, 3) == 4;
        return true;
    case 17:
    case 18:
        break;
    default:
        return false;
    }

    o->self_checked = true;
    /* DF18 with CF other than 0/1 is TIS-B or ADS-R about somebody else, with
     * an address that may not be an ICAO one. Not read. */
    if (o->df == 18 && bits(m, 6, 3) > 1) {
        return false;
    }
    if (o->df == 17) {
        o->on_ground = bits(m, 6, 3) == 4;
    }
    o->tc = (uint8_t)me(m, 1, 5);
    const uint8_t tc = o->tc;
    if (tc >= 1 && tc <= 4) {
        decode_ident(m, tc, o);
    } else if (tc >= 5 && tc <= 8) {
        o->on_ground = true;
        o->has_cpr = true;
        o->cpr_surface = true;
        o->cpr_odd = me(m, 22, 1);
        o->cpr_lat = me(m, 23, 17);
        o->cpr_lon = me(m, 40, 17);
        if (me(m, 13, 1)) {
            o->has_track = true;
            o->track_deg = (float)(me(m, 14, 7) * 360.0 / 128.0);
        }
    } else if ((tc >= 9 && tc <= 18) || (tc >= 20 && tc <= 22)) {
        decode_airborne_pos(m, tc, o);
    } else if (tc == 19) {
        decode_velocity(m, o);
    } else if (tc == 28 && me(m, 6, 3) == 1) {
        o->has_emergency = true;
        o->emergency = (uint8_t)me(m, 9, 3);
        const uint16_t id = (uint16_t)me(m, 12, 13);
        if (id) {
            o->has_squawk = true;
            adsb_squawk(id, o->squawk);
        }
    } else if (tc == 29 && me(m, 6, 2) == 1) {
        const uint32_t sel = me(m, 10, 11);
        if (sel) {
            o->has_sel_alt = true;
            o->sel_alt_ft = (int32_t)(sel - 1) * 32;
        }
    }
    return true;
}

/* --- geometry ------------------------------------------------------------- */

double adsb_distance_m(double lat1, double lon1, double lat2, double lon2)
{
    const double r = 6371008.8;
    const double d = M_PI / 180.0;
    const double dlat = (lat2 - lat1) * d;
    const double dlon = (lon2 - lon1) * d;
    const double a =
        sin(dlat / 2) * sin(dlat / 2) + cos(lat1 * d) * cos(lat2 * d) * sin(dlon / 2) * sin(dlon / 2);
    return 2.0 * r * atan2(sqrt(a), sqrt(1.0 - a));
}

double adsb_bearing_deg(double lat1, double lon1, double lat2, double lon2)
{
    const double d = M_PI / 180.0;
    const double y = sin((lon2 - lon1) * d) * cos(lat2 * d);
    const double x = cos(lat1 * d) * sin(lat2 * d) - sin(lat1 * d) * cos(lat2 * d) * cos((lon2 - lon1) * d);
    double b = atan2(y, x) / d;
    return b < 0 ? b + 360.0 : b;
}
