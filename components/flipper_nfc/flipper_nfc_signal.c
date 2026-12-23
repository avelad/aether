#include "flipper_nfc_signal.h"

/* fc=13.56MHz, subcarrier=fc/16; half a subcarrier period is 8 carrier cycles.
 * Cumulative rounding avoids stretching each half-period by the same error.
 * NXP ISO14443-A PICC coding and Flipper iso14443_3a_signal_set_bit agree:
 * one = four pulses in the first half, zero = four pulses in the second half. */
typedef struct {
    uint32_t *out;
    size_t capacity, periods;
    uint32_t cycles, ticks;
    bool failed;
} Encoder;
static void period(Encoder *e, bool level, unsigned cycles)
{
    e->cycles += cycles;
    uint32_t end = (e->cycles * 2000u + 169u) / 339u;
    uint32_t duration = end - e->ticks;
    e->ticks = end;
    size_t index = e->periods / 2;
    if (index >= e->capacity || !duration || duration > 32767) {
        e->failed = true;
        return;
    }
    uint32_t part = duration | ((uint32_t)level << 15);
    if (!(e->periods & 1)) {
        e->out[index] = part;
    } else {
        e->out[index] |= part << 16;
    }
    e->periods++;
}
static void bit(Encoder *e, bool value)
{
    if (value) {
        for (unsigned i = 0; i < 7; i++) {
            period(e, !(i & 1), 8);
        }
        period(e, false, 72);
    } else {
        period(e, false, 64);
        for (unsigned i = 0; i < 8; i++) {
            period(e, !(i & 1), 8);
        }
    }
}
size_t flipper_nfc_signal_encode(
    const uint8_t *data, const uint8_t *parity, size_t bits, uint32_t *symbols, size_t capacity)
{
    if (!data || !symbols || !bits || bits > FLIPPER_NFC_SIGNAL_MAX_BITS ||
        (bits >= 8 && (bits % 8 || !parity))) {
        return 0;
    }
    Encoder e = {.out = symbols, .capacity = capacity};
    bit(&e, true); /* SOF */
    for (size_t i = 0; i < bits; i++) {
        bit(&e, (data[i / 8] >> (i % 8)) & 1);
        if (bits >= 8 && i % 8 == 7) {
            bit(&e, (parity[i / 64] >> ((i / 8) % 8)) & 1);
        }
    }
    if (e.periods & 1) {
        size_t index = e.periods / 2;
        if (index < capacity) {
            e.out[index] |= UINT32_C(1) << 16; /* idle-low tail */
        }
    }
    return e.failed ? 0 : (e.periods + 1) / 2;
}
