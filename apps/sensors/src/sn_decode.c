/* sn_decode.h: see there. */
#include "sn_decode.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "furi.h"
#include "lib/subghz/protocols/base.h"

#include "../../../libraries/flipper-tpms/protocols/tpms_engine.h"
#include "../../../libraries/flipper-weather-station/protocols/acurite_592txr.h"
#include "../../../libraries/flipper-weather-station/protocols/acurite_5n1.h"
#include "../../../libraries/flipper-weather-station/protocols/acurite_606tx.h"
#include "../../../libraries/flipper-weather-station/protocols/acurite_609txc.h"
#include "../../../libraries/flipper-weather-station/protocols/acurite_986.h"
#include "../../../libraries/flipper-weather-station/protocols/ambient_weather.h"
#include "../../../libraries/flipper-weather-station/protocols/auriol_ahfl.h"
#include "../../../libraries/flipper-weather-station/protocols/auriol_hg0601a.h"
#include "../../../libraries/flipper-weather-station/protocols/bl999.h"
#include "../../../libraries/flipper-weather-station/protocols/bresser_3ch.h"
#include "../../../libraries/flipper-weather-station/protocols/emos_e601x.h"
#include "../../../libraries/flipper-weather-station/protocols/gt_wt_02.h"
#include "../../../libraries/flipper-weather-station/protocols/gt_wt_03.h"
#include "../../../libraries/flipper-weather-station/protocols/infactory.h"
#include "../../../libraries/flipper-weather-station/protocols/kedsum_th.h"
#include "../../../libraries/flipper-weather-station/protocols/lacrosse_tx.h"
#include "../../../libraries/flipper-weather-station/protocols/lacrosse_tx141thbv2.h"
#include "../../../libraries/flipper-weather-station/protocols/nexus_th.h"
#include "../../../libraries/flipper-weather-station/protocols/oregon2.h"
#include "../../../libraries/flipper-weather-station/protocols/oregon3.h"
#include "../../../libraries/flipper-weather-station/protocols/oregon_v1.h"
#include "../../../libraries/flipper-weather-station/protocols/solight_te44.h"
#include "../../../libraries/flipper-weather-station/protocols/thermopro_tx4.h"
#include "../../../libraries/flipper-weather-station/protocols/tx_8300.h"
#include "../../../libraries/flipper-weather-station/protocols/vauno_en8822c.h"
#include "../../../libraries/flipper-weather-station/protocols/wendox_w6726.h"
#include "../../../libraries/flipper-weather-station/protocols/ws_generic.h"

/* Upstream's registry (protocol_items.c), in its order. */
static const SubGhzProtocol *const WS[] = {
    &ws_protocol_infactory,      &ws_protocol_thermopro_tx4,
    &ws_protocol_nexus_th,       &ws_protocol_gt_wt_02,
    &ws_protocol_gt_wt_03,       &ws_protocol_acurite_606tx,
    &ws_protocol_acurite_609txc, &ws_protocol_acurite_986,
    &ws_protocol_lacrosse_tx,    &ws_protocol_lacrosse_tx141thbv2,
    &ws_protocol_oregon2,        &ws_protocol_oregon3,
    &ws_protocol_acurite_592txr, &ws_protocol_ambient_weather,
    &ws_protocol_solight_te44,   &ws_protocol_auriol_th,
    &ws_protocol_oregon_v1,      &ws_protocol_tx_8300,
    &ws_protocol_wendox_w6726,   &ws_protocol_auriol_ahfl,
    &ws_protocol_kedsum_th,      &ws_protocol_emose601x,
    &ws_protocol_acurite_5n1,    &ws_protocol_bresser_3ch,
    &ws_protocol_vauno_en8822c,  &ws_protocol_bl999,
};
#define WS_COUNT (sizeof WS / sizeof WS[0])

/* Protocols whose decoder reads the battery bit the wrong way round: the
 * Acurite 606TX sends 1 for a good battery (rtl_433's acurite.c), and over
 * the 95 frames of rtl_433_tests' recordings upstream's battery_low is
 * rtl_433's battery_ok every time. */
static bool battery_inverted(const SubGhzProtocol *p)
{
    return p == &ws_protocol_acurite_606tx;
}

struct sn_decode {
    bool fsk;
    sn_on_reading on;
    void *ctx;
    void *ws[WS_COUNT];
    TpmsEngine *tpms;
    FlipperFormat *ff;
    FuriString *preset_name;
    uint32_t quiet_us; /* the low run not yet fed: sn_decode_end() stretches it */
};

/* The silence a burst ends in, as a decoder hears it after the last frame.
 * Many decoders close a frame only on a quiet longer than the gap between
 * repetitions (inFactory: 15 ms), which a burst's own record cannot hold. */
#define SN_END_QUIET_US 100000u

static uint8_t u8_of(FlipperFormat *ff, const char *key, uint32_t none)
{
    uint32_t v = none;
    if (!flipper_format_read_uint32(ff, key, &v, 1) || v == none || v > 0xFE) {
        return SN_NONE_U8;
    }
    return (uint8_t)v;
}

/* A Weather Station protocol decoded: what it holds, as its serialize()
 * writes it (ws_generic.c). */
static void on_ws(SubGhzProtocolDecoderBase *base, void *context)
{
    sn_decode_t *d = context;
    SubGhzRadioPreset preset = {.name = d->preset_name, .frequency = 433920000u};
    if (base->protocol->decoder->serialize(base, d->ff, &preset) != SubGhzProtocolStatusOk) {
        return;
    }
    sn_reading_t r;
    memset(&r, 0, sizeof r);
    r.kind = SN_WEATHER;
    r.model = base->protocol->name;
    uint32_t id = WS_NO_ID;
    r.has_id = flipper_format_read_uint32(d->ff, "Id", &id, 1) && id != WS_NO_ID;
    r.id = r.has_id ? id : 0;
    r.channel = u8_of(d->ff, "Ch", WS_NO_CHANNEL);
    r.battery_low = u8_of(d->ff, "Batt", WS_NO_BATT);
    if (r.battery_low <= 1 && battery_inverted(base->protocol)) {
        r.battery_low ^= 1;
    }
    r.humidity = u8_of(d->ff, "Hum", WS_NO_HUMIDITY);
    r.button = u8_of(d->ff, "Btn", WS_NO_BTN);
    float t = WS_NO_TEMPERATURE;
    r.has_temp = flipper_format_read_float(d->ff, "Temp", &t, 1) && t > WS_NO_TEMPERATURE + 1.0f;
    r.temp_c = r.has_temp ? t : 0.0f;
    uint32_t bits = 0;
    flipper_format_read_uint32(d->ff, "Bit", &bits, 1);
    r.bits = (uint8_t)bits;
    uint8_t key[8];
    if (flipper_format_read_hex(d->ff, "Data", key, sizeof key)) {
        for (size_t i = 0; i < sizeof key; i++) {
            r.data = (r.data << 8) | key[i];
        }
    }
    d->on(&r, d->ctx);
}

/* The TPMS engine decoded a frame (tpms_proto.h). */
static void on_tpms(const TpmsFrame *f, void *context)
{
    sn_decode_t *d = context;
    sn_reading_t r;
    memset(&r, 0, sizeof r);
    r.kind = SN_TYRE;
    r.model = f->model_override ? f->model_override : tpms_protocols[f->protocol].label;
    r.id = f->id;
    r.has_id = true;
    r.channel = SN_NONE_U8;
    r.humidity = SN_NONE_U8;
    r.button = SN_NONE_U8;
    r.battery_low = SN_NONE_U8;
    if (f->have & TPMS_HAS_BATTERY) {
        r.battery_low = (f->have & TPMS_BATTERY_LOW) ? 1 : 0;
    }
    r.has_pressure = (f->have & TPMS_HAS_PRESSURE) != 0;
    r.pressure_bar = r.has_pressure ? (float)f->pressure_kpa_x100 / 10000.0f : 0.0f;
    r.has_temp = (f->have & TPMS_HAS_TEMP) != 0;
    r.temp_c = r.has_temp ? (float)f->temperature_c : 0.0f;
    r.bits = f->bit_count;
    for (uint8_t i = 0; i < f->raw_len && i < 8; i++) {
        r.data = (r.data << 8) | f->raw[i];
    }
    d->on(&r, d->ctx);
}

sn_decode_t *sn_decode_new(bool fsk, sn_on_reading on, void *ctx)
{
    sn_decode_t *d = calloc(1, sizeof *d);
    if (!d) {
        return NULL;
    }
    d->fsk = fsk;
    d->on = on;
    d->ctx = ctx;
    d->ff = flipper_format_string_alloc();
    d->preset_name = furi_string_alloc();
    d->tpms = tpms_engine_alloc(on_tpms, d);
    bool ok = d->ff && d->preset_name && d->tpms;
    if (ok) {
        furi_string_set(d->preset_name, fsk ? "FM476" : "AM650");
        tpms_engine_set_modulation(d->tpms, fsk ? TpmsModulationFsk : TpmsModulationOok);
    }
    for (size_t i = 0; ok && !fsk && i < WS_COUNT; i++) {
        d->ws[i] = WS[i]->decoder->alloc(NULL);
        SubGhzProtocolDecoderBase *base = d->ws[i];
        if (!base) {
            ok = false;
            break;
        }
        base->callback = on_ws;
        base->context = d;
    }
    if (!ok) {
        sn_decode_free(d);
        return NULL;
    }
    return d;
}

void sn_decode_free(sn_decode_t *d)
{
    if (!d) {
        return;
    }
    for (size_t i = 0; i < WS_COUNT; i++) {
        if (d->ws[i]) {
            WS[i]->decoder->free(d->ws[i]);
        }
    }
    if (d->tpms) {
        tpms_engine_free(d->tpms);
    }
    flipper_format_free(d->ff);
    furi_string_free(d->preset_name);
    free(d);
}

static void feed_one(sn_decode_t *d, bool level, uint32_t us)
{
    for (size_t i = 0; i < WS_COUNT; i++) {
        if (d->ws[i]) {
            WS[i]->decoder->feed(d->ws[i], level, us);
        }
    }
    tpms_engine_feed(d->tpms, level, us);
}

void sn_decode_feed(sn_decode_t *d, const int32_t *runs, size_t n)
{
    for (size_t k = 0; k < n; k++) {
        const int32_t r = runs[k];
        if (r < 0) {
            const uint32_t us = (uint32_t)(-(int64_t)r);
            d->quiet_us = d->quiet_us > UINT32_MAX - us ? UINT32_MAX : d->quiet_us + us;
        } else if (r > 0) {
            if (d->quiet_us) {
                feed_one(d, false, d->quiet_us);
                d->quiet_us = 0;
            }
            feed_one(d, true, (uint32_t)r);
        }
    }
}

void sn_decode_end(sn_decode_t *d)
{
    feed_one(d, false, d->quiet_us > SN_END_QUIET_US ? d->quiet_us : SN_END_QUIET_US);
    d->quiet_us = 0;
    for (size_t i = 0; i < WS_COUNT; i++) {
        if (d->ws[i]) {
            WS[i]->decoder->reset(d->ws[i]);
        }
    }
    tpms_engine_reset(d->tpms);
}

int sn_decode_weather_count(void)
{
    return (int)WS_COUNT;
}

int sn_decode_tyre_count(void)
{
    return tpms_protocol_count;
}
