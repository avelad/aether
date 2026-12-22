/*
 * Sensors — weather stations and tyre pressure sensors around you, on 315,
 * 433.92, 868.3 and 915 MHz (docs/apps/SENSORS.md). An external app: built
 * from apps/sensors/ and loaded from the microSD (docs/apps/EXTERNAL-APPS.md).
 *
 * Each radio of the board listens with os_rf.h's PULSES on the band and
 * modulation the person picks for it, and every burst goes through Flipper's
 * Weather Station protocols and the TPMS Reader's engine (sn_decode.c).
 * Sessions are read from an lv_timer with a zero timeout; decoding a burst
 * of a few thousand runs takes a few milliseconds.
 *
 * Nothing is sent: the app only listens. A burst nothing decodes can be
 * saved as a Flipper RAW .sub to look at elsewhere.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aether/app.h"
#include "aether_font.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "os_appdata.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_metrics.h"
#include "os_rf.h"
#include "os_svc.h"
#include "sn_decode.h"

#include "sensors_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define C_CARD    0x161b22
#define C_BTN     0x26303b
#define C_TEXT    0xe6edf3
#define C_DIM     0x9da7b3
#define C_ACCENT  0x3fb6e8
#define C_DARK    0x04141c
#define C_GOOD    0x31d35a
#define C_WARN    0xffb020
#define C_BAD     0xff7c8a
#define C_STATION 0x3fb6e8
#define C_TYRE    0xffb020

#define OWNER        "sensors"
#define SENSORS_MAX  48
#define PINNED_MAX   16
#define BURSTS_MAX   40     /* the Signals tab: the latest, a ring */
#define KEEP_MAX     6      /* undecoded bursts kept with their runs, to save */
#define KEEP_RUNS    4096
#define HISTORY_MAX  60     /* the detail's graph: a value per transmission */
#define SESSIONS_MAX 3
#define TICK_MS      200
#define ALT_US       (10 * 1000000LL) /* "Alternate" spends this on each value */
#define SAME_TX_US   2000000LL        /* repeats of one transmission */
#define PULSE_GAP_US 25000u           /* keeps a frame's repeats in one burst */
#define RUNS_MAX     4096

/* ------------------------------------------------------------------ bands */

enum { BAND_OFF, BAND_315, BAND_433, BAND_868, BAND_915, BAND_ALT, BAND_COUNT };
enum { MOD_OOK, MOD_FSK, MOD_ALT };

static const uint32_t BAND_HZ[BAND_COUNT] = {0, 315000000, 433920000, 868300000, 915000000, 0};
/* "Alternate": the two bands most sensors in Europe use. */
static const int ALT_BANDS[] = {BAND_433, BAND_868};

/* ------------------------------------------------------------------ state */

typedef struct {
    sn_kind_t kind;
    char model[24];
    uint32_t id;
    bool has_id;
    uint8_t channel;
    bool pinned;
    char name[64];       /* the person's, up to SENSOR_NAME_MAX characters; "" for none */
    bool heard;          /* a pinned sensor may not have been, this time */
    sn_reading_t last;
    uint32_t freq_hz;
    uint8_t fsk;
    int16_t rssi_x2;
    uint32_t frames;     /* transmissions, not the repeats in them */
    int64_t first_us, last_us;
    float min_v, max_v;  /* the main value since the app opened */
    float hist[HISTORY_MAX];
    int hist_count;
} sensor_t;

typedef struct {
    int64_t t_us;
    uint32_t freq_hz;
    int16_t rssi_x2;
    uint8_t fsk;
    uint16_t runs;
    uint16_t decoded;    /* readings in it */
    char what[24];       /* the first reading's protocol */
    uint8_t bits;
    uint64_t data;
    int keep;            /* index into s_keep, or -1 */
    int32_t short_us, long_us; /* the commonest high runs, for the undecoded */
} burst_t;

typedef struct {
    bool used;
    uint32_t freq_hz;
    uint8_t fsk;
    int n;
    int32_t *runs;
} keep_t;

typedef struct {
    os_rf_chip_t chip;
    uint8_t band;
    uint8_t mod;
} pref_t;

typedef struct {
    os_rf_session_t *s;
    int index;
    os_rf_info_t info;
    pref_t *pref;
    sn_decode_t *dec;
    uint8_t fsk;
    uint32_t freq_hz;
    int step;            /* "Alternate": which band and modulation now */
    int64_t step_us;
    os_rf_err_t err;
    /* the burst being read */
    bool in_burst;
    burst_t cur;
    int cur_runs;
} sess_t;

enum { TAB_SENSORS, TAB_SIGNALS, TAB_OPTIONS };

static sensor_t *s_sensors;
static int s_sensor_count;
static burst_t *s_bursts;
static int s_burst_head, s_burst_count;
static uint32_t s_burst_total, s_burst_undecoded;
static keep_t s_keep[KEEP_MAX];
static int s_keep_next;
static int32_t *s_runs;     /* RUNS_MAX, one record */

static pref_t s_prefs[4];   /* by os_rf_chip_t */
static sess_t s_sess[SESSIONS_MAX];
static int s_sess_count;
static int s_radio_count;
static int64_t s_replan_us;
static sess_t *s_feeding;   /* whose burst the decoder callback is in */

static lv_obj_t *s_root;
static lv_timer_t *s_tick;
static bool s_pending;
static bool s_editing; /* the name field has the keyboard */
static bool s_wide;
static int s_tab = TAB_SENSORS;
static int s_detail = -1;
static bool s_dirty;
static int64_t s_last_render_us;
static char s_saved[48];    /* the last .sub written, for the Signals tab */

static lv_obj_t *s_status;
static lv_obj_t *s_row_sub[SENSORS_MAX];

/* -------------------------------------------------------------- settings */

#define SETTINGS_FILE    "settings"
#define SETTINGS_VERSION 1
#define PINNED_FILE      "pinned.txt"
#define SENSOR_NAME_MAX         24

static pref_t *pref_for(os_rf_chip_t chip)
{
    return &s_prefs[(unsigned)chip < 4 ? (unsigned)chip : 0];
}

static void settings_load(void)
{
    for (int i = 0; i < 4; i++) {
        s_prefs[i].chip = (os_rf_chip_t)i;
        s_prefs[i].band = 0xFF; /* not chosen: radios_plan() picks */
        s_prefs[i].mod = MOD_OOK;
    }
    uint8_t b[1 + 8];
    if (os_appdata_read(SETTINGS_FILE, b, sizeof b) == (int)sizeof b && b[0] == SETTINGS_VERSION) {
        for (int i = 0; i < 4; i++) {
            if (b[1 + 2 * i] < BAND_COUNT || b[1 + 2 * i] == 0xFF) {
                s_prefs[i].band = b[1 + 2 * i];
            }
            if (b[2 + 2 * i] <= MOD_ALT) {
                s_prefs[i].mod = b[2 + 2 * i];
            }
        }
    }
}

static void settings_save(void)
{
    uint8_t b[1 + 8] = {SETTINGS_VERSION};
    for (int i = 0; i < 4; i++) {
        b[1 + 2 * i] = s_prefs[i].band;
        b[2 + 2 * i] = s_prefs[i].mod;
    }
    os_appdata_write(SETTINGS_FILE, b, sizeof b);
}

static bool same_sensor(const sensor_t *x, sn_kind_t kind, const char *model, uint32_t id, bool has_id, uint8_t ch)
{
    return x->kind == kind && strcmp(x->model, model) == 0 && x->has_id == has_id && (!has_id || x->id == id) &&
           x->channel == ch;
}

static sensor_t *sensor_add(sn_kind_t kind, const char *model, uint32_t id, bool has_id, uint8_t ch)
{
    if (s_sensor_count >= SENSORS_MAX) {
        return NULL;
    }
    sensor_t *x = &s_sensors[s_sensor_count++];
    memset(x, 0, sizeof *x);
    x->kind = kind;
    snprintf(x->model, sizeof x->model, "%s", model);
    x->id = id;
    x->has_id = has_id;
    x->channel = ch;
    return x;
}

/* One line a sensor: "W|T model|id|has_id|channel|name", the name maybe empty
 * (and absent in a file from before names). */
static void pinned_load(void)
{
    char path[160];
    if (os_appdata_path(PINNED_FILE, path, sizeof path) < 0) {
        return;
    }
    FILE *fp = fopen(path, "r");
    if (!fp) {
        return;
    }
    char line[192];
    while (fgets(line, sizeof line, fp)) {
        for (char *p = line; *p; p++) {
            if (*p == '\r' || *p == '\n') {
                *p = '\0';
                break;
            }
        }
        char *f[6] = {line};
        int n = 1;
        for (char *p = line; *p && n < 6; p++) {
            if (*p == '|') {
                *p = '\0';
                f[n++] = p + 1;
            }
        }
        if (n < 5 || (f[0][0] != 'W' && f[0][0] != 'T')) {
            continue;
        }
        sensor_t *x = sensor_add(f[0][0] == 'T' ? SN_TYRE : SN_WEATHER, f[1], (uint32_t)strtoul(f[2], NULL, 10),
                                 f[3][0] == '1', (uint8_t)strtoul(f[4], NULL, 10));
        if (x) {
            x->pinned = true;
            if (n == 6) {
                snprintf(x->name, sizeof x->name, "%s", f[5]);
            }
        }
    }
    fclose(fp);
}

static void pinned_save(void)
{
    char path[160];
    if (os_appdata_path(PINNED_FILE, path, sizeof path) < 0) {
        return;
    }
    FILE *fp = fopen(path, "w");
    if (!fp) {
        return;
    }
    for (int i = 0; i < s_sensor_count; i++) {
        const sensor_t *x = &s_sensors[i];
        if (x->pinned) {
            fprintf(fp, "%c|%s|%lu|%d|%u|%s\n", x->kind == SN_TYRE ? 'T' : 'W', x->model, (unsigned long)x->id,
                    x->has_id ? 1 : 0, x->channel, x->name);
        }
    }
    fclose(fp);
}

static int pinned_count(void)
{
    int n = 0;
    for (int i = 0; i < s_sensor_count; i++) {
        n += s_sensors[i].pinned;
    }
    return n;
}

/* -------------------------------------------------------------- formatting */

static char dec_mark(void)
{
    return os_i18n_lang() == OS_LANG_EN ? '.' : ',';
}

/* v with `dec` decimals, the language's decimal mark, a real minus sign. */
static void fmt_num(double v, int dec, char *out, size_t cap)
{
    /* Readings are a few digits; the bounds keep the text inside out. */
    dec = LV_CLAMP(0, dec, 2);
    const int scale = (const int[]){1, 10, 100}[dec];
    const bool neg = v < 0;
    double m = (neg ? -v : v) * scale + 0.5;
    m = m > 9999999.0 ? 9999999.0 : m;
    const int x = (int)m;
    const int whole = x / scale;
    const int frac = x % scale;
    if (dec == 0) {
        snprintf(out, cap, "%s%d", neg && x ? "−" : "", whole);
    } else {
        snprintf(out, cap, "%s%d%c%0*d", neg && x ? "−" : "", whole, dec_mark(), dec, frac);
    }
}

static void fmt_freq(uint32_t hz, char *out, size_t cap)
{
    const uint32_t khz = (hz + 500) / 1000;
    if (khz % 1000 == 0) {
        snprintf(out, cap, "%lu", (unsigned long)(khz / 1000));
    } else if (khz % 100 == 0) {
        snprintf(out, cap, "%lu%c%lu", (unsigned long)(khz / 1000), dec_mark(), (unsigned long)(khz % 1000 / 100));
    } else {
        snprintf(out, cap, "%lu%c%02lu", (unsigned long)(khz / 1000), dec_mark(),
                 (unsigned long)(khz % 1000 / 10));
    }
}

static void fmt_ago(int64_t us, char *out, size_t cap)
{
    const int64_t s = (esp_timer_get_time() - us) / 1000000;
    if (s < 60) {
        snprintf(out, cap, T(T_AGO_S), (int)s);
    } else if (s < 3600) {
        snprintf(out, cap, T(T_AGO_M), (int)(s / 60));
    } else {
        snprintf(out, cap, T(T_AGO_H), (int)(s / 3600));
    }
}

static void fmt_rssi(int16_t x2, char *out, size_t cap)
{
    char n[16];
    fmt_num(x2 / 2.0, 0, n, sizeof n);
    snprintf(out, cap, "%s dBm", n);
}

static void fmt_temp(float c, char *out, size_t cap)
{
    char n[16];
    fmt_num(c, 1, n, sizeof n);
    snprintf(out, cap, "%s °C", n);
}

static void fmt_bar(float bar, char *out, size_t cap)
{
    char n[16];
    fmt_num(bar, 2, n, sizeof n);
    snprintf(out, cap, "%s bar", n);
}

static void fmt_id(const sensor_t *x, char *out, size_t cap)
{
    if (!x->has_id) {
        snprintf(out, cap, "%s", T(T_NO_ID));
    } else if (x->kind == SN_TYRE) {
        snprintf(out, cap, "id %08lX", (unsigned long)x->id);
    } else {
        snprintf(out, cap, "id 0x%02lX", (unsigned long)x->id);
    }
}

/* The value the list and the graph follow: a station's temperature, a
 * tyre's pressure. */
static bool main_value(const sensor_t *x, float *v)
{
    if (x->kind == SN_TYRE && x->last.has_pressure) {
        *v = x->last.pressure_bar;
        return true;
    }
    if (x->last.has_temp) {
        *v = x->last.temp_c;
        return true;
    }
    return false;
}

/* ------------------------------------------------------------------ radio */

static void sess_close(sess_t *x)
{
    if (x->s) {
        os_rf_close(x->s);
        if (x->info.os_chip >= 0) {
            os_chip_release((os_chip_t)x->info.os_chip, OWNER);
        }
        x->s = NULL;
    }
    if (x->dec) {
        sn_decode_free(x->dec);
        x->dec = NULL;
    }
    x->in_burst = false;
}

static bool radio_has_band(const os_rf_info_t *info, uint32_t hz)
{
    for (int i = 0; i < info->band_count && i < OS_RF_BANDS_MAX; i++) {
        if (hz >= info->bands[i].lo_hz && hz <= info->bands[i].hi_hz) {
            return true;
        }
    }
    return false;
}

static bool radio_has_mod(const os_rf_info_t *info, int mod)
{
    return (info->pulse_mods & (1u << (mod == MOD_FSK ? OS_RF_PULSE_FSK : OS_RF_PULSE_OOK))) != 0;
}

/* The band and modulation for this step of "Alternate". */
static void step_values(const sess_t *x, uint32_t *hz, uint8_t *fsk)
{
    const int nb = x->pref->band == BAND_ALT ? 2 : 1;
    const bool both = x->pref->mod == MOD_ALT && radio_has_mod(&x->info, MOD_FSK) && radio_has_mod(&x->info, MOD_OOK);
    const int band = x->pref->band == BAND_ALT ? ALT_BANDS[x->step % nb] : x->pref->band;
    *hz = BAND_HZ[band];
    if (both) {
        *fsk = (uint8_t)((x->step / nb) % 2);
    } else {
        *fsk = x->pref->mod == MOD_FSK && radio_has_mod(&x->info, MOD_FSK);
    }
}

static bool alternates(const sess_t *x)
{
    return x->pref->band == BAND_ALT ||
           (x->pref->mod == MOD_ALT && radio_has_mod(&x->info, MOD_FSK) && radio_has_mod(&x->info, MOD_OOK));
}

static void on_reading(const sn_reading_t *r, void *ctx);

static void sess_open(sess_t *x)
{
    uint32_t hz;
    uint8_t fsk;
    step_values(x, &hz, &fsk);
    os_rf_cfg_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.size = sizeof cfg;
    cfg.mode = OS_RF_PULSES;
    cfg.freq_hz = hz;
    cfg.pulse_mod = fsk ? OS_RF_PULSE_FSK : OS_RF_PULSE_OOK;
    cfg.pulse_gap_us = PULSE_GAP_US;
    /* Tyre sensors' FSK swings 20-50 kHz; 0 takes the widest filter. */
    cfg.deviation_hz = fsk ? 40000 : 0;
    /* The LR2021's slicer chatters for 16-150 us inside a strong signal's
     * gaps (docs/RADIO.md §6): joined into the run before, as Flipper's
     * receiver does with its own. */
    cfg.pulse_min_us = x->info.chip == OS_RF_CHIP_LR2021 ? 100 : 0;
    x->fsk = fsk;
    x->freq_hz = hz;
    x->dec = sn_decode_new(fsk, on_reading, NULL);
    x->err = x->dec ? os_rf_open(x->index, &cfg, &x->s) : OS_RF_E_NO_MEMORY;
    if (x->err == OS_RF_OK) {
        if (x->info.os_chip >= 0) {
            os_chip_claim((os_chip_t)x->info.os_chip, OWNER, false);
        }
    } else {
        x->s = NULL;
        if (x->dec) {
            sn_decode_free(x->dec);
            x->dec = NULL;
        }
    }
    x->step_us = esp_timer_get_time();
}

static void radios_stop(void)
{
    for (int i = 0; i < s_sess_count; i++) {
        sess_close(&s_sess[i]);
    }
    s_sess_count = 0;
}

/* A radio nobody has chosen for: the first listens on "Alternate" (the
 * CC1101 on 433.92, where most stations are), the others stay off, since
 * the LoRa chip pauses Meshtastic while it listens. */
static uint8_t default_band(const os_rf_info_t *info, bool first)
{
    if (!first) {
        return BAND_OFF;
    }
    return info->chip == OS_RF_CHIP_CC1101 ? BAND_433 : BAND_ALT;
}

/* The radios that can do PULSES, the keyboard's first: one session each,
 * on the band its options say. */
static void radios_plan(void)
{
    radios_stop();
    s_radio_count = os_rf_count();
    int order[SESSIONS_MAX];
    int n = 0;
    os_rf_info_t info;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < s_radio_count && n < SESSIONS_MAX; i++) {
            memset(&info, 0, sizeof info);
            info.size = sizeof info;
            if (!os_rf_info(i, &info) || !(info.modes & OS_RF_PULSES)) {
                continue;
            }
            if ((pass == 0) == (info.chip == OS_RF_CHIP_CC1101)) {
                order[n++] = i;
            }
        }
    }
    for (int k = 0; k < n; k++) {
        sess_t *x = &s_sess[s_sess_count++];
        memset(x, 0, sizeof *x);
        x->index = order[k];
        x->info.size = sizeof x->info;
        os_rf_info(order[k], &x->info);
        x->pref = pref_for(x->info.chip);
        if (x->pref->band == 0xFF) {
            x->pref->band = default_band(&x->info, k == 0);
        }
        if (x->pref->band != BAND_OFF && x->pref->band != BAND_ALT &&
            !radio_has_band(&x->info, BAND_HZ[x->pref->band])) {
            x->pref->band = BAND_433;
        }
        if (x->pref->band != BAND_OFF) {
            sess_open(x);
        }
    }
}

/* A burst's two pulse lengths, to describe one nothing decoded: the first
 * high run, and the first that is not within a quarter of it. */
static void burst_shape(const int32_t *runs, int n, int32_t *short_us, int32_t *long_us)
{
    int32_t a = 0;
    int32_t b = 0;
    for (int i = 0; i < n && !b; i++) {
        const int32_t v = runs[i];
        if (v <= 0) {
            continue;
        }
        if (!a) {
            a = v;
        } else if (v < a * 3 / 4 || v > a * 5 / 4) {
            b = v;
        }
    }
    if (b && b < a) {
        const int32_t t = a;
        a = b;
        b = t;
    }
    *short_us = a;
    *long_us = b;
}

static void burst_keep(sess_t *x, const int32_t *runs, int n)
{
    if (x->cur.keep < 0) {
        keep_t *k = &s_keep[s_keep_next];
        if (!k->runs) {
            k->runs = malloc(KEEP_RUNS * sizeof(int32_t));
        }
        if (!k->runs) {
            return;
        }
        /* The burst in the ring that pointed at this slot no longer can. */
        for (int i = 0; i < s_burst_count; i++) {
            if (s_bursts[i].keep == s_keep_next) {
                s_bursts[i].keep = -1;
            }
        }
        k->used = true;
        k->freq_hz = x->freq_hz;
        k->fsk = x->fsk;
        k->n = 0;
        x->cur.keep = s_keep_next;
        s_keep_next = (s_keep_next + 1) % KEEP_MAX;
    }
    keep_t *k = &s_keep[x->cur.keep];
    for (int i = 0; i < n && k->n < KEEP_RUNS; i++) {
        k->runs[k->n++] = runs[i];
    }
}

static void burst_done(sess_t *x)
{
    sn_decode_end(x->dec); /* readings of the burst's last frame arrive here */
    x->in_burst = false;
    burst_t *b = &x->cur;
    b->runs = (uint16_t)(x->cur_runs > 0xFFFF ? 0xFFFF : x->cur_runs);
    if (!b->decoded && b->keep < 0) {
        return; /* too short to keep or show: noise */
    }
    if (!b->decoded) {
        s_burst_undecoded++;
    }
    s_burst_total++;
    s_bursts[s_burst_head] = *b;
    s_burst_head = (s_burst_head + 1) % BURSTS_MAX;
    if (s_burst_count < BURSTS_MAX) {
        s_burst_count++;
    }
    s_dirty = s_dirty || s_tab == TAB_SIGNALS;
}

static void on_reading(const sn_reading_t *r, void *ctx)
{
    (void)ctx;
    sess_t *x = s_feeding;
    if (!x) {
        return;
    }
    burst_t *b = &x->cur;
    if (!b->decoded) {
        snprintf(b->what, sizeof b->what, "%s", r->model);
        b->bits = r->bits;
        b->data = r->data;
    }
    b->decoded++;

    sensor_t *s = NULL;
    for (int i = 0; i < s_sensor_count && !s; i++) {
        if (same_sensor(&s_sensors[i], r->kind, r->model, r->id, r->has_id, r->channel)) {
            s = &s_sensors[i];
        }
    }
    const bool created = !s;
    if (!s) {
        s = sensor_add(r->kind, r->model, r->id, r->has_id, r->channel);
        if (!s) {
            return;
        }
    }
    /* A transmission repeats its frame several times: one, not several. */
    const int64_t now = b->t_us ? b->t_us : esp_timer_get_time();
    const bool again = s->frames && now - s->last_us < SAME_TX_US;
    if (!again) {
        s->frames++;
        if (!s->first_us) {
            s->first_us = now;
        }
    }
    if (!again || b->rssi_x2 > s->rssi_x2) {
        s->rssi_x2 = b->rssi_x2;
    }
    s->last_us = now;
    s->last = *r;
    s->last.model = NULL; /* the decoder's; the sensor keeps its own copy */
    s->heard = true;
    s->freq_hz = x->freq_hz;
    s->fsk = x->fsk;
    float v;
    if (!again && main_value(s, &v)) {
        if (s->hist_count == 0) {
            s->min_v = s->max_v = v;
        }
        s->min_v = v < s->min_v ? v : s->min_v;
        s->max_v = v > s->max_v ? v : s->max_v;
        if (s->hist_count == HISTORY_MAX) {
            memmove(s->hist, s->hist + 1, (HISTORY_MAX - 1) * sizeof s->hist[0]);
            s->hist_count--;
        }
        s->hist[s->hist_count++] = v;
    }
    s_dirty = s_dirty || created || s_tab == TAB_SENSORS || s_detail == (int)(s - s_sensors);
}

static void take_pulses(sess_t *x, const os_rf_rec_t *rec, const int32_t *runs, int n)
{
    if (!x->in_burst) {
        x->in_burst = true;
        memset(&x->cur, 0, sizeof x->cur);
        x->cur.keep = -1;
        x->cur.t_us = rec->t_us;
        x->cur.freq_hz = x->freq_hz;
        x->cur.fsk = x->fsk;
        x->cur_runs = 0;
    }
    if (rec->rssi_x2 != INT16_MIN && (x->cur.rssi_x2 == 0 || rec->rssi_x2 > x->cur.rssi_x2)) {
        x->cur.rssi_x2 = rec->rssi_x2;
    }
    s_feeding = x;
    sn_decode_feed(x->dec, runs, (size_t)n);
    x->cur_runs += n;
    if (!rec->pulse_more) {
        sn_decode_end(x->dec);
    }
    s_feeding = NULL;
    /* Undecoded so far and long enough to be a signal: kept, to save. */
    if (!x->cur.decoded && x->cur_runs >= 24) {
        burst_keep(x, runs, n);
        if (x->cur.keep >= 0) {
            burst_shape(s_keep[x->cur.keep].runs, s_keep[x->cur.keep].n, &x->cur.short_us, &x->cur.long_us);
        }
    }
    if (!rec->pulse_more) {
        s_feeding = x;
        burst_done(x);
        s_feeding = NULL;
    }
}

static void radio_tick(void)
{
    const int64_t now = esp_timer_get_time();
    bool stopped = false;
    for (int i = 0; i < s_sess_count; i++) {
        sess_t *x = &s_sess[i];
        for (int n = 0; x->s && n < 16; n++) {
            os_rf_rec_t rec;
            memset(&rec, 0, sizeof rec);
            rec.size = sizeof rec;
            if (!os_rf_read(x->s, &rec, s_runs, RUNS_MAX * sizeof(int32_t), 0)) {
                break;
            }
            if (rec.type == OS_RF_REC_PULSES) {
                const size_t bytes = rec.bytes < RUNS_MAX * sizeof(int32_t) ? rec.bytes : RUNS_MAX * sizeof(int32_t);
                take_pulses(x, &rec, s_runs, (int)(bytes / sizeof(int32_t)));
            } else if (rec.type == OS_RF_REC_STOPPED) {
                sess_close(x);
                x->err = (os_rf_err_t)rec.status;
                stopped = true;
            }
        }
        /* "Alternate": the next band or modulation, between bursts. */
        if (x->s && alternates(x) && !x->in_burst && now - x->step_us > ALT_US) {
            uint32_t hz;
            uint8_t fsk;
            const uint8_t was_fsk = x->fsk;
            x->step++;
            step_values(x, &hz, &fsk);
            if (fsk != was_fsk) {
                sess_close(x);
                sess_open(x);
            } else if (os_rf_tune(x->s, hz) == OS_RF_OK) {
                x->freq_hz = hz;
                x->step_us = now;
                sn_decode_end(x->dec);
            }
            s_dirty = s_dirty || s_tab != TAB_SENSORS || s_detail < 0;
        }
    }
    if (stopped && !s_replan_us) {
        s_replan_us = now + 2000000;
    }
    if (os_rf_count() != s_radio_count && !s_replan_us) {
        s_replan_us = now + 1000000; /* the keyboard came or went */
    }
    if (s_replan_us && now > s_replan_us) {
        s_replan_us = 0;
        radios_plan();
        s_dirty = true;
    }
}

/* ------------------------------------------------------------------- .sub */

/* Flipper's RAW format, so the burst opens in Flipper's tools and in this
 * firmware's Sub-GHz app. */
static bool save_sub(int keep, char *name, size_t cap)
{
    if (keep < 0 || keep >= KEEP_MAX || !s_keep[keep].used || !s_keep[keep].runs) {
        return false;
    }
    const keep_t *k = &s_keep[keep];
    /* FAT has no ':' in names: the band and the seconds since boot. */
    snprintf(name, cap, "burst_%lu_%lld.sub", (unsigned long)(k->freq_hz / 1000),
             (long long)(esp_timer_get_time() / 1000000));
    char path[224];
    if (os_appdata_path(name, path, sizeof path) < 0) {
        return false;
    }
    FILE *fp = fopen(path, "w");
    if (!fp) {
        return false;
    }
    fprintf(fp, "Filetype: Flipper SubGhz RAW File\nVersion: 1\nFrequency: %lu\nPreset: %s\nProtocol: RAW\n",
            (unsigned long)k->freq_hz, k->fsk ? "FuriHalSubGhzPreset2FSKDev476Async" : "FuriHalSubGhzPresetOok650Async");
    for (int i = 0; i < k->n; i += 512) {
        fputs("RAW_Data:", fp);
        const int end = k->n < i + 512 ? k->n : i + 512;
        for (int j = i; j < end; j++) {
            fprintf(fp, j + 1 < end ? " %ld" : " %ld\n", (long)k->runs[j]);
        }
    }
    const bool ok = fclose(fp) == 0;
    return ok;
}

/* ------------------------------------------------------------------ widgets */

static lv_obj_t *box(lv_obj_t *parent, uint32_t bg, int radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, radius, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(o, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(o, false);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_label_set_text(l, s);
    return l;
}

static lv_obj_t *wrap_text(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = text(parent, s, font, colour);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

/* A transparent container that lays its children out and takes no touches. */
static lv_obj_t *flex(lv_obj_t *parent, lv_flex_flow_t flow, int gap)
{
    lv_obj_t *o = box(parent, 0, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(o, false);
    lv_obj_set_width(o, lv_pct(100));
    lv_obj_set_height(o, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, gap, LV_PART_MAIN);
    lv_obj_set_style_pad_column(o, gap, LV_PART_MAIN);
    return o;
}

static lv_obj_t *card(lv_obj_t *parent)
{
    lv_obj_t *c = box(parent, C_CARD, 16);
    lv_obj_set_clickable(c, false);
    lv_obj_set_width(c, lv_pct(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(c, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    return c;
}

static void group(lv_obj_t *parent, const char *s)
{
    lv_obj_t *l = text(parent, s, &aether_font_20, C_DIM);
    lv_obj_set_style_pad_top(l, 8, LV_PART_MAIN);
}

typedef enum { A_TAB, A_SENSOR, A_BAND, A_MOD, A_PIN, A_SAVE } action_t;

/* An action, its value and the radio it is for. */
#define ACT(a, v, r) ((void *)(uintptr_t)(((uintptr_t)(a) << 24) | ((uintptr_t)(r) << 16) | (uintptr_t)(v)))

static void act_cb(lv_event_t *e);

static lv_obj_t *chip_r(lv_obj_t *parent, const char *label, action_t a, int v, int radio, bool active)
{
    lv_obj_t *c = lv_button_create(parent);
    lv_obj_set_style_bg_color(c, lv_color_hex(active ? C_ACCENT : C_BTN), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(c, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_set_style_min_height(c, OS_CHIP_H, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(c, 24, LV_PART_MAIN);
    lv_obj_set_ext_click_area(c, OS_CHIP_EXT);
    lv_obj_add_event_cb(c, act_cb, LV_EVENT_CLICKED, ACT(a, v, radio));
    lv_obj_center(text(c, label, &aether_font_26, active ? C_DARK : C_TEXT));
    return c;
}

static lv_obj_t *chip(lv_obj_t *parent, const char *label, action_t a, int v, bool active)
{
    return chip_r(parent, label, a, v, 0, active);
}

static lv_obj_t *chips(lv_obj_t *parent)
{
    lv_obj_t *r = flex(parent, LV_FLEX_FLOW_ROW_WRAP, OS_CHIP_GAP);
    lv_obj_set_style_pad_ver(r, OS_CHIP_EXT, LV_PART_MAIN);
    return r;
}

/* A label and its value, side by side. */
static void pair(lv_obj_t *parent, const char *k, const char *v, uint32_t colour)
{
    lv_obj_t *r = flex(parent, LV_FLEX_FLOW_ROW, 16);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text(r, k, &aether_font_20, C_DIM);
    lv_obj_t *l = text(r, v, &aether_font_26, colour);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_flex_grow(l, 1);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
}

static lv_obj_t *scroller(lv_obj_t *parent)
{
    lv_obj_t *o = flex(parent, LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    lv_obj_set_clickable(o, true);
    lv_obj_set_scrollable(o, true);
    lv_obj_set_scroll_dir(o, LV_DIR_VER);
    lv_obj_set_flex_grow(o, 1);
    lv_obj_set_height(o, lv_pct(100));
    return o;
}

/* --------------------------------------------------------------- the texts */

static void sensor_title(const sensor_t *x, char *out, size_t cap)
{
    const char *kind = T(x->kind == SN_TYRE ? T_TYRE : T_STATION);
    if (x->channel != SN_NONE_U8) {
        snprintf(out, cap, T(T_TITLE_CH), kind, x->model, x->channel);
    } else {
        snprintf(out, cap, "%s · %s", kind, x->model);
    }
}

/* What the person called it, or what it is. */
static void display_title(const sensor_t *x, char *out, size_t cap)
{
    if (x->name[0]) {
        snprintf(out, cap, "%s", x->name);
    } else {
        sensor_title(x, out, cap);
    }
}

static void row_sub_text(const sensor_t *x, char *out, size_t cap)
{
    char id[24];
    fmt_id(x, id, sizeof id);
    if (!x->heard) {
        snprintf(out, cap, "%s · %s", id, T(T_NOT_HEARD));
        return;
    }
    char f[16];
    char ago[24];
    fmt_freq(x->freq_hz, f, sizeof f);
    fmt_ago(x->last_us, ago, sizeof ago);
    snprintf(out, cap, "%s · %s · %s", id, f, ago);
}

static void radio_line(const sess_t *x, char *out, size_t cap)
{
    if (!x->s) {
        snprintf(out, cap, "%s · %s", x->info.name, T(x->pref->band == BAND_OFF ? T_OFF : T_NOT_LISTENING));
        return;
    }
    char f[16];
    if (x->pref->band == BAND_ALT) {
        char a[16];
        char b[16];
        fmt_freq(BAND_HZ[ALT_BANDS[0]], a, sizeof a);
        fmt_freq(BAND_HZ[ALT_BANDS[1]], b, sizeof b);
        snprintf(f, sizeof f, "%s", "");
        snprintf(out, cap, T(T_ALTERNATING), x->info.name, a, b);
        return;
    }
    fmt_freq(x->freq_hz, f, sizeof f);
    snprintf(out, cap, "%s %s %s%s", x->info.name, f, x->fsk ? "FSK" : "OOK",
             x->pref->mod == MOD_ALT && radio_has_mod(&x->info, MOD_FSK) ? T(T_MOD_TURNS) : "");
}

static void status_text(char *out, size_t cap)
{
    size_t o = 0;
    bool any = false;
    out[0] = '\0';
    for (int i = 0; i < s_sess_count && o < cap; i++) {
        const sess_t *x = &s_sess[i];
        if (!x->s) {
            continue;
        }
        char l[96];
        radio_line(x, l, sizeof l);
        o += (size_t)snprintf(out + o, cap - o, "%s%s", any ? " · " : "", l);
        any = true;
    }
    if (!any) {
        snprintf(out, cap, "%s", T(s_sess_count ? T_ALL_OFF : T_NO_RADIO));
        return;
    }
    int n = 0;
    for (int i = 0; i < s_sensor_count; i++) {
        n += s_sensors[i].heard;
    }
    if (o < cap && n) {
        o += (size_t)snprintf(out + o, cap - o, " · ");
        if (o < cap) {
            snprintf(out + o, cap - o, n == 1 ? T(T_STATUS_ONE) : T(T_STATUS_N), n);
        }
    }
}

/* ----------------------------------------------------------------- screens */

static void row_values(lv_obj_t *right, const sensor_t *x)
{
    char a[24] = "";
    char b[24] = "";
    uint32_t bc = C_DIM;
    if (!x->heard) {
        snprintf(a, sizeof a, "–");
    } else if (x->kind == SN_TYRE) {
        if (x->last.has_pressure) {
            fmt_bar(x->last.pressure_bar, a, sizeof a);
        }
        if (x->last.has_temp) {
            fmt_temp(x->last.temp_c, b, sizeof b);
        }
    } else {
        if (x->last.has_temp) {
            fmt_temp(x->last.temp_c, a, sizeof a);
        }
        if (x->last.humidity != SN_NONE_U8) {
            snprintf(b, sizeof b, "%u %%", x->last.humidity);
        }
    }
    if (x->heard && x->last.battery_low == 1) {
        snprintf(b, sizeof b, "%s", T(T_BATTERY_LOW));
        bc = C_WARN;
    }
    if (a[0]) {
        text(right, a, &aether_font_26, C_TEXT);
    }
    if (b[0]) {
        text(right, b, &aether_font_20, bc);
    }
}

static void build_sensors(lv_obj_t *page)
{
    lv_obj_t *list = scroller(page);
    memset(s_row_sub, 0, sizeof s_row_sub);
    if (s_sensor_count == 0) {
        lv_obj_t *c = card(list);
        char s[96] = "";
        for (int i = 0; i < s_sess_count; i++) {
            if (s_sess[i].s) {
                char f[16];
                fmt_freq(s_sess[i].freq_hz, f, sizeof f);
                snprintf(s, sizeof s, T(T_LISTENING), f);
                break;
            }
        }
        text(c, s[0] ? s : T(T_NOTHING_ON), &aether_font_26, C_TEXT);
        wrap_text(c, T(T_LISTENING_SUB), &aether_font_20, C_DIM);
        return;
    }
    /* Pinned first, then in the order they were first heard: a list sorted
     * by signal would move under the finger. */
    for (int pass = 0; pass < 2; pass++) {
        for (int idx = 0; idx < s_sensor_count; idx++) {
            const sensor_t *x = &s_sensors[idx];
            if (x->pinned != (pass == 0)) {
                continue;
            }
            lv_obj_t *row = lv_button_create(list);
            lv_obj_set_style_bg_color(row, lv_color_hex(C_CARD), LV_PART_MAIN);
            lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
            lv_obj_set_style_radius(row, 16, LV_PART_MAIN);
            lv_obj_set_width(row, lv_pct(100));
            lv_obj_set_height(row, LV_SIZE_CONTENT);
            lv_obj_set_style_min_height(row, OS_ROW_MIN, LV_PART_MAIN);
            lv_obj_set_style_pad_left(row, 0, LV_PART_MAIN);
            lv_obj_set_style_pad_right(row, 24, LV_PART_MAIN);
            lv_obj_set_style_pad_ver(row, 16, LV_PART_MAIN);
            lv_obj_set_style_pad_column(row, 20, LV_PART_MAIN);
            lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_add_event_cb(row, act_cb, LV_EVENT_CLICKED, ACT(A_SENSOR, idx, 0));

            lv_obj_t *bar = box(row, x->kind == SN_TYRE ? C_TYRE : C_STATION, 4);
            lv_obj_set_clickable(bar, false);
            lv_obj_set_size(bar, 8, 64);

            lv_obj_t *mid = flex(row, LV_FLEX_FLOW_COLUMN, 4);
            lv_obj_set_width(mid, LV_SIZE_CONTENT);
            lv_obj_set_flex_grow(mid, 1);
            char s[96];
            display_title(x, s, sizeof s);
            lv_obj_t *t = text(mid, s, &aether_font_26, C_TEXT);
            lv_obj_set_width(t, lv_pct(100));
            lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
            row_sub_text(x, s, sizeof s);
            s_row_sub[idx] = text(mid, s, &aether_font_20, C_DIM);
            lv_obj_set_width(s_row_sub[idx], lv_pct(100));
            lv_label_set_long_mode(s_row_sub[idx], LV_LABEL_LONG_WRAP);

            lv_obj_t *right = flex(row, LV_FLEX_FLOW_COLUMN, 4);
            lv_obj_set_width(right, LV_SIZE_CONTENT);
            lv_obj_set_flex_align(right, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
            row_values(right, x);
        }
    }
}

static void build_signals(lv_obj_t *page)
{
    lv_obj_t *list = scroller(page);
    if (s_burst_count == 0) {
        lv_obj_t *c = card(list);
        text(c, T(T_NO_BURSTS), &aether_font_26, C_TEXT);
        wrap_text(c, T(T_SIGNALS_SUB), &aether_font_20, C_DIM);
        return;
    }
    char line[160];
    snprintf(line, sizeof line, T(T_BURSTS), (unsigned long)s_burst_total, (unsigned long)s_burst_undecoded);
    text(list, line, &aether_font_20, C_DIM);
    if (s_saved[0]) {
        snprintf(line, sizeof line, T(T_SAVED), s_saved);
        wrap_text(list, line, &aether_font_20, C_GOOD);
    }
    for (int k = 0; k < s_burst_count; k++) {
        const int at = (s_burst_head - 1 - k + BURSTS_MAX) % BURSTS_MAX;
        const burst_t *b = &s_bursts[at];
        lv_obj_t *c = card(list);
        lv_obj_set_style_pad_all(c, 16, LV_PART_MAIN);
        char rssi[24];
        char ago[24];
        char f[16];
        fmt_rssi(b->rssi_x2, rssi, sizeof rssi);
        fmt_ago(b->t_us, ago, sizeof ago);
        fmt_freq(b->freq_hz, f, sizeof f);
        if (b->decoded) {
            snprintf(line, sizeof line, T(T_BURST_BITS), b->what, b->bits);
            text(c, line, &aether_font_26, C_TEXT);
            const int nibbles = b->bits >= 64 ? 16 : (b->bits + 3) / 4;
            snprintf(line, sizeof line, "%0*llX · %s · %s %s · %s", nibbles > 0 ? nibbles : 1,
                     (unsigned long long)b->data, rssi, f, b->fsk ? "FSK" : "OOK", ago);
            wrap_text(c, line, &aether_font_20, C_DIM);
        } else {
            snprintf(line, sizeof line, T(T_UNDECODED), b->runs);
            text(c, line, &aether_font_26, C_TEXT);
            snprintf(line, sizeof line, "%ld / %ld µs · %s · %s %s · %s", (long)b->short_us, (long)b->long_us, rssi,
                     f, b->fsk ? "FSK" : "OOK", ago);
            wrap_text(c, line, &aether_font_20, C_DIM);
            if (b->keep >= 0) {
                lv_obj_t *r = chips(c);
                chip(r, T(T_SAVE_SUB), A_SAVE, at, false);
            }
        }
    }
}

static const char *mod_label(int mod)
{
    if (mod == MOD_ALT) {
        return T(T_ALTERNATE);
    }
    return mod == MOD_FSK ? "FSK" : "OOK";
}

static void build_options(lv_obj_t *page)
{
    lv_obj_t *list = scroller(page);
    if (s_sess_count == 0) {
        lv_obj_t *c = card(list);
        text(c, T(T_NO_RADIO), &aether_font_26, C_TEXT);
        return;
    }
    bool any_alt = false;
    bool any_mesh = false;
    for (int i = 0; i < s_sess_count; i++) {
        sess_t *x = &s_sess[i];
        lv_obj_t *c = card(list);
        char s[64];
        if (x->info.on_accessory) {
            snprintf(s, sizeof s, T(T_ON_KEYBOARD), x->info.name);
        } else {
            snprintf(s, sizeof s, "%s", x->info.name);
        }
        text(c, s, &aether_font_26, C_TEXT);
        group(c, T(T_BAND));
        lv_obj_t *r = chips(c);
        /* Off only for a radio the board can do without: one of several. */
        if (s_sess_count > 1 || x->pref->band == BAND_OFF) {
            chip_r(r, T(T_OFF), A_BAND, BAND_OFF, i, x->pref->band == BAND_OFF);
        }
        for (int b = BAND_315; b <= BAND_915; b++) {
            if (radio_has_band(&x->info, BAND_HZ[b])) {
                char f[16];
                fmt_freq(BAND_HZ[b], f, sizeof f);
                chip_r(r, f, A_BAND, b, i, x->pref->band == b);
            }
        }
        chip_r(r, T(T_ALTERNATE), A_BAND, BAND_ALT, i, x->pref->band == BAND_ALT);
        /* Only what this radio takes: the LR2021 and the SX1262 have no
         * FSK level output (docs/RADIO.md §6). */
        const bool ook = radio_has_mod(&x->info, MOD_OOK);
        const bool fsk = radio_has_mod(&x->info, MOD_FSK);
        if (ook && fsk) {
            group(c, T(T_MODULATION));
            r = chips(c);
            for (int m = MOD_OOK; m <= MOD_ALT; m++) {
                chip_r(r, mod_label(m), A_MOD, m, i, x->pref->mod == m);
            }
            wrap_text(c, T(T_MOD_HELP), &aether_font_20, C_DIM);
        } else {
            snprintf(s, sizeof s, T(T_ONLY_OOK), x->info.name);
            wrap_text(c, s, &aether_font_20, C_DIM);
        }
        if (x->info.pauses_mesh && x->pref->band != BAND_OFF) {
            wrap_text(c, T(T_PAUSES_MESH), &aether_font_20, C_WARN);
            any_mesh = true;
        }
        if (x->s == NULL && x->pref->band != BAND_OFF) {
            wrap_text(c, T(T_NOT_LISTENING), &aether_font_20, C_BAD);
        }
        any_alt = any_alt || alternates(x);
    }
    (void)any_mesh;
    if (any_alt) {
        wrap_text(list, T(T_ALT_HELP), &aether_font_20, C_DIM);
    }
    if (s_sess_count > 1) {
        wrap_text(list, T(T_EACH_RADIO), &aether_font_20, C_DIM);
    }
}

/* The main value's transmissions since the app opened, as a line. */
static void graph(lv_obj_t *parent, const sensor_t *x)
{
    static lv_point_precise_t pts[HISTORY_MAX];
    if (x->hist_count < 2) {
        return;
    }
    /* The card's width less its padding (card(): 24 a side). */
    lv_obj_update_layout(parent);
    const int w = lv_obj_get_width(parent) - 48;
    const int h = 96;
    if (w < 16) {
        return;
    }
    float lo = x->min_v;
    float hi = x->max_v;
    if (hi - lo < 1.0f) {
        const float mid = (hi + lo) / 2;
        lo = mid - 0.5f;
        hi = mid + 0.5f;
    }
    for (int i = 0; i < x->hist_count; i++) {
        const int px = i * (w - 4) / (x->hist_count - 1) + 2; /* whole pixels */
        pts[i].x = (lv_value_precise_t)px;
        pts[i].y = (lv_value_precise_t)(h - 2 - (int)((x->hist[i] - lo) / (hi - lo) * (float)(h - 4)));
    }
    lv_obj_t *frame = box(parent, C_CARD, 0);
    lv_obj_set_size(frame, w, h);
    lv_obj_t *l = lv_line_create(frame);
    lv_obj_set_style_line_width(l, 4, LV_PART_MAIN);
    lv_obj_set_style_line_color(l, lv_color_hex(x->kind == SN_TYRE ? C_TYRE : C_STATION), LV_PART_MAIN);
    lv_line_set_points(l, pts, (uint32_t)x->hist_count);
}

static void big_value(lv_obj_t *parent, const char *label, const char *value, const char *unit)
{
    lv_obj_t *col = flex(parent, LV_FLEX_FLOW_COLUMN, 0);
    text(col, label, &aether_font_20, C_DIM);
    lv_obj_t *r = flex(col, LV_FLEX_FLOW_ROW, 8);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    text(r, value, &aether_display_64, C_TEXT);
    lv_obj_t *u = text(r, unit, &aether_font_26, C_DIM);
    lv_obj_set_style_pad_bottom(u, 12, LV_PART_MAIN);
}

/* The name, typed: OK keeps it, and a named sensor is pinned so the name is
 * there the next time. The '|' that separates pinned.txt's fields becomes
 * '/'. While the field is pressed or has the keyboard no rebuild replaces it. */
static void request_render(void);

static void name_store(lv_obj_t *ta)
{
    s_editing = false;
    if (s_detail < 0 || s_detail >= s_sensor_count) {
        return;
    }
    sensor_t *x = &s_sensors[s_detail];
    char name[sizeof x->name];
    snprintf(name, sizeof name, "%s", lv_textarea_get_text(ta));
    for (char *p = name; *p; p++) {
        if (*p == '|' || *p == '\n' || *p == '\r') {
            *p = '/';
        }
    }
    if (!strcmp(name, x->name)) {
        return;
    }
    snprintf(x->name, sizeof x->name, "%s", name);
    if (name[0] && !x->pinned && pinned_count() < PINNED_MAX) {
        x->pinned = true;
    }
    if (x->pinned) {
        pinned_save();
    }
    s_dirty = true;
}

static void name_cb(lv_event_t *e)
{
    lv_obj_t *ta = lv_event_get_target_obj(e);
    switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED: /* from the press: a rebuild before the release loses the tap */
    case LV_EVENT_FOCUSED:
        s_editing = true;
        break;
    case LV_EVENT_PRESS_LOST:
        if (!lv_obj_has_state(ta, LV_STATE_FOCUSED)) {
            s_editing = false;
        }
        break;
    case LV_EVENT_READY:
        name_store(ta);
        request_render();
        break;
    case LV_EVENT_DEFOCUSED:
        name_store(ta);
        break;
    default:
        break;
    }
}

static void name_field(lv_obj_t *parent, sensor_t *x)
{
    text(parent, T(T_NAME), &aether_font_20, C_DIM);
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_obj_set_width(ta, lv_pct(100));
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, SENSOR_NAME_MAX);
    lv_textarea_set_placeholder_text(ta, T(T_NAME_HINT));
    lv_textarea_set_text(ta, x->name);
    lv_obj_set_style_text_font(ta, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_height(ta, OS_ROW_MIN); /* the whole field is the target */
    /* One line of aether_font_26 (32 px high), centred inside the border. */
    lv_obj_set_style_pad_ver(ta, (OS_ROW_MIN - 32) / 2 - 6, LV_PART_MAIN);
    os_input_bind(ta);
    os_input_set_autocap(ta, true); /* after the bind: a name is prose */
    lv_obj_add_event_cb(ta, name_cb, LV_EVENT_ALL, NULL);
}

static void build_detail(lv_obj_t *page, sensor_t *x)
{
    lv_obj_t *list = scroller(page);
    char s[160];
    display_title(x, s, sizeof s);
    wrap_text(list, s, &aether_font_32, C_TEXT);
    if (x->name[0]) {
        sensor_title(x, s, sizeof s);
        wrap_text(list, s, &aether_font_20, C_DIM);
    }
    char id[24];
    fmt_id(x, id, sizeof id);
    if (x->heard) {
        char f[16];
        fmt_freq(x->freq_hz, f, sizeof f);
        snprintf(s, sizeof s, T(T_DETAIL_SUB), id, f, x->fsk ? "FSK" : "OOK", (unsigned long)x->frames);
    } else {
        snprintf(s, sizeof s, "%s · %s", id, T(T_NOT_HEARD));
    }
    wrap_text(list, s, &aether_font_20, C_DIM);

    lv_obj_t *cols = flex(list, s_wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    lv_obj_t *left = card(cols);
    lv_obj_t *right = card(cols);
    if (s_wide) {
        lv_obj_set_flex_grow(left, 1);
        lv_obj_set_flex_grow(right, 1);
        lv_obj_set_width(left, 0);
        lv_obj_set_width(right, 0);
    }
    char v[24];
    if (x->kind == SN_TYRE) {
        lv_obj_t *r = flex(left, LV_FLEX_FLOW_ROW, 32);
        if (x->last.has_pressure) {
            fmt_num(x->last.pressure_bar, 2, v, sizeof v);
            big_value(r, T(T_PRESSURE), v, "bar");
        }
        if (x->last.has_temp) {
            fmt_num(x->last.temp_c, 0, v, sizeof v);
            big_value(r, T(T_TEMPERATURE), v, "°C");
        }
        if (!x->last.has_pressure && !x->last.has_temp) {
            text(left, "–", &aether_display_64, C_DIM);
        }
        wrap_text(left, T(T_TYRE_NOTE), &aether_font_20, C_DIM);
    } else if (x->last.has_temp) {
        fmt_num(x->last.temp_c, 1, v, sizeof v);
        big_value(left, T(T_TEMPERATURE), v, "°C");
    } else {
        text(left, "–", &aether_display_64, C_DIM);
    }
    if (x->hist_count >= 2) {
        char lo[16];
        char hi[16];
        const int dec = x->kind == SN_TYRE ? 2 : 1;
        fmt_num(x->min_v, dec, lo, sizeof lo);
        fmt_num(x->max_v, dec, hi, sizeof hi);
        snprintf(s, sizeof s, T(T_MIN_MAX), lo, hi);
        wrap_text(left, s, &aether_font_20, C_DIM);
        graph(left, x);
    }

    if (x->kind != SN_TYRE && x->last.humidity != SN_NONE_U8) {
        snprintf(v, sizeof v, "%u %%", x->last.humidity);
        pair(right, T(T_HUMIDITY), v, C_TEXT);
    }
    if (x->last.battery_low != SN_NONE_U8 && x->heard) {
        pair(right, T(T_BATTERY), T(x->last.battery_low ? T_BATTERY_LOW : T_BATTERY_OK),
             x->last.battery_low ? C_WARN : C_GOOD);
    }
    if (x->last.button != SN_NONE_U8 && x->last.button && x->heard) {
        pair(right, T(T_BUTTON), T(T_PRESSED), C_TEXT);
    }
    if (x->heard) {
        fmt_rssi(x->rssi_x2, v, sizeof v);
        pair(right, T(T_SIGNAL), v, C_TEXT);
        fmt_ago(x->last_us, v, sizeof v);
        pair(right, T(T_LAST), v, C_TEXT);
    }
    name_field(right, x);
    lv_obj_t *r = chips(right);
    chip(r, T(x->pinned ? T_UNPIN : T_PIN), A_PIN, (int)(x - s_sensors), x->pinned);
    if (!x->pinned) {
        wrap_text(right, T(x->name[0] ? T_PIN_HELP : T_NAME_HELP), &aether_font_20, C_DIM);
    }
}

static void render(void)
{
    s_pending = false;
    s_dirty = false;
    s_last_render_us = esp_timer_get_time();
    if (!s_root) {
        return;
    }
    lv_obj_clean(s_root);
    s_status = NULL;
    memset(s_row_sub, 0, sizeof s_row_sub);
    lv_obj_set_scrollable(s_root, false);
    lv_obj_update_layout(s_root);
    const int w = lv_obj_get_width(s_root);
    const int h = lv_obj_get_height(s_root);
    s_wide = w > h;

    lv_obj_t *page = box(s_root, 0, 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(page, false);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_hor(page, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(page, s_wide ? 8 : 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(page, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);

    if (s_detail >= 0 && s_detail < s_sensor_count) {
        build_detail(page, &s_sensors[s_detail]);
        return;
    }
    s_detail = -1;
    lv_obj_t *tabs = chips(page);
    lv_obj_set_style_pad_top(tabs, 0, LV_PART_MAIN);
    const int tab_v[] = {TAB_SENSORS, TAB_SIGNALS, TAB_OPTIONS};
    const int tab_t[] = {T_TAB_SENSORS, T_TAB_SIGNALS, T_TAB_OPTIONS};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *t = chip(tabs, T(tab_t[i]), A_TAB, tab_v[i], s_tab == tab_v[i]);
        lv_obj_set_style_pad_hor(t, 16, LV_PART_MAIN);
    }
    if (s_tab != TAB_OPTIONS) {
        char st[192];
        status_text(st, sizeof st);
        s_status = wrap_text(page, st, &aether_font_20, C_DIM);
    }
    switch (s_tab) {
    case TAB_SIGNALS: build_signals(page); break;
    case TAB_OPTIONS: build_options(page); break;
    default: build_sensors(page); break;
    }
}

static void render_async(void *arg)
{
    (void)arg;
    render();
}

static void request_render(void)
{
    if (!s_pending) {
        s_pending = true;
        lv_async_call(render_async, NULL);
    }
}

/* Each second: the ages in place; a rebuild when something new came (not
 * more than once a second). */
static void refresh_in_place(void)
{
    char s[192];
    if (s_status) {
        status_text(s, sizeof s);
        lv_label_set_text(s_status, s);
    }
    for (int i = 0; i < s_sensor_count; i++) {
        if (s_row_sub[i]) {
            row_sub_text(&s_sensors[i], s, sizeof s);
            lv_label_set_text(s_row_sub[i], s);
        }
    }
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    radio_tick();
    const int64_t now = esp_timer_get_time();
    if (now - s_last_render_us < 1000000) {
        return;
    }
    if (s_editing) {
        return; /* a rebuild would take the field from under the keyboard */
    }
    if (s_dirty) {
        request_render();
    } else {
        s_last_render_us = now;
        refresh_in_place();
    }
}

/* ------------------------------------------------------------------ actions */

static void act_cb(lv_event_t *e)
{
    const uintptr_t c = (uintptr_t)lv_event_get_user_data(e);
    const int a = (int)(c >> 24);
    const int radio = (int)((c >> 16) & 0xff);
    const int v = (int)(c & 0xffff);
    switch ((action_t)a) {
    case A_TAB:
        s_tab = v;
        break;
    case A_SENSOR:
        s_detail = v;
        break;
    case A_BAND:
    case A_MOD:
        if (radio < s_sess_count) {
            sess_t *x = &s_sess[radio];
            if (a == A_BAND) {
                x->pref->band = (uint8_t)v;
            } else {
                x->pref->mod = (uint8_t)v;
            }
            settings_save();
            radios_plan();
        }
        break;
    case A_PIN:
        if (v < s_sensor_count) {
            sensor_t *x = &s_sensors[v];
            if (x->pinned || pinned_count() < PINNED_MAX) {
                x->pinned = !x->pinned;
                pinned_save();
            }
        }
        break;
    case A_SAVE:
        if (v < BURSTS_MAX && !save_sub(s_bursts[v].keep, s_saved, sizeof s_saved)) {
            snprintf(s_saved, sizeof s_saved, "%s", "");
        }
        break;
    }
    request_render();
}

/* ---------------------------------------------------------------- lifecycle */

static void on_resize(lv_event_t *e)
{
    (void)e;
    /* The keyboard opening shrinks the view: the field it types into stays. */
    if (!s_editing) {
        request_render();
    }
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_pending = false;
    s_editing = false;
    s_tab = TAB_SENSORS;
    s_detail = -1;
    s_sensor_count = 0;
    s_burst_head = s_burst_count = 0;
    s_burst_total = s_burst_undecoded = 0;
    s_keep_next = 0;
    s_saved[0] = '\0';
    memset(s_keep, 0, sizeof s_keep);
    s_sensors = calloc(SENSORS_MAX, sizeof *s_sensors);
    s_bursts = calloc(BURSTS_MAX, sizeof *s_bursts);
    s_runs = malloc(RUNS_MAX * sizeof(int32_t));
    settings_load();
    if (s_sensors && s_bursts && s_runs) {
        pinned_load();
        radios_plan();
    }
    render();
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    s_tick = lv_timer_create(tick_cb, TICK_MS, NULL);
}

static void on_destroy(void)
{
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    if (s_pending) {
        lv_async_call_cancel(render_async, NULL);
        s_pending = false;
    }
    radios_stop();
    for (int i = 0; i < KEEP_MAX; i++) {
        free(s_keep[i].runs);
        s_keep[i].runs = NULL;
    }
    free(s_sensors);
    free(s_bursts);
    free(s_runs);
    s_sensors = NULL;
    s_bursts = NULL;
    s_runs = NULL;
    s_root = NULL;
}

static bool on_back(void)
{
    if (s_detail < 0) {
        return false;
    }
    s_detail = -1;
    s_editing = false;
    request_render();
    return true;
}

/* Its name, icon and colour are in apps/sensors/manifest.json. */
static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back,
};
AETHER_APP(APP) // NOLINT(bugprone-casting-through-void): the SDK's entry macro; C has no reinterpret_cast
