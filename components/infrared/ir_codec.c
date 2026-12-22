#include "infrared_engine.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

void ir_signal_clear(ir_signal_t *s)
{
    if (s) {
        free(s->timings);
        memset(s, 0, sizeof(*s));
        s->message.protocol = InfraredProtocolUnknown;
    }
}
bool ir_signal_copy(ir_signal_t *out, const ir_signal_t *s)
{
    if (!out || !s || s->count > IR_TIMINGS_MAX) {
        return false;
    }
    if (out == s) {
        return true;
    }
    uint32_t *p = NULL;
    if (s->count) {
        if (!s->timings) {
            return false;
        }
        p = malloc(s->count * sizeof(*p));
        if (!p) {
            return false;
        }
        memcpy(p, s->timings, s->count * sizeof(*p));
    }
    ir_signal_clear(out);
    *out = *s;
    out->timings = p;
    return true;
}
bool ir_signal_valid(const ir_signal_t *s)
{
    if (!s) {
        return false;
    }
    if (s->raw) {
        if (!s->timings || !s->count || s->count > IR_TIMINGS_MAX || s->frequency < 10000 ||
            s->frequency > 1000000 || !isfinite(s->duty_cycle) || s->duty_cycle <= 0 || s->duty_cycle > 1) {
            return false;
        }
        for (size_t i = 0; i < s->count; i++) {
            if (!s->timings[i] || s->timings[i] > 1000000) {
                return false;
            }
        }
        return true;
    }
    if (!infrared_is_protocol_valid(s->message.protocol)) {
        return false;
    }
    unsigned a = infrared_get_protocol_address_length(s->message.protocol);
    unsigned c = infrared_get_protocol_command_length(s->message.protocol);
    return (a == 32 || s->message.address < (1UL << a)) && (c == 32 || s->message.command < (1UL << c));
}
const char *ir_signal_protocol(const ir_signal_t *s)
{
    return s && !s->raw && infrared_is_protocol_valid(s->message.protocol)
               ? infrared_get_protocol_name(s->message.protocol)
               : "RAW";
}
bool ir_decode_timings(const uint32_t *p, size_t n, InfraredMessage *out)
{
    if (!p || !out || !n || n > IR_TIMINGS_MAX) {
        return false;
    }
    InfraredDecoderHandler *decoder = infrared_alloc_decoder();
    bool found = false;
    for (size_t i = 0; i < n; i++) {
        const InfraredMessage *m = infrared_decode(decoder, !(i & 1), p[i]);
        if (m && !m->repeat && !found) {
            *out = *m;
            found = true;
        }
    }
    if (!found) {
        const InfraredMessage *m = infrared_check_decoder_ready(decoder);
        if (m && !m->repeat) {
            *out = *m;
            found = true;
        }
    }
    infrared_free_decoder(decoder);
    return found;
}
bool ir_encode_signal(const ir_signal_t *s, uint32_t **out, size_t *count)
{
    if (!out || !count || !ir_signal_valid(s)) {
        return false;
    }
    *out = NULL;
    *count = 0;
    if (s->raw) {
        *out = malloc(s->count * sizeof(**out));
        if (!*out) {
            return false;
        }
        memcpy(*out, s->timings, s->count * sizeof(**out));
        *count = s->count;
        return true;
    }
    uint32_t *p = malloc(IR_TIMINGS_MAX * sizeof(*p));
    if (!p) {
        return false;
    }
    InfraredEncoderHandler *encoder = infrared_alloc_encoder();
    infrared_reset_encoder(encoder, &s->message);
    size_t n = 0;
    size_t frames = 0;
    size_t wanted = infrared_get_protocol_min_repeat_count(s->message.protocol);
    if (!wanted) {
        wanted = 1;
    }
    bool ok = true;
    /* The upstream encoder may start with a silent interval and may emit
     * adjacent intervals of the same polarity (Manchester). Normalise both. */
    bool last = false;
    for (size_t steps = 0; steps < IR_TIMINGS_MAX * 4 && frames < wanted; steps++) {
        uint32_t duration;
        bool mark;
        InfraredStatus status = infrared_encode(encoder, &duration, &mark);
        if (status == InfraredStatusError) {
            ok = false;
            break;
        }
        if (duration && (n || mark)) {
            if (n && mark == last) {
                if (duration > 1000000 - p[n - 1]) {
                    ok = false;
                    break;
                }
                p[n - 1] += duration;
            } else {
                if (n == IR_TIMINGS_MAX || duration > 1000000) {
                    ok = false;
                    break;
                }
                p[n++] = duration;
                last = mark;
            }
        }
        if (status == InfraredStatusDone) {
            frames++;
        }
    }
    infrared_free_encoder(encoder);
    if (!ok || !n || frames < wanted) {
        free(p);
        return false;
    }
    *out = p;
    *count = n;
    return true;
}
size_t ir_rmt_word_count(const uint32_t *timings, size_t count)
{
    if (!timings || !count || count > IR_TIMINGS_MAX) {
        return 0;
    }
    size_t halves = 0;
    uint64_t total = 0;
    for (size_t i = 0; i < count; i++) {
        if (!timings[i] || timings[i] > 1000000) {
            return 0;
        }
        halves += (timings[i] + 32766) / 32767;
        total += timings[i];
    }
    return total <= 10000000 ? (halves + 1) / 2 : 0;
}
bool ir_rmt_pack(const uint32_t *p, size_t count, uint32_t *words, size_t capacity)
{
    size_t need = ir_rmt_word_count(p, count);
    if (!need || !words || capacity < need) {
        return false;
    }
    memset(words, 0, need * sizeof(*words));
    size_t at = 0;
    for (size_t i = 0; i < count; i++) {
        for (uint32_t left = p[i]; left;) {
            uint32_t duration = left > 32767 ? 32767 : left;
            left -= duration;
            uint32_t half = duration | ((uint32_t)!(i & 1) << 15);
            words[at / 2] |= half << ((at & 1) * 16);
            at++;
        }
    }
    return true;
}
