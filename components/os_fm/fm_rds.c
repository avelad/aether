/* fm_rds.h.
 *
 * No loop has to lock: the carrier's phase and the bit clock are both read
 * from averages of the squared signal, which find them again by themselves
 * after a fade. The frame is a vote too, so a station with half its blocks
 * gone still lines up. */
#include "fm_rds.h"

#include <math.h>
#include <string.h>

#define PI_F 3.14159265358979f

/* A bit is 1000/57 steps at four times the input rate. */
#define BIT_STEPS (1000.0f / 57)
/* The subcarrier is 48 times the bit rate, made by the same clock: whatever one
 * is off by, so is the other. Up to 135 ppm heard on the air. */
#define BITS_TO_CARRIER 48

#define SUM_LEN   26     /* input samples, 5 ms */
#define SUMS_MEAN 600.0f /* 3 s */

#define CARRIER_MEAN 1250.0f  /* steps, 60 ms: follows 1 Hz of error */
#define CLOCK_MEAN   10000.0f /* steps, half a second */

/* ------------------------------------------------------------------ text */

/* 0x80-0xFF of the basic set (IEC 62106 annex E), and the four places where the
 * lower half is not ASCII. What the system's fonts do not draw is here as the
 * plain letter under its mark, so a name keeps its shape. */
static const uint16_t HIGH[128] = {0x00E1, 0x00E0, 0x00E9, 0x00E8, 0x00ED, 0x00EC, 0x00F3, 0x00F2, 0x00FA,
    0x00F9, 0x00D1, 0x00C7, 'S', 0x00DF, 0x00A1, 'J', 0x00E2, 0x00E4, 0x00EA, 0x00EB, 0x00EE, 0x00EF, 0x00F4,
    0x00F6, 0x00FB, 0x00FC, 0x00F1, 0x00E7, 's', 'g', 'i', 'j', 0x00AA, 'a', 0x00A9, 0x2030, 'G', 'e', 'n',
    'o', 'p', 0x20AC, 0x00A3, 0x0024, '<', '^', '>', 'v', 0x00BA, 0x00B9, 0x00B2, 0x00B3, 0x00B1, 'I', 'n',
    'u', 0x00B5, 0x00BF, 0x00F7, 0x00B0, 0x00BC, 0x00BD, 0x00BE, 0x00A7, 0x00C1, 0x00C0, 0x00C9, 0x00C8,
    0x00CD, 0x00CC, 0x00D3, 0x00D2, 0x00DA, 0x00D9, 'R', 'C', 'S', 'Z', 0x00D0, 'L', 0x00C2, 0x00C4, 0x00CA,
    0x00CB, 0x00CE, 0x00CF, 0x00D4, 0x00D6, 0x00DB, 0x00DC, 'r', 'c', 's', 'z', 'd', 'l', 0x00C3, 0x00C5,
    0x00C6, 0x0152, 'y', 0x00DD, 0x00D5, 0x00D8, 0x00DE, 'N', 'R', 'C', 'S', 'Z', 'T', 0x00F0, 0x00E3, 0x00E5,
    0x00E6, 0x0153, 'w', 0x00FD, 0x00F5, 0x00F8, 0x00FE, 'n', 'r', 'c', 's', 'z', 't', 0x0020};

static uint32_t code_point(uint8_t c)
{
    if (c >= 0x80) {
        return HIGH[c - 0x80];
    }
    switch (c) {
    case 0x24:
        return 0x00A4;
    case 0x5E:
        return 0x2015;
    case 0x60:
        return '|'; /* two bars */
    case 0x7E:
        return 0x00AF;
    default:
        return c < 0x20 || c == 0x7F ? ' ' : c;
    }
}

size_t fm_rds_utf8(char *out, size_t cap, const char *in, size_t n)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        const uint32_t u = code_point((uint8_t)in[i]);
        if (u < 0x80 && k + 1 < cap) {
            out[k++] = (char)u;
        } else if (u >= 0x80 && u < 0x800 && k + 2 < cap) {
            out[k++] = (char)(0xC0 | (u >> 6));
            out[k++] = (char)(0x80 | (u & 0x3F));
        } else if (u >= 0x800 && k + 3 < cap) {
            out[k++] = (char)(0xE0 | (u >> 12));
            out[k++] = (char)(0x80 | ((u >> 6) & 0x3F));
            out[k++] = (char)(0x80 | (u & 0x3F));
        } else {
            break;
        }
    }
    if (cap) {
        out[k] = '\0';
    }
    return k;
}

/* Without the spaces at either end: where it starts, and its length. */
static const char *trim(const char *s, size_t *n)
{
    while (*n && (uint8_t)s[*n - 1] <= ' ') {
        (*n)--;
    }
    while (*n && (uint8_t)*s <= ' ') {
        s++;
        (*n)--;
    }
    return s;
}

/* ---------------------------------------------------------------- the name
 *
 * The standard wants eight fixed characters; stations also turn theirs into a
 * cycle of words ("RADIO", "ACTIVA", "EUROPA") or a scrolling text. A name is
 * taken once each of its four pairs has come twice with nothing different in
 * between, so two names are never mixed into one. The first is shown at once
 * and stays until the cycle closes and the words can be joined, or until a
 * later one has held for twenty seconds. */

#define NAME_HOLDS_GROUPS 228 /* 20 s */

static size_t name_put(char *out, size_t cap, size_t at, const char *name)
{
    size_t n = RDS_NAME_CHARS;
    const char *t = trim(name, &n);
    if (!n) {
        return at;
    }
    if (at && at + 1 < cap) {
        out[at++] = ' ';
    }
    return at + fm_rds_utf8(out + at, cap - at, t, n);
}

/* Where `name` is in the text, or -1. */
static int name_in_text(const char *text, const char *name)
{
    char one[RDS_NAME_CHARS * 3 + 1] = "";
    name_put(one, sizeof one, 0, name);
    const char *hit = one[0] ? strstr(text, one) : NULL;
    return hit ? (int)(hit - text) : -1;
}

/* The cycle's words in the order they were heard, which may start in the
 * middle; in the text's order when it carries them all. */
static void cycle_order(const fm_rds_t *s, int order[RDS_NAMES_MAX])
{
    int pos[RDS_NAMES_MAX] = {0};
    bool all = true;
    for (int i = 0; i < s->name_n; i++) {
        order[i] = i;
        pos[i] = name_in_text(s->text, s->names[i]);
        all = all && pos[i] >= 0;
    }
    for (int i = 1; all && i < s->name_n; i++) {
        for (int k = i; k > 0 && pos[order[k]] < pos[order[k - 1]]; k--) {
            const int t = order[k];
            order[k] = order[k - 1];
            order[k - 1] = t;
        }
    }
}

static void name_show(fm_rds_t *s)
{
    char out[RDS_NAME_BYTES] = "";
    size_t k = 0;
    if (s->name_cycle && s->name_n <= RDS_NAMES_JOIN) {
        int order[RDS_NAMES_MAX];
        cycle_order(s, order);
        for (int i = 0; i < s->name_n; i++) {
            k = name_put(out, sizeof out, k, s->names[order[i]]);
        }
    } else if (s->name_n) {
        int best = 0;
        for (int i = 1; i < s->name_n && (s->name_many || s->name_cycle); i++) {
            best = s->name_heard[i] > s->name_heard[best] ? i : best;
        }
        name_put(out, sizeof out, 0, s->names[best]);
    }
    if (strcmp(out, s->name) != 0) {
        memcpy(s->name, out, sizeof out);
        s->revision++;
    }
}

static void name_forget(fm_rds_t *s)
{
    s->name_n = 0;
    s->name_now = -1;
    s->name_cycle = false;
    s->name_many = false;
}

/* A whole name was heard. */
static void name_heard(fm_rds_t *s, const char *name)
{
    size_t n = RDS_NAME_CHARS;
    trim(name, &n);
    if (!n) {
        return; /* blank between two words */
    }
    int at = -1;
    for (int i = 0; i < s->name_n; i++) {
        if (!memcmp(s->names[i], name, RDS_NAME_CHARS)) {
            at = i;
        }
    }
    if (at >= 0 && at == s->name_now) {
        if (s->name_n > 1 && !s->name_cycle && s->groups - s->name_since > NAME_HOLDS_GROUPS) {
            memmove(s->names[0], name, RDS_NAME_CHARS);
            s->name_n = 1;
            s->name_now = 0;
            s->name_many = false;
            name_show(s);
        }
        return;
    }
    if (at >= 0) {
        s->name_cycle = true;
    } else if (s->name_n < RDS_NAMES_MAX) {
        at = s->name_n++;
        memcpy(s->names[at], name, RDS_NAME_CHARS);
        s->name_heard[at] = 0;
    } else {
        s->name_many = true;
        s->name_now = -1;
        name_show(s);
        return;
    }
    s->name_heard[at]++;
    s->name_now = at;
    s->name_since = s->groups;
    name_show(s);
}

static void group_name(fm_rds_t *s, int i, uint16_t d)
{
    const char two[2] = {(char)(d >> 8), (char)d};
    if (s->seg_streak[i] && memcmp(s->seg + (size_t)2 * i, two, 2) != 0) {
        memset(s->seg_streak, 0, sizeof s->seg_streak);
    }
    memcpy(s->seg + (size_t)2 * i, two, 2);
    if (s->seg_streak[i] < 2) {
        s->seg_streak[i]++;
    }
    for (int k = 0; k < RDS_NAME_CHARS / 2; k++) {
        if (s->seg_streak[k] < 2) {
            return;
        }
    }
    name_heard(s, s->seg);
}

/* ---------------------------------------------------------------- the text */

static void text_done(fm_rds_t *s, size_t n)
{
    const char *t = trim(s->rt, &n);
    char out[RDS_TEXT_BYTES] = "";
    fm_rds_utf8(out, sizeof out, t, n);
    if (strcmp(out, s->text) != 0) {
        memcpy(s->text, out, sizeof out);
        s->revision++;
        name_show(s); /* it may order a cycle */
    }
}

/* `n` characters at place `i` of a text sent `n` at a time. */
static void group_text(fm_rds_t *s, int ab, int i, const char *c, int n)
{
    if (ab != s->rt_ab) {
        s->rt_ab = (int8_t)ab;
        s->rt_have = 0;
    }
    if ((s->rt_have >> i & 1) && memcmp(s->rt + (size_t)i * n, c, (size_t)n) != 0) {
        s->rt_have = 0; /* another text without the flag that says so */
    }
    if (!s->rt_have) {
        s->rt_wraps = 0;
        s->rt_last = -1;
    }
    memcpy(s->rt + (size_t)i * n, c, (size_t)n);
    s->rt_have |= (uint16_t)(1u << i);
    if (i <= s->rt_last && s->rt_wraps < 3) {
        s->rt_wraps++;
    }
    s->rt_last = (int8_t)i;

    /* Whole when there is no hole up to its end: the carriage return, the
     * last place, or, from a station that sends neither, the furthest place
     * after two rounds. */
    int len = 0;
    while (len < 16 && (s->rt_have >> len & 1)) {
        const char *cr = memchr(s->rt + (size_t)len * n, '\r', (size_t)n);
        if (cr) {
            text_done(s, (size_t)(cr - s->rt));
            return;
        }
        len++;
    }
    if (len == 16 || (s->rt_have >> len == 0 && s->rt_wraps >= 2)) {
        text_done(s, (size_t)len * n);
    }
}

/* ------------------------------------------------------------------ groups */

static void station_code(fm_rds_t *s, uint16_t pi)
{
    if (pi != s->pi_next) {
        s->pi_next = pi;
        s->pi_streak = 0;
    }
    const bool pi_sure = s->pi_streak == 2; /* the third in a row */
    if (s->pi_streak < 3) {
        s->pi_streak++;
    }
    if (pi_sure && (!s->pi_known || pi != s->pi)) {
        if (s->pi_known) { /* another station on this frequency */
            name_forget(s);
            memset(s->seg_streak, 0, sizeof s->seg_streak);
            s->rt_have = 0;
            s->name[0] = '\0';
            s->text[0] = '\0';
            s->pty = -1;
        }
        s->pi_known = true;
        s->pi = pi;
        s->revision++;
    }
}

static void programme_type(fm_rds_t *s, uint8_t pty)
{
    if (pty != s->pty_next) {
        s->pty_next = pty;
        s->pty_streak = 0;
    }
    const bool pty_sure = s->pty_streak == 3;
    if (s->pty_streak < 4) {
        s->pty_streak++;
    }
    if (pty_sure && s->pty != (int8_t)pty) {
        s->pty = (int8_t)pty;
        s->revision++;
    }
}

void fm_rds_group(fm_rds_t *s, const uint16_t block[4], uint8_t good)
{
    s->groups++;
    if (good & 1) {
        station_code(s, block[0]);
    }
    if (!(good & 2)) {
        return; /* the kind of group is in B */
    }
    const uint16_t b = block[1];
    programme_type(s, (uint8_t)(b >> 5 & 31));
    const int kind = b >> 12;
    const bool version_b = b >> 11 & 1;
    if (kind == 0 && (good & 8)) {
        group_name(s, b & 3, block[3]);
    } else if (kind == 2 && !version_b && (good & 12) == 12) {
        const char c[4] = {(char)(block[2] >> 8), (char)block[2], (char)(block[3] >> 8), (char)block[3]};
        group_text(s, b >> 4 & 1, b & 15, c, 4);
    } else if (kind == 2 && version_b && (good & 8)) {
        const char c[2] = {(char)(block[3] >> 8), (char)block[3]};
        group_text(s, b >> 4 & 1, b & 15, c, 2);
    }
}

/* ------------------------------------------------------------------ blocks */

/* The ten check bits' offset words: which of the four a block is (C has two). */
static int block_of(uint32_t word)
{
    uint32_t r = word & 0x3FFFC00;
    for (int i = 25; i >= 10; i--) {
        if (r >> i & 1) {
            r ^= 0x5B9u << (i - 10);
        }
    }
    switch ((r ^ word) & 0x3FF) {
    case 0x0FC:
        return 0;
    case 0x198:
        return 1;
    case 0x168:
    case 0x350:
        return 2;
    case 0x1B4:
        return 3;
    default:
        return -1;
    }
}

/* At the end of every group: the place most blocks agree on, and the votes
 * fade, so a slipped bit is followed within about a second. */
static void frame_vote(fm_rds_t *s)
{
    int best = 0;
    for (int i = 0; i < RDS_GROUP_LEN; i++) {
        s->votes[i] *= 0.92f;
        best = s->votes[i] > s->votes[best] ? i : best;
    }
    if (s->votes[best] < 1.9f) {
        s->frame = -1;
    } else if (s->frame < 0 || s->votes[best] > s->votes[s->frame] + 1.0f) {
        s->frame = best;
    }
}

static void bit(fm_rds_t *s, bool one)
{
    s->reg = (s->reg << 1 | one) & 0x3FFFFFF;
    const int at = (int)s->at;
    s->at = at + 1 == RDS_GROUP_LEN ? 0 : (uint32_t)at + 1;
    const int which = block_of(s->reg);
    if (which >= 0) {
        /* Where the group this block belongs to began. */
        s->votes[(at + 2 * RDS_GROUP_LEN - 25 - 26 * which) % RDS_GROUP_LEN] += 1.0f;
    }
    if (s->frame >= 0) {
        const int in = (at - s->frame + RDS_GROUP_LEN) % RDS_GROUP_LEN;
        if (in % 26 == 25) {
            const unsigned b = (unsigned)in / 26;
            s->blocks_all++;
            if (which == (int)b) {
                s->block[b] = (uint16_t)(s->reg >> 10);
                s->good |= (uint8_t)(1u << b);
                s->blocks_ok++;
            }
            if (b == 3) {
                fm_rds_group(s, s->block, s->good);
                s->good = 0;
            }
        }
    }
    if (at == RDS_GROUP_LEN - 1) {
        frame_vote(s);
    }
}

/* -------------------------------------------------------------------- bits */

/* The filter: a band-limited interpolator run into the shape of a bit, one
 * turn of a sine (IEC 62106's biphase symbol). */
void fm_rds_init(fm_rds_t *s)
{
    memset(s, 0, sizeof *s);
    const int n = RDS_UP * RDS_MF_N;
    const int half = (int)(BIT_STEPS / 2);
    const float mid = (float)(n - 1) * 0.5f;
    const int span = n / 2 - half; /* the interpolator's reach, either side */
    for (int i = 0; i < n; i++) {
        float sum = 0;
        for (int k = -half; k <= half; k++) {
            const float x = (float)i - mid - (float)k;
            if (fabsf(x) > (float)span) {
                continue;
            }
            const float w = 0.5f + 0.5f * cosf(PI_F * x / ((float)span + 1));
            const float u = PI_F * x / RDS_UP;
            sum += w * (fabsf(u) < 1e-6f ? 1.0f : sinf(u) / u) * sinf(2 * PI_F * (float)k / BIT_STEPS);
        }
        s->mf[i % RDS_UP][RDS_MF_N - 1 - i / RDS_UP] = sum / BIT_STEPS;
    }
    for (int i = 0; i < 250; i++) {
        s->cosine[i] = cosf(2 * PI_F * (float)i / 250);
        s->sine[i] = sinf(2 * PI_F * (float)i / 250);
    }
    fm_rds_reset(s);
}

void fm_rds_reset(fm_rds_t *s)
{
    const uint32_t revision = s->revision;
    memset(s, 0, offsetof(fm_rds_t, mf));
    memset(s->hist_i, 0, sizeof *s - offsetof(fm_rds_t, hist_i));
    s->revision = revision + 1;
    s->pty = -1;
    s->ph_c = 1;
    s->frame = -1;
    s->rt_ab = -1;
    s->rt_last = -1;
    s->name_now = -1;
}

/* The carrier's direction: half the angle of the squared signal's mean, on the
 * side it was on -- the other one only turns every bit over, and the bits are
 * sent as changes. */
static void carrier(fm_rds_t *s)
{
    const float a = 0.5f * atan2f(s->sq_q, s->sq_i);
    const float c = cosf(a);
    const float q = sinf(a);
    const bool other = c * s->ph_c + q * s->ph_s < 0;
    s->ph_c = other ? -c : c;
    s->ph_s = other ? -q : q;
}

/* One step at four times the input rate. */
static void step(fm_rds_t *s, float i, float q)
{
    s->sq_i += (i * i - q * q - s->sq_i) / CARRIER_MEAN;
    s->sq_q += (2 * i * q - s->sq_q) / CARRIER_MEAN;
    const float x = i * s->ph_c + q * s->ph_s;

    /* The bit clock is a line in the squared signal. */
    const float t = s->clock;
    s->clock += 1 / BIT_STEPS + s->error / (RDS_UP * BITS_TO_CARRIER);
    s->clock -= s->clock >= 1 ? 1 : 0;
    const int turn = (int)(t * 250) % 250;
    const float mean = s->line_n < (uint32_t)CLOCK_MEAN ? (float)++s->line_n : CLOCK_MEAN;
    s->line_i += (x * x * s->cosine[turn] - s->line_i) / mean;
    s->line_q += (x * x * s->sine[turn] - s->line_q) / mean;

    /* From the last peak, in turns, -0.5..0.5: a bit is read as it crosses 0. */
    float d = t - s->peak;
    d -= floorf(d + 0.5f);
    s->since++;
    if (s->last_d < 0 && d >= 0 && d < 0.25f && (float)s->since > BIT_STEPS / 2) {
        const float v = s->last_x + (x - s->last_x) * (-s->last_d / (d - s->last_d));
        const bool one = v > 0;
        bit(s, one != s->last_bit);
        s->last_bit = one;
        s->since = 0;
    }
    s->last_d = d;
    s->last_x = x;
}

/* The near turn is certain up to 50 Hz and coarse; the far one is eight times
 * finer and says it only within a turn, which the near one settles. */
static void error_measure(fm_rds_t *s)
{
    const uint32_t at = s->sums % RDS_FAR;
    const uint32_t last = (s->sums + RDS_FAR - 1) % RDS_FAR;
    const float i = s->sum_i;
    const float q = s->sum_q;
    const float mean = (float)s->sums < SUMS_MEAN ? (float)(s->sums + 1) : SUMS_MEAN;
    s->near_i += (i * s->past_i[last] + q * s->past_q[last] - s->near_i) / mean;
    s->near_q += (q * s->past_i[last] - i * s->past_q[last] - s->near_q) / mean;
    s->far_i += (i * s->past_i[at] + q * s->past_q[at] - s->far_i) / mean;
    s->far_q += (q * s->past_i[at] - i * s->past_q[at] - s->far_q) / mean;
    s->past_i[at] = i;
    s->past_q[at] = q;
    s->sums++;
    const float near = atan2f(s->near_q, s->near_i) / (2 * PI_F);
    float far = atan2f(s->far_q, s->far_i) / (2 * PI_F);
    far += roundf(near * RDS_FAR - far);
    s->error = far / (2 * RDS_FAR * SUM_LEN); /* the square turns twice as fast */
}

void fm_rds_run(fm_rds_t *s, const int16_t *iq, size_t n)
{
    for (size_t k = 0; k + 1 < n; k += 2) {
        const float ri = (float)iq[k];
        const float rq = (float)iq[k + 1];
        s->sum_i += ri * ri - rq * rq;
        s->sum_q += 2 * ri * rq;
        if (++s->sum_n == SUM_LEN) {
            error_measure(s);
            s->sum_n = 0;
            s->sum_i = 0;
            s->sum_q = 0;
        }
        s->mix += s->error;
        s->mix -= floorf(s->mix);
        const float c = cosf(2 * PI_F * s->mix);
        const float d = sinf(2 * PI_F * s->mix);

        const uint32_t at = s->hist_at;
        s->hist_i[at] = s->hist_i[at + RDS_MF_N] = ri * c + rq * d;
        s->hist_q[at] = s->hist_q[at + RDS_MF_N] = rq * c - ri * d;
        s->hist_at = at + 1 == RDS_MF_N ? 0 : at + 1;
        const float *hi = s->hist_i + s->hist_at;
        const float *hq = s->hist_q + s->hist_at;
        for (int p = 0; p < RDS_UP; p++) {
            float i = 0;
            float q = 0;
            for (int t = 0; t < RDS_MF_N; t++) {
                i += hi[t] * s->mf[p][t];
                q += hq[t] * s->mf[p][t];
            }
            step(s, i, q);
        }
        carrier(s);
        if (s->hist_at == 0) {
            s->peak = atan2f(s->line_q, s->line_i) / (2 * PI_F);
        }
    }
}
