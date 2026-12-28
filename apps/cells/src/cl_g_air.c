/*
 * The LR2021's side (cl_g_air.h).
 *
 * The session's bursts follow one another without a gap, so they are one
 * stream, and a place in it is a count of samples. What is worked on is copied
 * out of it into s_buf; bursts not read in time are lost and the count goes on,
 * so nothing here has to keep up with the radio between two things it wants.
 */
#include "cl_g_air.h"

#include <math.h>
#include <string.h>

#include "esp_timer.h"
#include "os_rf.h"
#include "os_svc.h"

#define OWNER "cells"
#define BURST 4096 /* 16 ms */
#define HOLD  32   /* bursts the session holds: half a second */
#define LOOK  CL_G_LOOK /* two tones at least, which are up to 51 ms apart */
#define WIN   (9 * BURST)
#define GAIN  11 /* the chip's step: fixed */
#define FINE  64 /* a place's parts of a sample */
#define OPENS 4
#define WAIT_MS 1500 /* for a stream to start: retries included */
#define MARGIN 40 /* samples around a burst: the filter's reach, and what it may be off */

static bool (*s_gone)(void);
static os_rf_session_t *s_ses;
static uint32_t s_khz;
static int16_t s_rec[2 * BURST];
static int16_t s_buf[2 * WIN];
static int s_head;          /* where in it the first held is */
static int64_t s_from;      /* s_buf's first sample's place */
static int s_n;
static bool s_ahead;        /* tuned to s_khz already, by cl_g_ahead() */
static bool s_started;      /* the first burst gave the stream's origin */
static uint32_t s_tick;     /* the last burst's */
static int64_t s_place;     /* and its place */
static int s_stream;        /* counts them: a place in one is nothing in another */
static float s_dbm;

static int radio(void)
{
    for (int i = 0; i < os_rf_count(); i++) {
        os_rf_info_t f = {.size = sizeof f};
        if (!os_rf_info(i, &f) || !(f.modes & OS_RF_IQ)) {
            continue;
        }
        for (int k = 0; k < f.iq_rate_count; k++) {
            if (f.iq_rate_hz[k] == CL_G_RATE && f.iq_samples_max >= BURST) {
                return i;
            }
        }
    }
    return -1;
}
bool cl_g_here(void)
{
    return radio() >= 0;
}
void cl_g_init(bool (*gone)(void))
{
    s_gone = gone;
    s_ses = NULL;
}
void cl_g_close(void)
{
    if (s_ses) {
        os_rf_close(s_ses);
        os_chip_release(OS_CHIP_LORA, OWNER);
        s_ses = NULL;
    }
}

/* The next record into s_rec, with 0 ms one that is there already. 1 a burst, 0 the stream started over or stopped,
 * -1 nothing in time. */
static int next(uint32_t ms)
{
    const int64_t until = esp_timer_get_time() + ms * 1000LL;
    while (s_ses && !s_gone()) {
        const int64_t left = (until - esp_timer_get_time()) / 1000;
        uint32_t wait = 0;
        if (left > 0) {
            wait = left < 100 ? (uint32_t)left : 100;
        }
        os_rf_rec_t r = {.size = sizeof r};
        if (!os_rf_read(s_ses, &r, s_rec, sizeof s_rec, wait)) {
            if (left <= 0) {
                return -1;
            }
            continue;
        }
        if (r.type == OS_RF_REC_STOPPED) {
            cl_g_close();
            return 0;
        }
        if (r.type == OS_RF_REC_STARTED && r.freq_hz == s_khz * 1000) {
            s_started = false;
            s_stream++;
            s_n = 0;
            return 0;
        }
        if (r.type != OS_RF_REC_IQ || r.freq_hz != s_khz * 1000 || r.bytes != sizeof s_rec) {
            continue;
        }
        s_place = s_started ? s_place + (int32_t)(r.iq_t - s_tick) / 4 : 0;
        s_tick = r.iq_t;
        s_started = true;
        if (r.rssi_x2 != INT16_MIN) {
            const float dbm = (float)r.rssi_x2 / 2;
            s_dbm = s_dbm == 0 ? dbm : s_dbm + (dbm - s_dbm) * 0.25f;
        }
        return 1;
    }
    return -1;
}

/* Has n samples from place `from` on at *iq. False: they went by, or the
 * stream did. */
static bool have(int64_t from, int n, const int16_t **iq)
{
    if (from < s_from && s_n) {
        return false;
    }
    const int64_t drop = from - s_from;
    if (s_n && drop > 0) {
        const int k = drop < s_n ? (int)drop : s_n;
        s_head += k;
        s_n -= k;
        s_from += k;
    }
    while (!s_n || s_from + s_n < from + n) {
        /* The radio starts over by itself, and says so. */
        const int got = next(WAIT_MS);
        if (got != 1) {
            return false;
        }
        if (s_place + BURST <= from) {
            s_n = 0;
            continue;
        }
        if (!s_n || s_place != s_from + s_n) { /* the first, or some were lost before it */
            s_n = 0;
            s_from = s_place;
        }
        int skip = 0;
        if (!s_n && from > s_from) {
            skip = (int)(from - s_from);
            s_from = from;
        }
        if (s_n + BURST - skip > WIN) {
            return false;
        }
        /* Moved back only when there is no room after them: a millisecond is
         * asked for at a time. */
        if (!s_n) {
            s_head = 0;
        } else if (s_head + s_n + BURST - skip > WIN) {
            memmove(s_buf, s_buf + 2 * (size_t)s_head, (size_t)s_n * 4);
            s_head = 0;
        }
        memcpy(s_buf + 2 * (size_t)(s_head + s_n), s_rec + 2 * (size_t)skip, (size_t)(BURST - skip) * 4);
        s_n += BURST - skip;
        if (s_from > from) { /* what was asked for is gone: these are the first there are */
            return false;
        }
    }
    *iq = s_buf + 2 * (s_head + (from - s_from));
    return true;
}

bool cl_g_samples(int64_t from, int n, const int16_t **iq)
{
    return have(from, n, iq);
}
int64_t cl_g_first(void)
{
    return s_n ? s_from : 0;
}
bool cl_g_fresh(int64_t *from)
{
    /* What waited while nobody read is old: from the last there is on. */
    const int stream = s_stream;
    for (int i = 0; i < 2 * HOLD && next(0) == 1; i++) {
    }
    if (next(WAIT_MS) != 1 || stream != s_stream || !s_ses) {
        return false;
    }
    s_n = 0;
    s_from = s_place + BURST;
    *from = s_from;
    return true;
}
void cl_g_ahead(uint32_t khz)
{
    if (s_ses && khz != s_khz) {
        s_khz = khz;
        s_started = false;
        s_ahead = os_rf_tune(s_ses, khz * 1000) == OS_RF_OK;
    }
}
float cl_g_dbm(void)
{
    return s_dbm;
}

static cl_g_err_t opened(void)
{
    const int i = radio();
    if (i < 0) {
        return CL_G_FAILED;
    }
    const os_rf_cfg_t c = {.size = sizeof c,
        .mode = OS_RF_IQ,
        .freq_hz = s_khz * 1000,
        .iq_rate_hz = CL_G_RATE,
        .iq_samples = BURST,
        .iq_period_ticks = BURST * 4, /* no gap */
        .ring_bytes = HOLD * BURST * 4,
        .iq_gain = GAIN};
    switch (os_rf_open(i, &c, &s_ses)) {
    case OS_RF_OK:
        os_chip_claim(OS_CHIP_LORA, OWNER, false);
        return CL_G_OK;
    case OS_RF_E_BUSY:
        return CL_G_BUSY;
    case OS_RF_E_NO_MEMORY:
        return CL_G_NO_MEMORY;
    default:
        return CL_G_FAILED;
    }
}

cl_g_err_t cl_g_tune(uint32_t khz)
{
    if (s_ses && khz == s_khz && s_started) {
        return CL_G_OK;
    }
    const bool ahead = s_ahead && khz == s_khz;
    s_ahead = false;
    for (int i = 0; i < OPENS && !s_gone(); i++) {
        s_khz = khz;
        s_started = false;
        s_n = 0;
        s_dbm = 0;
        if (s_ses) {
            if (!ahead || i) {
                os_rf_tune(s_ses, khz * 1000);
            }
        } else {
            const cl_g_err_t e = opened();
            if (e != CL_G_OK) {
                s_ses = NULL;
                return e;
            }
        }
        const int64_t until = esp_timer_get_time() + 2000LL * WAIT_MS;
        while (s_ses && !s_gone() && !s_started && esp_timer_get_time() < until) {
            if (next(WAIT_MS) != 1) {
                continue;
            }
            /* The first burst is part of what is looked at. */
            memcpy(s_buf, s_rec, sizeof s_rec);
            s_head = 0;
            s_from = s_place;
            s_n = BURST;
        }
        if (s_started) {
            return CL_G_OK;
        }
        cl_g_close();
    }
    return CL_G_FAILED;
}

/* Where frame b->fn + frames starts, samples from the stream's start. The
 * station's clock is the reference: the board's, which tunes it too, is slow by
 * as much as the station seems high. */
static double frame_at(const cl_beacon_t *b, int64_t frames)
{
    const double slow = b->off / (s_khz * 1e3);
    return (double)b->at / FINE + (double)frames * CL_G_FRAME * (1 - slow);
}
static void moved(cl_beacon_t *b, double by)
{
    b->at += (int64_t)floor(by * FINE + 0.5);
}

/* A place among those the found ones' synchronisation bursts take: those of a
 * beacon are ten frames apart, or eleven over the 51-multiframe's end. */
static bool known(const cl_beacon_t *b, int count, double place)
{
    for (int i = 0; i < count; i++) {
        const double frames = (place - (double)b[i].at / FINE) / CL_G_FRAME;
        const long k = (long)floor(frames + 0.5);
        if (fabs(frames - (double)k) < 0.02 && ((b[i].fn + k) % 51 + 51) % 51 % 10 == 1) {
            return true;
        }
    }
    return false;
}

int cl_g_look(cl_beacon_t *out, float *dbm)
{
    const int16_t *iq;
    static cl_tone_t t[CL_G_TONES];
    if (!s_ses) {
        return -1;
    }
    /* From here on; a stream that starts over is looked at from its start. */
    int64_t from = s_from;
    int tries = 0;
    while (!have(from, LOOK, &iq)) {
        if (!s_ses || s_gone() || ++tries > 3) {
            return -1;
        }
        from = s_n ? s_from : 0;
    }
    const int stream = s_stream;
    *dbm = s_dbm;
    const int n = cl_gsm_tones(iq, LOOK, t, CL_G_TONES);
    int count = 0;
    for (int i = 0; i < n && count < CL_G_BEACONS; i++) {
        const double place = (double)from + t[i].at + CL_G_FRAME;
        if (known(out, count, place)) {
            continue;
        }
        const int64_t w = (int64_t)place - 100;
        if (w < from || !have(w, 100 + 150 + 100, &iq)) {
            break;
        }
        double at = place - (double)w;
        cl_sch_t s;
        if (cl_gsm_sch(iq, 350, &at, t[i].off, &s)) {
            const double where = (double)w + at;
            if (!known(out, count, where)) {
                out[count++] = (cl_beacon_t){
                    .bsic = s.bsic, .off = t[i].off, .at = (int64_t)floor(where * FINE + 0.5), .fn = s.fn};
            }
        }
    }
    return stream == s_stream && s_ses ? count : -1;
}

bool cl_g_level(float *dbm)
{
    /* The first bursts' average: the chip reads it every 10 ms. */
    for (int i = 0; i < 2; i++) {
        if (next(WAIT_MS) != 1) {
            return false;
        }
    }
    *dbm = s_dbm;
    return true;
}

/* What each of the eight 51-multiframes carries (TS 45.002 6.3.1.3): 1, 2, 3, 4
 * and others, 3, 4. */
#define TC_WHOSE (1u << 2 | 1u << 6)
int cl_g_stream(void)
{
    return s_ses ? s_stream : -1;
}
bool cl_g_read(cl_beacon_t *b, bool whole, cl_gsm_info_t *o, unsigned *heard, void (*on_message)(void))
{
    enum {
        CYCLE = 8,
        ROUNDS = 3,
        LEN = 2 * MARGIN + 3 * 1154 + 150 /* four bursts and what is between them */
    };
    const int stream = s_stream;
    int bad = 0;
    int k = 0; /* multiframes from the one the beacon's burst is in */
    const int into = b->fn % 51;
    for (int i = 0; i < CYCLE * ROUNDS + 1 && !s_gone(); i++, k++) {
        const double at = frame_at(b, 51LL * k + 2 - into);
        const int64_t w = (int64_t)at - MARGIN;
        const int16_t *iq;
        if (s_n && w < s_from) {
            continue; /* it began before what is still here */
        }
        const bool got = have(w, LEN, &iq);
        if (stream != s_stream || !s_ses) {
            return false;
        }
        if (!got) {
            continue;
        }
        const int fn = (int)(((int64_t)b->fn + 51LL * k + 2 - into + CL_G_HYPER) % CL_G_HYPER);
        const int tc = fn / 51 % CYCLE;
        uint8_t msg[23];
        float by;
        if (cl_gsm_block(iq, LEN, at - (double)w, b->off, b->bsic, msg, &by)) {
            *heard |= 1u << tc;
            bad = 0;
            moved(b, by * 0.5);
            if (cl_gsm_parse(msg, o)) {
                on_message();
            }
        } else if (++bad == CYCLE && !*heard) {
            return false; /* a whole cycle of nothing */
        }
        if (o->seen & 1 << 3 && (!whole || *heard == 0xff)) {
            return true;
        }
    }
    return false;
}

bool cl_g_follow(cl_beacon_t *b, float *dbm)
{
    const int stream = s_stream;
    int64_t from;
    if (!cl_g_fresh(&from)) {
        return false;
    }
    int64_t frames = (int64_t)(((double)from + BURST - (double)b->at / FINE) / CL_G_FRAME);
    for (;; frames++) {
        const int64_t t3 = ((b->fn + frames) % 51 + 51) % 51;
        if (t3 % 10 == 0 && t3 < 50) {
            break;
        }
    }
    const int64_t w = (int64_t)frame_at(b, frames) - MARGIN;
    enum {
        LEN = 2 * MARGIN + 140
    };
    const int16_t *iq;
    cl_tone_t t;
    if (!have(w, LEN, &iq) || stream != s_stream) {
        return false;
    }
    *dbm = s_dbm;
    if (!cl_gsm_tones(iq, LEN, &t, 1)) {
        return false;
    }
    /* The tone's own place is rough; a slow correction holds a long watch. */
    const double d = t.at - (frame_at(b, frames) - (double)w);
    if (fabs(d) < 20) {
        moved(b, d * 0.05);
    }
    return true;
}
