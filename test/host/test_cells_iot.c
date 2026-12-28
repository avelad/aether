/*
 * The Cell Scanner's NB-IoT side: its messages against ones packed by srsRAN's
 * ASN.1 encoder, and the receiver on invented cells (sim/nb_air.c), whose
 * transmitter is written from the specifications. Networks 001-01 and 001-02
 * do not exist, and every number the messages say is made up.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nb_air.h"

/* The session, with its insides. */
#include "cl_g_air.c"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cl_n_air.h"

static uint32_t s_seed = 7;
static int any(int n)
{
    s_seed = s_seed * 1664525u + 1013904223u;
    return (int)((uint64_t)s_seed * (uint32_t)n >> 32);
}

static const char SIB1_A[] = "4000308008062468007d00314e132508c90a40";
static const char SIB1_B[] = "40c03080080aacf000fa00312d132908cd0a46c2";
/* Barred, a second network with three digits, and everything optional. */
static const char SIB1_C[] = "7f003280080640082468007d20414ed44dd020c63602fdd42508c90a40";
static const char SI_A[] = "004269ab165960447d41fa1025232a225ab33466331af125420158dfa0205844449f8317a2120e050140107884ad"; /* SIB2, SIB3 */
static const char SI_B[] = "0042024ca69b19e50c20ca46d44cb5651527c180801af493d062f6aa81c1980c00080883c42568";
static const char SI5[] = "000c0260c352cf1884d0"; /* SIB5 */
/* SIB2 to SIB5, and everything optional the encoder has. */
static const char SI_C[] = "00c369ab165960447d41fa1025232a225ab33466331af125420158dfa0205844449f8317a2120e4430280a00a3c725d9"
    "2d17c04c4323c6578ccf081c4c2260c352cf1884ffc0dac59f88c63f70080244260203a080";

/* ---- the messages ---- */

static int bits(const char *hex, int n, uint8_t *b)
{
    nb_air_msg_t m;
    nb_air_hex(&m, n, hex);
    for (int i = 0; i < n; i++) {
        b[i] = m.b[i / 8] >> (7 - i % 8) & 1;
    }
    return n;
}
static void test_messages(void)
{
    uint8_t b[680];
    cl_info_t o = {0};
    cl_nb_sched_t s;
    assert(cl_rrc_nb_sib1(b, bits(SIB1_A, 440, b), &o, &s));
    assert(o.plmn_count == 1 && o.plmn[0].mcc == 1 && o.plmn[0].mnc == 1 && o.plmn[0].mnc_digits == 2);
    assert(o.has_tac && o.tac == 4660 && o.cell_id == 1000 * 256 + 1 && !o.barred && o.band == 20);
    assert(s.count == 2 && s.window == 16 && !s.offset && !s.map_len && !s.control);
    assert(s.si[0].period == 128 && s.si[0].every == 4 && s.si[0].bits == 552 && s.si[0].sibs == (1u << 2 | 1u << 3));
    assert(s.si[1].period == 256 && s.si[1].every == 4 && s.si[1].bits == 208 && s.si[1].sibs == 1u << 5);
    assert(cl_rrc_nb_si(b, bits(SI_A, 440, b), &o));
    assert(o.has_power && o.ref_power == -7 && o.up_khz == 837000 && o.levels == 3);
    assert(!o.nb_count);
    assert(cl_rrc_nb_si(b, bits(SI5, 120, b), &o));
    assert(o.nb_count == 1 && o.nb[0].tech == CL_IOT && o.nb[0].khz == 801000 && o.nb[0].band == 20);
    assert(!o.nb[0].same && !o.nb[0].pci_count);

    memset(&o, 0, sizeof o);
    assert(cl_rrc_nb_sib1(b, bits(SIB1_B, 440, b), &o, &s));
    assert(o.plmn[0].mnc == 2 && o.tac == 22136 && o.cell_id == 2000 * 256 + 1);
    assert(s.window == 32 && s.offset == 12 && s.si[0].period == 256 && s.si[1].period == 512);
    assert(cl_rrc_nb_si(b, bits(SI_B, 440, b), &o));
    assert(o.ref_power == 21 && o.up_khz == 844700 && o.levels == 2);

    memset(&o, 0, sizeof o);
    assert(cl_rrc_nb_sib1(b, bits(SIB1_C, 440, b), &o, &s));
    assert(o.barred && o.plmn_count == 2 && o.band == 20 && o.cell_id == 1001 * 256 + 2);
    assert(o.plmn[1].mcc == 1 && o.plmn[1].mnc == 2 && o.plmn[1].mnc_digits == 3);
    assert(s.map_len == 10 && s.map == 0x3bf && s.control == 2 && s.count == 2 && s.si[1].period == 256);
    assert(cl_rrc_nb_si(b, bits(SI_C, 680, b), &o));
    assert(o.up_khz == 837000 && o.levels == 3 && o.nb_count == 3);
    assert(o.nb[0].same && o.nb[0].pci_count == 3 && o.nb[0].pci[0] == 100 && o.nb[0].pci[2] == 102);
    assert(o.nb[1].khz == 801000 && !o.nb[1].pci_count);
    assert(o.nb[2].pci_count == 2 && o.nb[2].pci[0] == 503 && o.nb[2].pci[1] == 1);

    /* Cut short anywhere, or nonsense: read as far as it goes, and no further. */
    for (int n = 0; n < 680; n++) {
        cl_info_t x = {0};
        uint8_t *cut = malloc((size_t)n + 1); /* the sanitizer's guard is after it */
        bits(SI_C, n, cut);
        cl_rrc_nb_si(cut, n, &x);
        cl_rrc_nb_sib1(cut, n, &x, &s);
        for (int i = 0; i < n; i++) {
            cut[i] = (uint8_t)any(2);
        }
        cl_rrc_nb_si(cut, n, &x);
        cl_rrc_nb_sib1(cut, n, &x, &s);
        free(cut);
    }
}

/* ---- the receiver, on a fake radio ---- */

static nb_air_cell_t s_cell[4];
static int s_cells;
static float s_noise = 6;
static void air_read(uint32_t khz, int64_t at, int8_t *iq, size_t pairs)
{
    nb_air_read(s_cell, s_cells, khz, at, s_noise, &s_seed, iq, pairs);
}
static float air_dbm(uint32_t khz)
{
    return nb_air_dbm(s_cell, s_cells, khz, -108);
}
#include "cells_lora.h"
void vTaskDelay(uint32_t t)
{
    s_us += (int64_t)t * 1000;
}

static bool never(void)
{
    return false;
}
static int s_messages;
static int s_stall; /* us the work after each message takes */
static void message(int done, int of)
{
    assert(done <= of);
    s_messages++;
    s_us += s_stall;
}

static nb_air_cell_t cell(uint32_t khz, int pci, int place)
{
    static const int RASTER[4] = {-2500, 2500, 7500, 0};
    nb_air_cell_t c = {.khz = khz,
        .pci = pci,
        .place = place,
        .raster = RASTER[place],
        .control = 2,
        .ports = 2,
        .amplitude = 45,
        .dbm = -70,
        .frame = any(4096),
        .sib1 = 6,
        .window = 16,
        .count = 2};
    c.ahead = any(10000) * 1e-6;
    nb_air_hex(&c.name, 440, SIB1_A);
    c.si[0].period = 128;
    c.si[0].every = c.si[1].every = 4;
    nb_air_hex(&c.si[0].m, 552, SI_A);
    c.si[1].period = 256;
    nb_air_hex(&c.si[1].m, 208, SI5);
    return c;
}

static void one(const char *what, nb_air_cell_t c, float noise)
{
    cl_iot_t f[CL_N_CELLS];
    cl_info_t o = {0};
    s_cell[0] = c;
    s_cells = 1;
    s_noise = noise;
    cl_n_clock_forget();
    assert(cl_g_tune(c.khz) == CL_G_OK);
    int n = 0;
    for (int i = 0; i < 4 && n < 1; i++) {
        n = cl_n_look(c.khz, f, 0);
    }
    assert(n >= 1 && f[0].pci == c.pci);
    assert(fabsf(f[0].off - (float)c.raster - c.ppm * 1e-3f * (float)c.khz) < 60);
    /* The frame said is the one sent then. */
    const double t = ((double)s_origin + (double)f[0].place + f[0].part) / CL_G_RATE * (1 + c.ppm * 1e-6) + c.ahead;
    const double frame = t / 0.01;
    assert(fabs(frame - floor(frame + 0.5)) < 0.0012);
    assert((c.frame + (int64_t)floor(frame + 0.5)) % 8 == f[0].frame);
    s_messages = 0;
    const int64_t t0 = s_us;
    const cl_n_read_t got = cl_n_read(c.khz, &f[0], true, &o, message);
    printf("  %-22s pci %3d: got %d, %d messages, %.1f s\n", what, c.pci, got, s_messages, (double)(s_us - t0) * 1e-6);
    assert(got == CL_N_WHOLE && s_messages == 3);
    assert(f[0].mib.ports == c.ports && (int)f[0].mib.place == c.place && f[0].mib.r14 == !c.r13);
    assert(f[0].mib.sib1 == c.sib1 && f[0].mib.raster == (c.place == 1 || c.place == 2 ? c.raster : 0));
    assert(o.plmn[0].mcc == 1 && o.plmn[0].mnc == 1 && o.tac == 4660 && o.cell_id == 256001);
    assert(o.up_khz == 837000 && o.levels == 3 && o.ref_power == -7);
    assert(o.nb_count == 1 && o.nb[0].khz == 801000);
    if (noise < 10) {
        assert(fabsf(f[0].dbm - c.dbm) < 2.5f);
    }
    int held = 0;
    for (int i = 0; i < 20; i++) {
        s_us += 1000000;
        held += cl_n_follow(&f[0]);
    }
    assert(held >= 19);
}
static void test_air(void)
{
    cl_g_init(never);
    nb_air_cell_t c = cell(811400, 77, CL_NB_GUARD);
    one("guard band", c, 5);
    c = cell(791400, 254, CL_NB_GUARD);
    c.ports = 1;
    c.ppm = 2.5f;
    one("one antenna, 2.5 ppm", c, 5);
    c = cell(800600, 503, CL_NB_ALONE);
    c.r13 = true;
    c.ppm = -3;
    one("alone, release 13", c, 5);
    c = cell(820600, 129, CL_NB_GUARD);
    c.sib1 = 8; /* sixteen repeats */
    one("sixteen repeats", c, 5);
    one("under the noise", c, 38);
}
/* Within a 4G carrier: its symbols and pilots to be left out, and subframes. */
static void inband(int place)
{
    nb_air_cell_t c = cell(805000, 301, place);
    nb_air_hex(&c.name, 440, SIB1_C);
    c.blocked = 1u << 6;
    c.ppm = 1.2f;
    cl_iot_t f[CL_N_CELLS];
    cl_info_t o = {0};
    s_cell[0] = c;
    s_cells = 1;
    s_noise = 5;
    cl_n_clock_forget();
    assert(cl_g_tune(c.khz) == CL_G_OK && cl_n_look(c.khz, f, 0) >= 1);
    assert(cl_n_read(c.khz, &f[0], true, &o, message) == CL_N_WHOLE);
    assert(o.barred && o.plmn_count == 2 && o.up_khz == 837000 && o.nb_count == 1);
    assert((place == CL_NB_SAME || f[0].mib.crs == 2) && (int)f[0].mib.place == place);
    assert(fabsf(f[0].ppm - c.ppm) < 0.2f);
}
static void test_inband(void)
{
    inband(CL_NB_INBAND);
    inband(CL_NB_SAME);
}
/* Two on one carrier, the radio sent ahead meanwhile, a stream that starts
 * over, and nobody. */
static void test_trouble(void)
{
    cl_iot_t f[CL_N_CELLS];
    cl_info_t o = {0};
    s_noise = 4;
    s_cells = 2;
    s_cell[0] = cell(791400, 40, CL_NB_GUARD);
    s_cell[1] = cell(791400, 41, CL_NB_GUARD);
    s_cell[1].amplitude = 25;
    s_cell[1].ahead = s_cell[0].ahead + 0.0021;
    assert(cl_g_tune(791400) == CL_G_OK);
    int n = 0;
    for (int i = 0; i < 4 && n < 2; i++) {
        n = cl_n_look(791400, f, 791500);
        assert(s_freq == 791500000 && cl_g_tune(791400) == CL_G_OK);
    }
    printf("  two on a carrier: %d found\n", n);
    assert(n >= 1 && f[0].pci == 40 && (n < 2 || f[1].pci == 41));
    n = cl_n_look(791400, f, 0);
    assert(n >= 1);
    s_restart_in = 20;
    assert(cl_n_read(791400, &f[0], true, &o, message) == CL_N_LOST);
    assert(cl_n_look(791400, f, 0) >= 1);
    s_stall = 1200000; /* longer than what the radio holds: some of it is lost */
    assert(cl_n_read(791400, &f[0], true, &o, message) == CL_N_WHOLE);
    s_stall = 0;
    assert(cl_n_look(791400, f, 0) >= 1);
    assert(cl_n_read(791400, &f[0], false, &o, message) == CL_N_NAMED && o.tac == 4660);

    s_cells = 0;
    cl_n_clock_forget();
    int false_ones = 0;
    for (int i = 0; i < 40; i++) {
        assert(cl_g_tune(792000 + (uint32_t)i * 100) == CL_G_OK);
        n = cl_n_look(792000 + (uint32_t)i * 100, f, 0);
        assert(n >= 0);
        for (int k = 0; k < n; k++, false_ones++) {
            cl_iot_t x = f[k];
            assert(cl_n_read(792000 + (uint32_t)i * 100, &x, false, &o, message) < CL_N_NAMED);
        }
    }
    printf("  nobody: %d mistaken in 40\n", false_ones);
    assert(false_ones <= 4);
}

int main(void)
{
    test_messages();
    test_air();
    test_inband();
    test_trouble();
    cl_g_close();
    puts("cells iot: ok");
    return 0;
}
