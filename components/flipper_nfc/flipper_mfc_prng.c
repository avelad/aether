/* Crypto1 nonce PRNG jump-ahead and a sequential-distance cache. */
#include <stdint.h>
#include <stdbool.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define NFC_COLD EXT_RAM_BSS_ATTR
#else
#define NFC_COLD
#endif
NFC_COLD static uint32_t jump[32][32];
static bool initialized, have_previous;
static uint32_t previous_input, previous_steps, previous_state;
static uint32_t step(uint32_t x)
{
    return (x >> 1) | (((x >> 16) ^ (x >> 18) ^ (x >> 19) ^ (x >> 21)) << 31);
}
static uint32_t apply(const uint32_t matrix[32], uint32_t x)
{
    uint32_t out = 0;
    while (x) {
        unsigned bit = __builtin_ctz(x);
        out ^= matrix[bit];
        x &= x - 1;
    }
    return out;
}
static uint32_t swap(uint32_t x)
{
    return __builtin_bswap32(x);
}
/* Weak hook: firmware yields periodically; host vectors stay chip-free. */
void flipper_mfc_prng_checkpoint(void) __attribute__((weak));
uint32_t flipper_mfc_prng_successor(uint32_t value, uint32_t steps)
{
    static unsigned calls;
    if ((++calls & 2047) == 0 && flipper_mfc_prng_checkpoint) {
        flipper_mfc_prng_checkpoint();
    }
    uint32_t state;
    if (have_previous && value == previous_input && steps && steps == previous_steps + 1) {
        state = step(previous_state);
    } else {
        if (!initialized) {
            for (unsigned bit = 0; bit < 32; bit++) {
                jump[0][bit] = step(UINT32_C(1) << bit);
            }
            for (unsigned power = 1; power < 32; power++) {
                for (unsigned bit = 0; bit < 32; bit++) {
                    jump[power][bit] = apply(jump[power - 1], jump[power - 1][bit]);
                }
            }
            initialized = true;
        }
        state = swap(value);
        uint32_t count = steps;
        for (unsigned power = 0; count; power++, count >>= 1) {
            if (count & 1) {
                state = apply(jump[power], state);
            }
        }
    }
    previous_input = value;
    previous_steps = steps;
    previous_state = state;
    have_previous = true;
    return swap(state);
}
