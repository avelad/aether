/*
 * NMEA 0183 parser — pure C, no hardware, no LVGL, so it can run on the host.
 *
 * Handles the four sentences the UI needs:
 *   RMC  validity, position, speed, course, UTC date+time
 *   GGA  altitude, satellites used, HDOP, fix quality
 *   GSA  fix type (2D/3D), the PRNs used in the fix, DOPs
 *   GSV  satellites in view: PRN, elevation, azimuth, C/N0  (several per cycle)
 *
 * GSV arrives as a numbered group ("message 2 of 3"), and several
 * constellations interleave theirs. Messages are merged straight into the live
 * list -- the first of a group clears that constellation, each one appends its
 * own -- so ordering does not matter and no group can wipe another's work.
 */
#include "svc_gnss.h"

#include <stdlib.h>
#include <string.h>

#define LINE_MAX   128
#define MAX_FIELDS 24
#define USED_MAX   16

struct gnss_parser {
    char line[LINE_MAX];
    size_t len;

    gnss_state_t state;

    gnss_sat_t sats[GNSS_MAX_SATS];      /* published */
    int sat_count;

    /* From GSA. A bare PRN is not an identity: GPS 5 and BeiDou 5 are different
     * satellites, and GSA does not say which it means. The constellation is
     * carried alongside so mark_used() can compare both. */
    uint16_t used_prn[USED_MAX];
    gnss_cons_t used_cons[USED_MAX];
    /* Which constellations have contributed a GSA since the last clear. A
     * repeat is how a new cycle announces itself -- see do_gsa(). */
    uint32_t used_seen;

    /* SATELLITES HAVE TO BE ABLE TO LEAVE.
     *
     * do_gsv() replaces the satellites of the constellation whose group just
     * arrived and keeps the rest, which is right while every constellation is
     * still talking. Switch one off and its sentences simply stop -- nothing
     * replaces its entries and they stay in the sky view for ever. Selecting
     * GPS + GLONASS and restarting still showed BeiDou.
     *
     * A cycle counter, bumped once per RMC, is enough to notice: a
     * constellation that has not completed a GSV group in a while is gone. No
     * clock, so this stays testable on the host. */
    uint32_t cycle;
    uint32_t cons_cycle[GNSS_CONS_QZSS + 1];

    /* A GROUP IS PUBLISHED WHOLE, AND ONE BUFFER PER CONSTELLATION IS WHAT
     * MAKES THAT SAFE.
     *
     * GSV arrives as "message k of N". Merging each message straight into the
     * live list fixed interleaving but broke atomicity: a reader landing
     * between "1 of 2" and "2 of 2" saw half a sky, and on this receiver that
     * is once a second. Measured, sent[bd=1] steady against held[bd] swinging
     * 2..7.
     *
     * Staging per constellation gives both: a group accumulates on its own and
     * replaces that constellation's published entries only when its last
     * message lands, and two constellations interleaving cannot touch each
     * other's buffer. */
    gnss_sat_t staging[GNSS_CONS_QZSS + 1][GNSS_MAX_SATS];
    uint8_t staging_count[GNSS_CONS_QZSS + 1];

    /* When each published satellite was last actually reported. See SAT_HOLD. */
    uint32_t sat_cycle[GNSS_MAX_SATS];
    int used_count;
};

/* --- small helpers (no locale, no strtod surprises) --- */

static int split(char *s, char *out[], int max)
{
    int n = 0;
    out[n++] = s;
    for (char *p = s; *p && n < max; p++) {
        if (*p == ',') {
            *p = '\0';
            out[n++] = p + 1;
        }
    }
    return n;
}

static int to_int(const char *s)
{
    if (!s || !*s) {
        return 0;
    }
    return (int)strtol(s, NULL, 10);
}

static float to_float(const char *s)
{
    if (!s || !*s) {
        return 0.0f;
    }
    return strtof(s, NULL);
}

/* NMEA latitude/longitude are ddmm.mmmm — degrees and *minutes*, not decimal
 * degrees. Getting this wrong is the classic NMEA bug. */
static double to_degrees(const char *val, const char *hemi)
{
    if (!val || !*val) {
        return 0.0;
    }
    double raw = strtod(val, NULL);
    int deg = (int)(raw / 100.0);
    double min = raw - (deg * 100.0);
    double d = deg + min / 60.0;
    if (hemi && (*hemi == 'S' || *hemi == 'W')) {
        d = -d;
    }
    return d;
}

static gnss_cons_t talker_of(const char *sentence)
{
    /* "$GPGSV" -> GP ; "$GNRMC" -> GN (mixed, reported per-satellite elsewhere) */
    if (sentence[1] == 'G') {
        switch (sentence[2]) {
        case 'P':
            return GNSS_CONS_GPS;
        case 'L':
            return GNSS_CONS_GLONASS;
        case 'A':
            return GNSS_CONS_GALILEO;
        case 'B':
            return GNSS_CONS_BEIDOU;
        default:
            return GNSS_CONS_UNKNOWN;   /* GN = combined */
        }
    }
    if (sentence[1] == 'B' && sentence[2] == 'D') {
        return GNSS_CONS_BEIDOU;
    }
    return GNSS_CONS_UNKNOWN;
}

static bool is_type(const char *s, const char *type)
{
    return strlen(s) >= 6 && memcmp(s + 3, type, 3) == 0;
}

/* NMEA numbers satellites in blocks, and only some sentences say which block
 * they meant.
 *
 *   1..32    GPS          65..96   GLONASS      301..336  Galileo
 *   201..237 BeiDou (4.10)         401..437 BeiDou (4.11)
 *
 * A talker-specific sentence ($BDGSA, $GLGSV) names the constellation and may
 * number from 1; a combined one ($GNGSA) names nothing and numbers globally.
 * This puts both on the same footing: the constellation is taken from the
 * talker when there is one and from the range when there is not, and the block
 * offset is stripped so the same satellite has the same number wherever it was
 * mentioned. Without it a BeiDou satellite listed as 205 in $GNGSA never
 * matches the same satellite listed as 5 in $BDGSV -- it is in view forever and
 * never in use. */
static uint16_t canon_prn(uint16_t prn, gnss_cons_t talker, gnss_cons_t *out)
{
    gnss_cons_t c = talker;
    /* QZSS rides inside the GPS talker on this receiver -- 193..199 in $GPGSV --
     * so the block wins over the talker for that one range. */
    if (prn >= 193 && prn <= 199) {
        if (out) {
            *out = GNSS_CONS_QZSS;
        }
        return prn;
    }
    if (c == GNSS_CONS_UNKNOWN) {
        if ((prn >= 401 && prn <= 437) || (prn >= 201 && prn <= 237)) {
            c = GNSS_CONS_BEIDOU;
        } else if (prn >= 301 && prn <= 336) {
            c = GNSS_CONS_GALILEO;
        } else if (prn >= 65 && prn <= 96) {
            c = GNSS_CONS_GLONASS;
        } else if (prn >= 1 && prn <= 32) {
            c = GNSS_CONS_GPS;
        }
    }
    if (prn >= 401 && prn <= 437) {
        prn -= 400;
    } else if (prn >= 201 && prn <= 237) {
        prn -= 200;
    }
    if (out) {
        *out = c;
    }
    return prn;
}

static void mark_used(gnss_parser_t *p)
{
    for (int i = 0; i < p->sat_count; i++) {
        p->sats[i].used = false;
        for (int u = 0; u < p->used_count; u++) {
            if (p->sats[i].prn != p->used_prn[u]) {
                continue;
            }
            /* An unclassified entry on either side still matches on the number
             * alone -- better a satellite wrongly marked used than a receiver
             * whose sentences we do not recognise showing nothing at all. */
            if (p->sats[i].cons == p->used_cons[u] || p->sats[i].cons == GNSS_CONS_UNKNOWN ||
                p->used_cons[u] == GNSS_CONS_UNKNOWN) {
                p->sats[i].used = true;
                break;
            }
        }
    }
}

/* --- sentence handlers --- */

/* GSV is emitted every other fix here (board_gps_start asks for that), so a
 * live constellation reappears within a couple of cycles. Ten is loose enough
 * to ride out a lost sentence and tight enough that a switched-off
 * constellation clears in about ten seconds at 1 Hz. */
#define CONS_STALE_CYCLES 10

/* How long a satellite stays listed after its last mention, in RMC cycles
 * (1 Hz here). Five seconds is long enough to ride out a receiver that is
 * correlating at the edge of its sensitivity and short enough that a satellite
 * which has genuinely set leaves while somebody is still looking. */
#define SAT_HOLD_CYCLES 5

static void drop_stale(gnss_parser_t *p)
{
    int m = 0;
    for (int i = 0; i < p->sat_count; i++) {
        gnss_cons_t c = p->sats[i].cons;
        /* Anything we could not classify is kept: it has no constellation to
         * age, and dropping it would hide a receiver we simply do not know. */
        if (c > GNSS_CONS_QZSS || c == GNSS_CONS_UNKNOWN ||
            p->cycle - p->cons_cycle[c] <= CONS_STALE_CYCLES) {
            p->sat_cycle[m] = p->sat_cycle[i];
            p->sats[m++] = p->sats[i];
        }
    }
    p->sat_count = m;
    if (p->state.sats_in_view > m) {
        p->state.sats_in_view = m;
    }
}

static void do_rmc(gnss_parser_t *p, char *f[], int n)
{
    if (n < 10) {
        return;
    }
    /* One RMC, one cycle. */
    p->cycle++;
    drop_stale(p);
    p->state.valid = (f[2][0] == 'A');
    if (p->state.valid) {
        p->state.lat = to_degrees(f[3], f[4]);
        p->state.lon = to_degrees(f[5], f[6]);
        p->state.speed_kmh = to_float(f[7]) * 1.852f;   /* knots -> km/h */
        p->state.course_deg = to_float(f[8]);
    }
    if (strlen(f[1]) >= 6) {                            /* hhmmss.sss */
        char b[3] = {0};
        memcpy(b, f[1] + 0, 2);
        p->state.hour = to_int(b);
        memcpy(b, f[1] + 2, 2);
        p->state.minute = to_int(b);
        memcpy(b, f[1] + 4, 2);
        p->state.second = to_int(b);
    }
    if (strlen(f[9]) >= 6) {                            /* ddmmyy */
        char b[3] = {0};
        memcpy(b, f[9] + 0, 2);
        p->state.day = to_int(b);
        memcpy(b, f[9] + 2, 2);
        p->state.month = to_int(b);
        memcpy(b, f[9] + 4, 2);
        p->state.year = 2000 + to_int(b);
    }
}

static void do_gga(gnss_parser_t *p, char *f[], int n)
{
    if (n < 10) {
        return;
    }
    p->state.sats_used = to_int(f[7]);
    p->state.hdop = to_float(f[8]);
    p->state.altitude_m = to_float(f[9]);
}

/* NMEA 4.10 puts a system id in GSA's last field: 1 GPS, 2 GLONASS, 3 Galileo,
 * 4 BeiDou, 5 QZSS. It is the only thing that tells the constellations apart on
 * a receiver that sends every GSA under the combined $GN talker -- which is
 * what this one does, and what made the talker-based version below useless on
 * real hardware. */
static gnss_cons_t cons_of_system_id(int id)
{
    switch (id) {
    case 1:
        return GNSS_CONS_GPS;
    case 2:
        return GNSS_CONS_GLONASS;
    case 3:
        return GNSS_CONS_GALILEO;
    case 4:
        return GNSS_CONS_BEIDOU;
    case 5:
        return GNSS_CONS_QZSS;
    default:
        return GNSS_CONS_UNKNOWN;
    }
}

static void do_gsa(gnss_parser_t *p, char *f[], int n, gnss_cons_t talker)
{
    if (n < 18) {
        return;
    }
    int mode = to_int(f[2]);

    /* THE TALKER IS NOT ENOUGH, AND ON THIS RECEIVER IT IS NOTHING AT ALL.
     *
     * Captured from the wire:
     *   $GNGSA,A,1,,,,,,,,,,,,,25.5,25.5,25.5,1*01
     *   $GNGSA,A,1,,,,,,,,,,,,,25.5,25.5,25.5,2*02
     *
     * Two constellations, both under $GN, told apart only by that last field.
     * Keying the per-cycle reset on the talker would make every GSA after the
     * first look like a repeat and wipe the one before it. The key comes from
     * a capture, not from an assumption. */
    if (n > 18) {
        gnss_cons_t sys = cons_of_system_id(to_int(f[18]));
        if (sys != GNSS_CONS_UNKNOWN) {
            talker = sys;
        }
    }
    if (mode == 3) {
        p->state.fix = GNSS_FIX_3D;
    } else if (mode == 2) {
        p->state.fix = GNSS_FIX_2D;
    } else {
        p->state.fix = GNSS_FIX_NONE;
    }

    /* ONE GSA PER CONSTELLATION, ONE CLEAR PER CYCLE.
     *
     * Several GSA sentences arrive per cycle -- one for each constellation in
     * the solution. Clearing the list before every one of them would mark
     * only the last talker's satellites used, depending on arrival order, and
     * satellites would appear and disappear from the sky view a second at a
     * time.
     *
     * A constellation repeating is what tells us a new cycle has begun, which
     * needs no assumption about how many there are or what order they come in.
     */
    const uint32_t bit = 1u << (unsigned)talker;
    if (p->used_seen & bit) {
        p->used_count = 0;
        p->used_seen = 0;
    }
    p->used_seen |= bit;

    /* Fields 3..14 are the PRNs in the solution. */
    for (int i = 3; i <= 14 && i < n; i++) {
        if (!f[i][0]) {
            continue;
        }
        uint16_t raw = (uint16_t)to_int(f[i]);
        if (!raw) {
            continue;
        }
        gnss_cons_t c;
        uint16_t prn = canon_prn(raw, talker, &c);
        bool seen = false;
        for (int u = 0; u < p->used_count; u++) {
            if (p->used_prn[u] == prn && p->used_cons[u] == c) {
                seen = true;
                break;
            }
        }
        if (!seen && p->used_count < USED_MAX) {
            p->used_prn[p->used_count] = prn;
            p->used_cons[p->used_count] = c;
            p->used_count++;
        }
    }
    if (n > 15) {
        p->state.pdop = to_float(f[15]);
    }
    if (n > 16) {
        p->state.hdop = to_float(f[16]);
    }
    if (n > 17) {
        p->state.vdop = to_float(f[17]);
    }
    mark_used(p);
}

static void do_gsv(gnss_parser_t *p, char *f[], int n, gnss_cons_t cons)
{
    if (n < 4) {
        return;
    }
    if (cons > GNSS_CONS_QZSS) {
        return;          /* nothing to stage into */
    }
    const int total = to_int(f[1]);
    const int index = to_int(f[2]);

    gnss_sat_t *stage = p->staging[cons];
    if (index <= 1) {
        p->staging_count[cons] = 0;
    }

    /* Repeating quads: prn, elevation, azimuth, C/N0. */
    for (int i = 4; i + 3 < n; i += 4) {
        if (p->staging_count[cons] >= GNSS_MAX_SATS) {
            break;
        }
        if (!f[i][0]) {
            continue;
        }
        gnss_sat_t *s = &stage[p->staging_count[cons]++];
        /* Same normalisation as GSA, so a satellite carries one number here
         * whether its own talker numbered it locally or globally. */
        s->prn = canon_prn((uint16_t)to_int(f[i]), cons, NULL);
        s->elevation = (uint8_t)to_int(f[i + 1]);
        s->azimuth = (uint16_t)to_int(f[i + 2]);
        s->cno = (uint8_t)to_int(f[i + 3]);
        s->cons = cons;
        s->used = false;
    }

    if (index < total) {
        return;                  /* group still arriving */
    }

    /* A SATELLITE HEARD A MOMENT AGO IS STILL WORTH SHOWING.
     *
     * Captured indoors, this receiver reports 00, then 01, then 02, then 00
     * again, one second apart -- it has no almanac (GSV comes back with
     * elevation and azimuth empty) so it lists only what it is correlating
     * right now, and that changes every cycle. Following it literally makes the
     * list flash on and off while the device sits still on a table, which reads
     * as a fault and hides the numbers somebody is trying to compare.
     *
     * Entries therefore persist for a few seconds past their last mention.
     * This is not smoothing away the truth -- GSV is a rolling view by nature,
     * and "heard within the last few seconds" is the honest reading of it. What
     * would be dishonest is inventing a signal level, so a held entry keeps the
     * last one actually measured and nothing else. */
    gnss_sat_t merged[GNSS_MAX_SATS];
    uint32_t merged_cycle[GNSS_MAX_SATS];
    int m = 0;

    /* Other constellations, untouched. */
    for (int i = 0; i < p->sat_count && m < GNSS_MAX_SATS; i++) {
        if (p->sats[i].cons == cons) {
            continue;
        }
        merged_cycle[m] = p->sat_cycle[i];
        merged[m++] = p->sats[i];
    }
    /* This constellation, as just reported. */
    for (int i = 0; i < p->staging_count[cons] && m < GNSS_MAX_SATS; i++) {
        merged_cycle[m] = p->cycle;
        merged[m++] = stage[i];
    }
    /* And the ones it stopped mentioning, until they go stale. */
    for (int i = 0; i < p->sat_count && m < GNSS_MAX_SATS; i++) {
        if (p->sats[i].cons != cons) {
            continue;
        }
        if (p->cycle - p->sat_cycle[i] > SAT_HOLD_CYCLES) {
            continue;
        }
        bool back = false;
        for (int k = 0; k < p->staging_count[cons]; k++) {
            if (stage[k].prn == p->sats[i].prn) {
                back = true;
                break;
            }
        }
        if (back) {
            continue;
        }
        merged_cycle[m] = p->sat_cycle[i];
        merged[m++] = p->sats[i];
    }

    memcpy(p->sats, merged, (size_t)m * sizeof(gnss_sat_t));
    memcpy(p->sat_cycle, merged_cycle, (size_t)m * sizeof(uint32_t));
    p->sat_count = m;
    p->state.sats_in_view = m;
    p->cons_cycle[cons] = p->cycle;
    mark_used(p);
}

static void handle(gnss_parser_t *p, char *line)
{
    if (line[0] != '$') {
        return;
    }

    char *star = strchr(line, '*');      /* drop the checksum */
    if (star) {
        *star = '\0';
    }

    char *f[MAX_FIELDS];
    char copy[LINE_MAX];
    /* plain C: strlcpy is not in glibc, and this must build on the host too */
    size_t ln = strlen(line);
    if (ln >= sizeof(copy)) {
        ln = sizeof(copy) - 1;
    }
    memcpy(copy, line, ln);
    copy[ln] = '\0';
    int n = split(copy, f, MAX_FIELDS);
    if (n < 1) {
        return;
    }

    if (is_type(f[0], "RMC")) {
        do_rmc(p, f, n);
    } else if (is_type(f[0], "GGA")) {
        do_gga(p, f, n);
    } else if (is_type(f[0], "GSA")) {
        do_gsa(p, f, n, talker_of(f[0]));
    } else if (is_type(f[0], "GSV")) {
        do_gsv(p, f, n, talker_of(f[0]));
    }
}

/* Days from 1970-01-01 to y-m-d (proleptic Gregorian). Hinnant's algorithm —
 * exact, branch-free, and free of timezone/DST entanglement. */
static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);                  /* [0, 399] */
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;      /* [0, 146096] */
    return era * 146097 + (int64_t)doe - 719468;
}

int64_t gnss_utc_to_epoch(const gnss_state_t *st)
{
    if (!st || st->year < 1970 || st->month < 1 || st->month > 12 || st->day < 1 || st->day > 31) {
        return 0;
    }
    int64_t days = days_from_civil(st->year, (unsigned)st->month, (unsigned)st->day);
    return days * 86400 + (int64_t)st->hour * 3600 + (int64_t)st->minute * 60 + st->second;
}

/* --- public --- */

gnss_parser_t *gnss_parser_create(void)
{
    return calloc(1, sizeof(gnss_parser_t));
}

void gnss_parser_destroy(gnss_parser_t *p)
{
    free(p);
}

void gnss_parser_feed(gnss_parser_t *p, const char *data, size_t len)
{
    if (!p || !data) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        char c = data[i];
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            p->line[p->len] = '\0';
            if (p->len > 0) {
                handle(p, p->line);
            }
            p->len = 0;
            continue;
        }
        if (p->len < LINE_MAX - 1) {
            p->line[p->len++] = c;
        } else {
            p->len = 0;                  /* overlong garbage: resync */
        }
    }
}

void gnss_parser_state(const gnss_parser_t *p, gnss_state_t *out)
{
    if (!p || !out) {
        return;
    }
    *out = p->state;
}

uint32_t gnss_parser_rmc_cycle(const gnss_parser_t *p)
{
    return p ? p->cycle : 0;
}

int gnss_parser_sats(const gnss_parser_t *p, gnss_sat_t *out, int max)
{
    if (!p || !out || max <= 0) {
        return 0;
    }
    int n = p->sat_count < max ? p->sat_count : max;
    memcpy(out, p->sats, (size_t)n * sizeof(gnss_sat_t));
    return n;
}
