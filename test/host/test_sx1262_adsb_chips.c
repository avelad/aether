/* V1's SX1262 ADS-B receiver hands each decoded word to svc_adsb as LR2021
 * chips (components/board/sx1262_adsb_chips.h); adsb_from_chips() must take
 * every one back at offset 13, bit for bit. The words are read from stdin:
 * the reference words beside antirez's recordings (libraries/sx1262-adsb,
 * decoded by an RTL-SDR, not by this code) and "The 1090 MHz Riddle"'s
 * published DF17. The chip layout is checked against Mode S's own pulse
 * position rule: a 1 is "10", a 0 is "01".
 *
 * A word in a format svc_adsb does not read (bench-test's DF2s, from a test
 * transmitter: no aircraft sends one) is counted and skipped. It is dropped
 * the same way from either radio. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "adsb.h"
#include "sx1262_adsb_chips.h"

static int failures;

static bool any_known(void *ctx, uint32_t icao)
{
    (void)ctx;
    (void)icao;
    return true;
}

/* The formats adsb.c's accept() reads. */
static bool read_by_svc_adsb(int df)
{
    switch (df) {
    case 0:
    case 4:
    case 5:
    case 11:
    case 16:
    case 17:
    case 18:
    case 20:
    case 21:
        return true;
    default:
        return false;
    }
}

static int chip(const uint8_t *chips, int i)
{
    return (chips[i >> 3] >> (7 - (i & 7))) & 1;
}

static void check_layout(void)
{
    /* 0xA5 = 1010 0101, then zeros: the pulses land in the first or second
     * half of each bit cell, starting at chip 13. */
    const uint8_t word[7] = {0xA5};
    uint8_t chips[SX1262_ADSB_CHIP_BYTES];
    if (!sx1262_adsb_chips(word, 7, chips)) {
        printf("FAIL: a 56-bit word was refused\n");
        failures++;
        return;
    }
    static const char want[] = "0000000000000" "1001100101100110" "0101010101010101";
    for (int i = 0; want[i]; i++) {
        if (chip(chips, i) != want[i] - '0') {
            printf("FAIL: chip %d is %d, Mode S says %c\n", i, chip(chips, i), want[i]);
            failures++;
            return;
        }
    }
    for (int i = 13 + 2 * 56; i < SX1262_ADSB_CHIP_BYTES * 8; i++) {
        if (chip(chips, i)) {
            printf("FAIL: chip %d after a short reply is on\n", i);
            failures++;
            return;
        }
    }
    const uint8_t odd[9] = {0};
    if (sx1262_adsb_chips(odd, sizeof odd, chips)) {
        printf("FAIL: a 9-byte word was accepted\n");
        failures++;
    }
}

int main(void)
{
    check_layout();
    char line[128];
    int words = 0, skipped = 0;
    while (fgets(line, sizeof line, stdin)) {
        uint8_t word[14];
        size_t len = 0;
        unsigned v;
        for (const char *p = line; len < sizeof word && sscanf(p, "%2x", &v) == 1; p += 2) {
            word[len++] = (uint8_t)v;
        }
        if (!len) {
            continue;
        }
        if (!read_by_svc_adsb(word[0] >> 3)) {
            skipped++;
            continue;
        }
        uint8_t chips[SX1262_ADSB_CHIP_BYTES];
        adsb_frame_t f;
        uint32_t icao;
        int offset = -1;
        line[strcspn(line, "\r\n")] = 0;
        if (!sx1262_adsb_chips(word, len, chips) ||
            !adsb_from_chips(chips, sizeof chips, SX1262_ADSB_FIRST_CHIP, any_known, NULL, &f, &icao, &offset)) {
            printf("FAIL: %s did not come back\n", line);
            failures++;
        } else if (offset != SX1262_ADSB_FIRST_CHIP || f.nbits != len * 8 || memcmp(f.b, word, len)) {
            printf("FAIL: %s came back at offset %d as %u bits\n", line, offset, f.nbits);
            failures++;
        }
        words++;
    }
    printf("sx1262 adsb chips: %d words, %d in formats svc_adsb does not read, %d failures\n", words, skipped,
        failures);
    return failures || words == 0;
}
