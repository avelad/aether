#include "flipper_nfc_v_signal.h"
#include <string.h>

void flipper_nfc_v_decoder_reset(flipper_nfc_v_decoder_t *d)
{
    memset(d, 0, sizeof *d);
}
static unsigned cells(uint64_t us)
{
    return (unsigned)((us * 1356 + 6400) / 12800);
}
bool flipper_nfc_v_decoder_edge(flipper_nfc_v_decoder_t *d, bool high, uint64_t now)
{
    if (d->ready) {
        return true;
    }
    if (d->state && now - d->last > 10000) {
        flipper_nfc_v_decoder_reset(d);
    }
    d->last = now;
    d->high = high;
    if (!high) {
        if (d->state == 3) {
            d->ready = true;
            return true;
        }
        return false;
    }
    if (!d->state) {
        d->first = now;
        d->state = 1;
        return false;
    }
    if (d->state == 1) {
        unsigned at = cells(now - d->first);
        if (at != 5 && at != 7) {
            flipper_nfc_v_decoder_reset(d);
            return false;
        }
        d->slow = at == 7;
        d->origin = d->first + 76;
        d->state = 2;
        return false;
    }
    if (now < d->origin) {
        flipper_nfc_v_decoder_reset(d);
        return false;
    }
    unsigned at = cells(now - d->origin);
    unsigned limit = d->slow ? 512 : 8;
    if (at == 2 && !d->parts) {
        d->state = 3;
        return false;
    }
    if (!(at & 1) || at >= limit) {
        flipper_nfc_v_decoder_reset(d);
        return false;
    }
    if (d->slow) {
        d->byte = (at - 1) / 2;
    } else {
        d->byte |= ((at - 1) / 2) << (d->parts * 2);
        d->parts++;
    }
    /* Anchor each slot to the observed pause, avoiding accumulated clock
     * quantisation over long 1-out-of-256 frames. */
    d->origin = now + ((uint64_t)(limit - at) * 12800 + 678) / 1356;
    if (d->slow || d->parts == 4) {
        if (d->length == sizeof d->data) {
            flipper_nfc_v_decoder_reset(d);
            return false;
        }
        d->data[d->length++] = d->byte;
        d->byte = d->parts = 0;
    }
    return false;
}
bool flipper_nfc_v_decoder_idle(flipper_nfc_v_decoder_t *d, uint64_t now)
{
    if (!d->ready && d->state == 1 && !d->high && now - d->first >= 80) {
        d->ready = true;
        d->length = 0;
    }
    if (!d->ready && d->state && now - d->last > 10000) {
        flipper_nfc_v_decoder_reset(d);
    }
    return d->ready;
}
typedef struct {
    uint32_t *out;
    size_t cap, n;
    uint64_t cycles, ticks;
    bool bad;
} Encoder;
static void period(Encoder *e, bool high, unsigned cycles)
{
    e->cycles += cycles;
    uint64_t end = (e->cycles * 2000 + 169) / 339;
    uint32_t duration = (uint32_t)(end - e->ticks);
    e->ticks = end;
    size_t index = e->n / 2;
    if (index >= e->cap || !duration || duration > 32767) {
        e->bad = true;
        return;
    }
    uint32_t part = duration | ((uint32_t)high << 15);
    if (!(e->n & 1)) {
        e->out[index] = part;
    } else {
        e->out[index] |= part << 16;
    }
    e->n++;
}
/* The RMT carrier engine supplies fc/32 inside each high envelope. */
static void pulses(Encoder *e, unsigned k)
{
    period(e, true, 256 * k);
}
static void bit(Encoder *e, unsigned k, bool one)
{
    if (one) {
        period(e, false, 256 * k);
        pulses(e, k);
    } else {
        pulses(e, k);
        period(e, false, 256 * k);
    }
}
size_t flipper_nfc_v_encode(
    const uint8_t *data, size_t length, bool slow, bool sof_only, uint32_t *symbols, size_t cap)
{
    if (!symbols || length > NFC_V_FRAME_MAX || (!sof_only && (!data || !length))) {
        return 0;
    }
    Encoder e = {.out = symbols, .cap = cap};
    unsigned k = slow ? 4 : 1;
    for (unsigned i = 0; i < 3; i++) {
        pulses(&e, k);
    }
    bit(&e, k, true);
    if (!sof_only) {
        for (size_t i = 0; i < length; i++) {
            for (unsigned j = 0; j < 8; j++) {
                bit(&e, k, (data[i] >> j) & 1);
            }
        }
        bit(&e, k, false);
        for (unsigned i = 0; i < 3; i++) {
            pulses(&e, k);
        }
    }
    if (e.n & 1) {
        if (e.n / 2 < cap) {
            e.out[e.n / 2] |= 1u << 16;
        }
    }
    return e.bad ? 0 : (e.n + 1) / 2;
}
