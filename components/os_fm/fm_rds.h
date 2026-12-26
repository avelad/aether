/*
 * RDS: the station's name, its programme type and its text -- private to
 * os_fm, portable, and run by test/host/test_fm.c.
 *
 * In: the 57 kHz subcarrier at zero, 5208.33 I/Q pairs a second (fm_demod.h).
 * The bits, blocks and groups are IEC 62106 (EN 50067); docs/apps/FM.md §4 says what
 * is taken from them and why a name waits to be heard twice.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RDS_NAME_CHARS 8
#define RDS_TEXT_CHARS 64
#define RDS_NAMES_MAX  6 /* of a name that changes, kept to tell a cycle from a text */
#define RDS_NAMES_JOIN 4 /* the longest cycle shown as one name */
/* UTF-8, at most three bytes a character. */
#define RDS_NAME_BYTES (RDS_NAMES_JOIN * (RDS_NAME_CHARS * 3 + 1) + 1)
#define RDS_TEXT_BYTES (RDS_TEXT_CHARS * 3 + 1)

#define RDS_UP        4  /* the bits are looked for at four times the input rate */
#define RDS_MF_N      18 /* taps of the matched filter, each of its RDS_UP phases */
#define RDS_FAR       8
#define RDS_GROUP_LEN 104

typedef struct {
    /* What it says, for the screen. */
    uint32_t revision; /* counts changes to the ones below */
    bool pi_known;
    uint16_t pi;
    int8_t pty;                /* 0-31, -1 until known */
    char name[RDS_NAME_BYTES]; /* "" until heard */
    char text[RDS_TEXT_BYTES]; /* "" for none, or blank */
    uint32_t blocks_ok, blocks_all;

    /* Bits. */
    float mf[RDS_UP][RDS_MF_N];
    float cosine[250], sine[250]; /* one turn, for the bit clock */
    float hist_i[2 * RDS_MF_N], hist_q[2 * RDS_MF_N];
    uint32_t hist_at;
    /* The subcarrier's own error: how far the squared signal turns between one
     * 5 ms sum and the next, and over RDS_FAR of them. */
    float sum_i, sum_q;
    uint32_t sum_n, sums;
    float past_i[RDS_FAR], past_q[RDS_FAR];
    float near_i, near_q, far_i, far_q;
    float error;      /* turns a sample at the input rate */
    float mix;        /* the turn it is at */
    float sq_i, sq_q; /* the squared signal's mean: twice the carrier's phase */
    float ph_c, ph_s;
    float clock; /* 0..1, one bit a turn */
    float line_i, line_q;
    uint32_t line_n;
    float peak; /* where in the turn the bits are */
    float last_x, last_d;
    uint32_t since;
    bool last_bit;

    /* Blocks. */
    uint32_t reg;
    uint32_t at; /* 0..103 */
    float votes[RDS_GROUP_LEN];
    int frame; /* where a group starts, or -1 */
    uint16_t block[4];
    uint8_t good;
    uint32_t groups;

    /* Groups. */
    uint16_t pi_next;
    uint8_t pi_streak;
    uint8_t pty_next, pty_streak;
    char seg[RDS_NAME_CHARS];
    uint8_t seg_streak[RDS_NAME_CHARS / 2];
    char names[RDS_NAMES_MAX][RDS_NAME_CHARS];
    uint16_t name_heard[RDS_NAMES_MAX];
    int name_n;
    int name_now;
    uint32_t name_since;
    bool name_cycle, name_many;
    char rt[RDS_TEXT_CHARS];
    uint16_t rt_have;
    int8_t rt_ab;
    int8_t rt_last;
    uint8_t rt_wraps;
} fm_rds_t;

void fm_rds_init(fm_rds_t *s);
/* Another station: forgets everything but the filters. */
void fm_rds_reset(fm_rds_t *s);
/* `n` int16 values, I and Q in turn. */
void fm_rds_run(fm_rds_t *s, const int16_t *iq, size_t n);
/* One group whose blocks in `good` (bit 0 = A) came whole; for the tests, and
 * what fm_rds_run() calls. */
void fm_rds_group(fm_rds_t *s, const uint16_t block[4], uint8_t good);
/* `n` characters of the RDS set to UTF-8; returns the bytes, without the NUL. */
size_t fm_rds_utf8(char *out, size_t cap, const char *in, size_t n);

#ifdef __cplusplus
}
#endif
