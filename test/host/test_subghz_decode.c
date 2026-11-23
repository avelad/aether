/* Hand-authored known-answer timings, not the protocol encoders' output.
 * CAME: 320/640 us, low header 56*320, high start, MSB first.
 * Princeton: 400/1200 us, low sync 36*400, MSB first; repeated frames.
 * References: the vendored protocol constants and feed state machines.
 * Expected keys are specified before running the offline decoder. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "flipper_subghz.h"

static int32_t sample[2048];
static size_t n;
static void came(unsigned key)
{
    sample[n++] = -17920;
    sample[n++] = 320;
    for (int bit = 11; bit >= 0; bit--) {
        sample[n++] = key & (1u << bit) ? -640 : -320;
        sample[n++] = key & (1u << bit) ? 320 : 640;
    }
    sample[n++] = -17920;
}
static void princeton(unsigned key)
{
    sample[n++] = -14400;
    for (int bit = 23; bit >= 0; bit--) {
        sample[n++] = key & (1u << bit) ? 1200 : 400;
        sample[n++] = key & (1u << bit) ? -400 : -1200;
    }
    sample[n++] = 400;
    sample[n++] = -14400;
}
static flipper_subghz_decode_result_t result[8];
static size_t found;
static size_t find(const char *protocol, const char *key)
{
    for (size_t i = 0; i < found; i++) {
        if (!strcmp(result[i].decoded.protocol, protocol) && strstr(result[i].decoded.sub, key)) {
            return i;
        }
    }
    assert(!"expected protocol/key missing");
    return 0;
}
static bool cancel(size_t done, size_t total, void *ctx)
{
    return false;
}
int main(void)
{
    came(0xA35);
    came(0xA35);
    came(0xA36);
    came(0xB34);
    assert(flipper_subghz_decode_raw(sample, n, 433920000, 0, result, 8, &found, NULL, NULL));
    size_t a = find("CAME", "Key: 00 00 00 00 00 00 0A 35");
    size_t b = find("CAME", "Key: 00 00 00 00 00 00 0A 36");
    assert(a != b && result[a].frames == 2 && result[b].frames == 1);
    size_t collision = find("CAME", "Key: 00 00 00 00 00 00 0B 34");
    assert(collision != a && result[collision].frames == 1);
    assert(result[collision].decoded.hash == result[a].decoded.hash);
    assert(strstr(result[a].decoded.sub, "Frequency: 433920000"));
    assert(!result[a].decoded.rolling);
    n = 0;
    princeton(0x4C5A31);
    princeton(0x4C5A31);
    princeton(0x4C5A31);
    assert(flipper_subghz_decode_raw(sample, n, 315000000, 1, result, 8, &found, NULL, NULL));
    a = find("Princeton", "Key: 00 00 00 00 00 4C 5A 31");
    assert(result[a].frames == 2 && strstr(result[a].decoded.sub, "Frequency: 315000000"));
    assert(strstr(result[a].decoded.sub, "Preset: FuriHalSubGhzPresetOok270Async"));
    assert(strstr(result[a].decoded.text, "Sn:0x4C5A3 Btn:1"));
    n = 0;
    for (size_t i = 0; i < 256; i++) {
        sample[n++] = i % 2 ? -80 : 80;
    }
    assert(flipper_subghz_decode_raw(sample, n, 433920000, 0, result, 8, &found, NULL, NULL) && found == 0);
    assert(!flipper_subghz_decode_raw(sample, n, 433920000, 0, result, 8, &found, cancel, NULL));
    sample[0] = 0;
    assert(!flipper_subghz_decode_raw(sample, n, 433920000, 0, result, 8, &found, NULL, NULL));
    const char *k = "\nBit: 12\nKey: 00 00 00 00 00 00 0A 35\nTE: 320\n";
    assert(flipper_subghz_same_key(k, "\nBit: 12\nKey: 00 00 00 00 00 00 0A 35\nTE: 322\n"));
    assert(!flipper_subghz_same_key(k, "\nBit: 12\nKey: 00 00 00 00 00 00 0A 36\n"));
    assert(!flipper_subghz_same_key(k, "\nBit: 24\nKey: 00 00 00 00 00 00 0A 35\n"));
    puts("subghz_decode: known answers, distinct buttons, noise and cancellation passed");
    return 0;
}
