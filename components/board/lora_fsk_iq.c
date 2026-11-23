/* A pulse list as 2-FSK I8/Q8 pairs: lora_fsk_iq.h has the contract. */
#include "lora_fsk_iq.h"

#include <math.h>

/* The pair a time falls on, rounded: run ends are placed on the absolute
 * time, so a list of runs that are not whole sample periods does not drift. */
static uint64_t pair_at(uint64_t us, uint32_t rate_hz)
{
    return (us * rate_hz + 500000u) / 1000000u;
}

static uint64_t run_us(int32_t run)
{
    return run < 0 ? (uint64_t)(-(int64_t)run) : (uint64_t)run;
}

uint64_t lora_fsk_iq_pairs(const int32_t *pulses, size_t count, uint32_t rate_hz)
{
    uint64_t us = 0;
    for (size_t i = 0; i < count; i++) {
        us += run_us(pulses[i]);
    }
    return pair_at(us, rate_hz);
}

size_t lora_fsk_iq_fill(const int32_t *pulses, size_t count, uint32_t rate_hz, uint32_t dev_hz, int radius,
    lora_fsk_iq_cursor *cur, int8_t *out, size_t max_pairs)
{
    if (!pulses || !cur || !out || !rate_hz) {
        return 0;
    }
    const uint32_t step = (uint32_t)(((uint64_t)dev_hz << 32) / rate_hz);
    const float turn = 6.28318530717958647692f / 4294967296.0f;
    size_t n = 0;
    while (cur->pulse < count && n < max_pairs) {
        const int32_t run = pulses[cur->pulse];
        const uint64_t len = run_us(run);
        const uint64_t total = pair_at(cur->start_us + len, rate_hz) - pair_at(cur->start_us, rate_hz);
        const uint64_t left = total - cur->done;
        /* A run that does not fit ends the burst before it, unless nothing
         * else is in the burst: then it is split. */
        if (left > max_pairs - n && n > 0) {
            break;
        }
        const uint64_t k = left < max_pairs - n ? left : max_pairs - n;
        for (uint64_t i = 0; i < k; i++, n++) {
            cur->phase += run > 0 ? step : (uint32_t)-step;
            const float a = (float)cur->phase * turn;
            out[2 * n] = (int8_t)lrintf((float)radius * cosf(a));
            out[2 * n + 1] = (int8_t)lrintf((float)radius * sinf(a));
        }
        cur->done += k;
        if (cur->done == total) {
            cur->start_us += len;
            cur->pulse++;
            cur->done = 0;
        }
    }
    return n;
}
