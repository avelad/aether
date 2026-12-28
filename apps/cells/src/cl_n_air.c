/* NB-IoT from the LR2021's stream (cl_n_air.h). */
#include "cl_n_air.h"

#include <math.h>
#include <string.h>

#include "cl_g_air.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define RASTERS 5
static const float RASTER[RASTERS] = {-7500, -2500, 0, 2500, 7500}; /* where a carrier may be, Hz */
#define SURE_HZ 400   /* how close a 2G beacon gives the clock's error */
#define PULL_HZ 2800  /* and what it may be before that: 3.5 ppm at 800 MHz */
#define WANTED  (1u << 2 | 1u << 4 | 1u << 5) /* the messages that say something to show */

static float s_ppm;
static enum { NOT_KNOWN, ROUGHLY, KNOWN } s_clock;

void cl_n_clock(float ppm)
{
    if (s_clock != KNOWN) {
        s_ppm = s_clock ? s_ppm + (ppm - s_ppm) * 0.25f : ppm;
        s_clock = ROUGHLY;
    }
}
/* From one of these cells, whose pilots say it to a few hertz. */
static void clock_is(float ppm)
{
    s_ppm = s_clock == KNOWN ? s_ppm + (ppm - s_ppm) * 0.25f : ppm;
    s_clock = KNOWN;
}
void cl_n_clock_forget(void)
{
    s_clock = NOT_KNOWN;
}
bool cl_n_clock_known(float *ppm)
{
    *ppm = s_ppm;
    return s_clock != NOT_KNOWN;
}

int cl_n_look(uint32_t khz, cl_iot_t *out, uint32_t then)
{
    const int16_t *iq;
    int64_t from = cl_g_first();
    for (int tries = 0; !cl_g_samples(from, CL_G_LOOK, &iq); from = cl_g_first()) {
        if (cl_g_stream() < 0 || ++tries > 3) {
            return -1;
        }
    }
    const float dbm = cl_g_dbm();
    if (then) {
        cl_g_ahead(then);
    }
    const float err = s_clock ? s_ppm * (float)khz * 1e-3f : 0;
    float mid[RASTERS];
    for (int i = 0; i < RASTERS; i++) {
        mid[i] = RASTER[i] + err;
    }
    static const float SPAN[] = {[NOT_KNOWN] = PULL_HZ, [ROUGHLY] = SURE_HZ, [KNOWN] = 0};
    cl_nb_hit_t h[CL_N_CELLS];
    const int n = cl_nb_find(iq, CL_G_LOOK, mid, RASTERS, SPAN[s_clock], h, CL_N_CELLS);
    for (int i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof out[i]);
        const double whole = floor(h[i].at);
        out[i].pci = h[i].pci;
        out[i].off = h[i].off;
        out[i].place = from + (int64_t)whole;
        out[i].part = (float)(h[i].at - whole);
        out[i].frame = h[i].frame;
        out[i].dbm = dbm;
    }
    return n;
}

/* The clock's error by a cell whose MIB is read. One with the 4G carrier's code
 * does not say its place on the raster: the nearest it can have. */
static float clock_by(const cl_iot_t *c, uint32_t khz)
{
    float err = c->off - (float)c->mib.raster;
    if (c->mib.place == CL_NB_SAME) {
        const float known = s_clock ? s_ppm * (float)khz * 1e-3f : 0;
        for (int i = 0; i < RASTERS; i++) {
            const float e = c->off - RASTER[i];
            err = RASTER[i] != 0 && fabsf(e - known) < fabsf(err - known) ? e : err;
        }
    }
    return err / ((float)khz * 1e-3f);
}
/* Moves on by whole frames. */
static void ahead(cl_iot_t *c, int frames)
{
    c->place += (int64_t)frames * CL_N_FRAME;
    c->part -= (float)frames * CL_N_FRAME * 1e-6f * c->ppm;
    const float whole = floorf(c->part);
    c->place += (int64_t)whole;
    c->part -= whole;
    c->frame = (c->frame + frames) % CL_N_CYCLE;
}
static cl_nb_rx_t s_rx;
/* Takes in one subframe of the frame c is at, and follows its place. */
static bool sub_in(cl_iot_t *c, int sub)
{
    const int16_t *iq;
    const int64_t at = c->place + (int64_t)sub * CL_N_SUB;
    if (!cl_g_samples(at - CL_N_PAD, CL_N_SUB + 2 * CL_N_PAD, &iq)) {
        return false;
    }
    cl_nb_sub(&s_rx, iq, (double)CL_N_PAD + c->part, sub);
    if (s_rx.snr > 0) {
        c->part += clipf(s_rx.late, 1) * 0.05f;
        const float whole = floorf(c->part);
        c->place += (int64_t)whole;
        c->part -= whole;
    }
    c->off = s_rx.off;
    if (s_rx.share > 0) { /* two antennas send the rest at half their pilots' power (36.213 16.2.2) */
        c->dbm = cl_g_dbm() + 10 * log10f(fminf(s_rx.share / (c->mib.ports == 2 ? 2 : 1), 1));
    }
    return true;
}

/* A cell being read: what is known of it, and what is still to come. */
typedef struct {
    uint32_t khz;
    cl_iot_t *c;
    cl_info_t *o;
    void (*on_message)(int done, int of);
    bool whole, named;
    int left;      /* frames before giving up */
    int done, of;  /* messages */
    uint32_t todo; /* bit i: the schedule's i-th */
    cl_nb_msg_t sib1, msg[CL_NB_SI_MAX];
    uint8_t out[CL_NB_SOFT];
} job_t;
static job_t s_job;

static void cut_all(job_t *j)
{
    cl_nb_msg_cut(&j->sib1);
    for (int i = 0; i < CL_NB_SI_MAX; i++) {
        cl_nb_msg_cut(&j->msg[i]);
    }
}
/* The messages a subframe is of, bit i for the schedule's i-th. */
static uint32_t messages_in(const job_t *j, int sub)
{
    const cl_iot_t *c = j->c;
    uint32_t now = 0;
    if (!j->named || !cl_nb_is_data(&c->mib, &c->sched, c->pci, c->frame, sub)) {
        return 0;
    }
    bool first = true; /* the frame's first that may carry one: a repeat starts at it */
    for (int k = 0; k < sub; k++) {
        first = first && !cl_nb_is_data(&c->mib, &c->sched, c->pci, c->frame, k);
    }
    for (int i = 0; i < c->sched.count; i++) {
        const bool start = first && cl_nb_is_si(&c->sched, i, c->frame);
        now |= j->todo >> i & 1 && (j->msg[i].got || start) ? 1u << i : 0;
    }
    return now;
}
/* The MIB is in: what is read next. False when the cell cannot be one. */
static bool mib_in(job_t *j)
{
    cl_iot_t *c = j->c;
    c->ppm = clock_by(c, j->khz);
    if (fabsf(c->ppm) * (float)j->khz * 1e-3f > PULL_HZ + SURE_HZ || !cl_nb_msg_sib1(&j->sib1, &c->mib)) {
        return false;
    }
    c->known = true;
    c->frame = c->mib.frame;
    /* SIB1 comes every 16, 32 or 64 frames. */
    j->left = (j->whole ? 24 : 5) * (64 >> c->mib.sib1 % 3) + 32;
    return true;
}
/* SIB1 is in: the others' turns. */
static void sib1_in(job_t *j)
{
    cl_iot_t *c = j->c;
    int longest = 0;
    j->named = true;
    c->ppm = clock_by(c, j->khz);
    if (c->mib.place != CL_NB_SAME) {
        clock_is(c->ppm);
    }
    for (int i = 0; i < c->sched.count; i++) {
        if (c->sched.si[i].sibs & WANTED) {
            j->todo |= 1u << i;
            j->of++;
            longest = c->sched.si[i].period > longest ? c->sched.si[i].period : longest;
            cl_nb_msg_si(&j->msg[i], &c->mib, &c->sched, i);
        }
    }
    j->on_message(++j->done, ++j->of);
    /* Two rounds of the slowest, and half a minute at most. */
    j->left = 2 * longest + c->sched.count * c->sched.window + 16;
    j->left = j->left < 3000 ? j->left : 3000;
}
/* One subframe of the cell's frame. False when there is no more to read, and
 * *end says how it ended. */
static bool read_sub(job_t *j, int sub, cl_n_read_t *end)
{
    cl_iot_t *c = j->c;
    bool first = false;
    const uint32_t now = messages_in(j, sub);
    const bool name = c->known && !j->named && cl_nb_is_sib1(&c->mib, c->pci, c->frame, sub, &first) &&
                      (first || j->sib1.got);
    const int stream = cl_g_stream();
    /* Subframe 0 is always the cell's own: it keeps the clock. */
    if (!now && !name && sub != 0) {
        return true;
    }
    if (!sub_in(c, sub)) {
        cut_all(j);
        *end = CL_N_LOST;
        return cl_g_stream() == stream;
    }
    if (!c->known) {
        *end = CL_N_NONE;
        return !cl_nb_mib_add(&s_rx, c->frame, &c->mib) || mib_in(j);
    }
    if (name) {
        if (first) {
            cl_nb_msg_cut(&j->sib1);
        }
        if (cl_nb_msg_add(&j->sib1, &s_rx, c->frame, sub, j->out) &&
            cl_rrc_nb_sib1(j->out, j->sib1.bits, j->o, &c->sched)) {
            sib1_in(j);
            *end = j->whole ? CL_N_WHOLE : CL_N_NAMED;
            return j->whole && j->todo;
        }
        return true;
    }
    for (int i = 0; i < c->sched.count && now; i++) {
        if (now >> i & 1 && cl_nb_msg_add(&j->msg[i], &s_rx, c->frame, sub, j->out)) {
            cl_rrc_nb_si(j->out, j->msg[i].bits, j->o);
            j->todo &= ~(1u << i);
            j->on_message(++j->done, j->of);
        }
    }
    *end = CL_N_WHOLE;
    return !j->named || j->todo;
}

cl_n_read_t cl_n_read(uint32_t khz, cl_iot_t *c, bool whole, cl_info_t *o, void (*on_message)(int done, int of))
{
    job_t *j = &s_job;
    memset(j, 0, sizeof *j);
    j->khz = khz;
    j->c = c;
    j->o = o;
    j->on_message = on_message;
    j->whole = whole;
    j->left = whole ? 144 : 80; /* a MIB is the same for 64 */
    cl_nb_start(&s_rx, c->pci, c->off);
    cl_nb_mib_begin();
    c->known = false;
    for (; j->left > 0; j->left--, ahead(c, 1)) {
        /* On to the first frame there still is, when the work fell behind. */
        for (; c->place < cl_g_first() + CL_N_PAD; ahead(c, 1)) {
            cut_all(j);
        }
        for (int sub = 0; sub < 10; sub++) {
            cl_n_read_t end;
            if (!read_sub(j, sub, &end)) {
                return end;
            }
        }
        if (!(j->left & 7)) {
            vTaskDelay(1);
        }
    }
    return j->named ? CL_N_NAMED : CL_N_NONE;
}

bool cl_n_follow(cl_iot_t *c)
{
    enum {
        LOOKS = 8
    };
    int64_t from;
    if (!cl_g_fresh(&from)) {
        return false;
    }
    if (s_rx.pci != c->pci) {
        cl_nb_start(&s_rx, c->pci, c->off);
    }
    const int64_t gap = from + CL_N_PAD - c->place;
    if (gap > 0) {
        ahead(c, (int)(gap / CL_N_FRAME) + 1);
    }
    int seen = 0;
    float dbm = 0;
    for (int i = 0; i < LOOKS; i++, ahead(c, 1)) {
        if (!sub_in(c, 0)) {
            return false;
        }
        seen += s_rx.snr > 0;
        dbm += c->dbm;
    }
    c->dbm = dbm / LOOKS;
    return seen > LOOKS / 2;
}
