/* Independent instances of the vendored decoders for saved timing streams. */
#include "flipper_subghz.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "furi.h"
#include <lib/subghz/protocols/base.h>
#include <lib/subghz/registry.h>

extern const SubGhzProtocolRegistry subghz_protocol_registry;

static bool key(const char *sub, uint8_t bytes[8], unsigned *bits)
{
    if (!sub || !sub[0]) {
        return false;
    }
    const char *b = strstr(sub, "\nBit: ");
    const char *k = strstr(sub, "\nKey: ");
    if (!b || !k || sscanf(b + 6, "%u", bits) != 1 || !*bits || *bits > 64) {
        return false;
    }
    k += 6;
    for (size_t i = 0; i < 8; i++) {
        while (*k == ' ') {
            k++;
        }
        unsigned v;
        int consumed = 0;
        if (sscanf(k, "%2x%n", &v, &consumed) != 1 || consumed != 2) {
            return false;
        }
        bytes[i] = (uint8_t)v;
        k += consumed;
    }
    return *k == '\r' || *k == '\n' || !*k;
}

bool flipper_subghz_same_key(const char *a, const char *b)
{
    uint8_t ka[8];
    uint8_t kb[8];
    unsigned ba;
    unsigned bb;
    return key(a, ka, &ba) && key(b, kb, &bb) && ba == bb && memcmp(ka, kb, 8) == 0;
}

typedef struct {
    flipper_subghz_decode_result_t *results;
    size_t capacity, found;
    uint32_t frequency;
    flipper_subghz_preset_t preset;
} decode_context_t;

static void hit(SubGhzProtocolDecoderBase *base, void *context)
{
    decode_context_t *c = context;
    flipper_subghz_decoded_t d = {0};
    d.protocol = base->protocol->name;
    d.hash = base->protocol->decoder->get_hash_data(base);
    d.rolling = flipper_subghz_protocol_is_rolling(d.protocol);
    flipper_subghz_serialize_decoded(base, c->frequency, c->preset, d.sub, sizeof(d.sub));
    FuriString *text = furi_string_alloc();
    base->protocol->decoder->get_string(base, text);
    snprintf(d.text, sizeof(d.text), "%s", furi_string_get_cstr(text));
    furi_string_free(text);
    for (size_t i = 0; i < c->found; i++) {
        flipper_subghz_decode_result_t *r = &c->results[i];
        if (strcmp(r->decoded.protocol, d.protocol) == 0 &&
            (flipper_subghz_same_key(r->decoded.sub, d.sub) ||
                (!r->decoded.sub[0] && !d.sub[0] && strcmp(r->decoded.text, d.text) == 0))) {
            if (r->frames != UINT32_MAX) {
                r->frames++;
            }
            return;
        }
    }
    if (c->found < c->capacity) {
        c->results[c->found++] = (flipper_subghz_decode_result_t){.decoded = d, .frames = 1};
    }
}

bool flipper_subghz_decode_raw(const int32_t *pulses, size_t count, uint32_t frequency,
    flipper_subghz_preset_t preset, flipper_subghz_decode_result_t *results, size_t capacity, size_t *found,
    flipper_subghz_decode_progress_cb progress, void *ctx)
{
    if (found) {
        *found = 0;
    }
    if (!pulses || !count || !results || !capacity || !found || preset >= FLIPPER_SUBGHZ_PRESET_COUNT) {
        return false;
    }
    const size_t n = subghz_protocol_registry_count(&subghz_protocol_registry);
    void **slots = calloc(n, sizeof(*slots));
    if (!slots) {
        return false;
    }
    decode_context_t c = {.results = results, .capacity = capacity, .frequency = frequency, .preset = preset};
    bool ok = true;
    for (size_t i = 0; i < n; i++) {
        const SubGhzProtocol *p = subghz_protocol_registry_get_by_index(&subghz_protocol_registry, i);
        if (!p || !p->decoder || !p->decoder->alloc || !(p->flag & SubGhzProtocolFlag_Decodable)) {
            continue;
        }
        slots[i] = p->decoder->alloc(NULL);
        if (!slots[i]) {
            ok = false;
            break;
        }
        subghz_protocol_decoder_base_set_decoder_callback(slots[i], hit, &c);
        if (p->decoder->reset) {
            p->decoder->reset(slots[i]);
        }
    }
    for (size_t run = 0; ok && run < count; run++) {
        if ((run % 256) == 0 && progress && !progress(run, count, ctx)) {
            ok = false;
            break;
        }
        if (!pulses[run] || pulses[run] == INT32_MIN) {
            ok = false;
            break;
        }
        const uint32_t duration = pulses[run] > 0 ? pulses[run] : -(int64_t)pulses[run];
        for (size_t i = 0; i < n; i++) {
            if (!slots[i]) {
                continue;
            }
            const SubGhzProtocol *p = subghz_protocol_registry_get_by_index(&subghz_protocol_registry, i);
            p->decoder->feed(slots[i], pulses[run] > 0, duration);
        }
    }
    /* The recording's actual gaps are fed verbatim. No synthetic lead-in or
     * extra frame is fabricated to make an incomplete sample appear valid. */
    for (size_t i = 0; i < n; i++) {
        if (slots[i]) {
            subghz_protocol_registry_get_by_index(&subghz_protocol_registry, i)->decoder->free(slots[i]);
        }
    }
    free(slots);
    *found = c.found;
    if (ok && progress) {
        ok = progress(count, count, ctx);
    }
    return ok;
}
