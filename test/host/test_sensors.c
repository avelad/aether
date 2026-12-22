/*
 * The Sensors app's decoders (apps/sensors/src/sn_decode.c) against
 * known answers: real transmissions recorded by the rtl_433 project, with
 * the values rtl_433 reads from them (sensors_vectors.inc, made by
 * generate_sensors_vectors.py). Each vector must give a reading of the
 * expected protocol whose temperature, humidity, pressure, battery and
 * sensor number are rtl_433's.
 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sn_decode.h"

typedef struct {
    bool check_id;
    uint32_t id;
    bool has_temp;
    float temp_c;
    int humidity;
    bool has_kpa;
    float kpa;
    int battery_ok;
} sensors_expect_t;

typedef struct {
    const char *rtl_model;
    const char *model;
    bool fsk;
    const int32_t *runs;
    size_t n;
    const sensors_expect_t *expect; /* every distinct frame rtl_433 read */
    size_t n_expect;
} sensors_vector_t;

#include "sensors_vectors.inc"

#define NV (sizeof VECTORS / sizeof VECTORS[0])

static int failures;

#define CHECK(cond, ...)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

typedef struct {
    const sensors_vector_t *v;
    int readings; /* of the expected protocol */
    int right;    /* ...that agree with rtl_433 */
    char why[160];
} probe_t;

/* rtl_433 rounds Fahrenheit sensors to 0.1 °F; Flipper converts to °C. */
#define TEMP_TOL_C 0.6f
/* Tyre pressures: rtl_433 in PSI or kPa, the TPMS Reader in kPa x 100. */
#define KPA_TOL    1.5f

/* Why `r` is not frame `v`, or NULL when it is. */
static const char *differs(const sn_reading_t *r, const sensors_expect_t *v, char *why, size_t len)
{
    if (v->check_id && (!r->has_id || r->id != v->id)) {
        snprintf(why, len, "id %u, rtl_433 %u", r->id, v->id);
    } else if (v->has_temp && (!r->has_temp || fabsf(r->temp_c - v->temp_c) > TEMP_TOL_C)) {
        snprintf(why, len, "%.2f C, rtl_433 %.2f", (double)r->temp_c, (double)v->temp_c);
    } else if (v->humidity >= 0 && r->humidity != v->humidity) {
        snprintf(why, len, "%u %%, rtl_433 %d", r->humidity, v->humidity);
    } else if (v->has_kpa && (!r->has_pressure || fabsf(r->pressure_bar * 100.0f - v->kpa) > KPA_TOL)) {
        snprintf(why, len, "%.2f kPa, rtl_433 %.2f", (double)(r->pressure_bar * 100.0f), (double)v->kpa);
    } else if (v->battery_ok >= 0 && r->battery_low != SN_NONE_U8 &&
               r->battery_low != (v->battery_ok ? 0 : 1)) {
        snprintf(why, len, "battery low %u, rtl_433 ok %d", r->battery_low, v->battery_ok);
    } else {
        return NULL;
    }
    return why;
}

static void on(const sn_reading_t *r, void *ctx)
{
    probe_t *p = ctx;
    if (strcmp(r->model, p->v->model) != 0) {
        return;
    }
    p->readings++;
    for (size_t i = 0; i < p->v->n_expect; i++) {
        if (!differs(r, &p->v->expect[i], p->why, sizeof p->why)) {
            p->right++;
            return;
        }
    }
}

static void test_vectors(void)
{
    for (size_t i = 0; i < NV; i++) {
        const sensors_vector_t *v = &VECTORS[i];
        probe_t p = {.v = v};
        sn_decode_t *d = sn_decode_new(v->fsk, on, &p);
        CHECK(d != NULL, "%s: out of memory", v->rtl_model);
        if (!d) {
            continue;
        }
        size_t start = 0;
        for (size_t k = 0; k <= v->n; k++) {
            if (k == v->n || v->runs[k] == 0) {
                sn_decode_feed(d, v->runs + start, k - start);
                sn_decode_end(d);
                start = k + 1;
            }
        }
        sn_decode_free(d);
        CHECK(p.right > 0, "%s as %s: %d readings, none right%s%s", v->rtl_model, v->model, p.readings,
              p.why[0] ? ": " : "", p.why);
    }
}

/* An FSK session builds no weather decoders: the stations send OOK. */
static int weather_cb;
static void weather(const sn_reading_t *r, void *ctx)
{
    (void)ctx;
    weather_cb += r->kind == SN_WEATHER;
}

static void test_fsk_session_has_no_weather(void)
{
    for (size_t i = 0; i < NV; i++) {
        const sensors_vector_t *v = &VECTORS[i];
        if (v->fsk || strcmp(v->rtl_model, "Nexus-TH") != 0) {
            continue;
        }
        weather_cb = 0;
        sn_decode_t *d = sn_decode_new(false, weather, NULL);
        sn_decode_feed(d, v->runs, v->n);
        sn_decode_end(d);
        sn_decode_free(d);
        CHECK(weather_cb > 0, "the OOK session reads no station");
        weather_cb = 0;
        d = sn_decode_new(true, weather, NULL);
        sn_decode_feed(d, v->runs, v->n);
        sn_decode_end(d);
        sn_decode_free(d);
        CHECK(weather_cb == 0, "the FSK session read %d stations", weather_cb);
    }
}

/* Splitting a burst's runs anywhere, and splitting one quiet into pieces,
 * gives the same readings: the app feeds records as they come. */
static int count_cb;
static void count(const sn_reading_t *r, void *ctx)
{
    (void)r;
    (void)ctx;
    count_cb++;
}

static void test_pieces(void)
{
    const sensors_vector_t *v = NULL;
    for (size_t i = 0; i < NV && !v; i++) {
        if (strcmp(VECTORS[i].rtl_model, "Nexus-TH") == 0) {
            v = &VECTORS[i];
        }
    }
    CHECK(v != NULL, "no Nexus-TH vector");
    if (!v) {
        return;
    }
    sn_decode_t *d = sn_decode_new(false, count, NULL);
    count_cb = 0;
    sn_decode_feed(d, v->runs, v->n);
    sn_decode_end(d);
    const int whole = count_cb;
    count_cb = 0;
    for (size_t k = 0; k < v->n; k++) {
        if (v->runs[k] < -1) { /* a quiet in two pieces */
            const int32_t a = v->runs[k] / 2, b = v->runs[k] - a;
            sn_decode_feed(d, &a, 1);
            sn_decode_feed(d, &b, 1);
        } else {
            sn_decode_feed(d, &v->runs[k], 1);
        }
    }
    sn_decode_end(d);
    sn_decode_free(d);
    CHECK(whole > 0 && count_cb == whole, "whole %d, in pieces %d", whole, count_cb);
}

int main(void)
{
    test_vectors();
    test_fsk_session_has_no_weather();
    test_pieces();
    printf("sensors: %zu vectors, %d weather and %d tyre protocols, %d failures\n", NV,
           sn_decode_weather_count(), sn_decode_tyre_count(), failures);
    return failures ? 1 : 0;
}
