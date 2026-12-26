/* The broadcast FM receiver (components/os_fm): sound, pilot and RDS.
 *
 * The reference is the standard: check words against IEC 62106's own
 * parity-check matrix and syndromes, the sound against the tone that was sent,
 * and whole stations from sim/fm_air.c, an encoder written apart from the
 * decoder. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fm_air.h"
#include "fm_demod.h"
#include "fm_rds.h"

#define CHECK(c)                                               \
    do {                                                       \
        if (!(c)) {                                            \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); \
            s_bad++;                                           \
        }                                                      \
    } while (0)

static int s_bad;
static fm_demod_t s_d;
static fm_rds_t s_r;
static int16_t s_audio[48000 * 40];
static int16_t s_bits[FM_RDS_MAX(5000)];

/* IEC 62106, annex B: the matrix a received block is multiplied by, and what
 * each offset word leaves. */
static void test_check_words(void)
{
    static const uint16_t H[26] = {0x200, 0x100, 0x080, 0x040, 0x020, 0x010, 0x008, 0x004, 0x002, 0x001,
        0x2DC, 0x16E, 0x0B7, 0x287, 0x39F, 0x313, 0x355, 0x376, 0x1BB, 0x201, 0x3DC, 0x1EE, 0x0F7, 0x2A7,
        0x38F, 0x31B};
    static const uint16_t SYNDROME[4] = {0x3D8, 0x3D4, 0x25C, 0x258};
    for (uint32_t data = 0; data < 65536; data += 251) {
        for (int k = 0; k < 4; k++) {
            const uint32_t w = fm_air_block((uint16_t)data, k);
            uint16_t s = 0;
            for (int i = 0; i < 26; i++) {
                s ^= (w >> (25 - i) & 1) ? H[i] : 0;
            }
            CHECK(s == SYNDROME[k]);
        }
    }
}

static void listen(const fm_air_station_t *st, int n, uint32_t hz, float noise, float seconds)
{
    fm_air_t air = {.stations = st, .n = n, .noise = noise, .seed = 1};
    fm_air_tune(&air, hz);
    fm_demod_reset(&s_d);
    fm_rds_reset(&s_r);
    s_d.audio = s_audio;
    s_d.audio_cap = sizeof s_audio / sizeof s_audio[0];
    s_d.audio_n = 0;
    s_d.rds = s_bits;
    s_d.rds_cap = sizeof s_bits / sizeof s_bits[0];
    static int8_t iq[5000];
    size_t left = (size_t)(seconds * FM_AIR_RATE);
    uint32_t seed = 7;
    while (left) {
        seed = seed * 1103515245u + 12345u;
        size_t k = (seed >> 16) % 2400 + 1; /* any length: the ring wraps where it likes */
        k = k < left ? k : left;
        fm_air_read(&air, iq, k);
        s_d.rds_n = 0;
        fm_demod_run(&s_d, iq, 2 * k);
        fm_rds_run(&s_r, s_bits, s_d.rds_n);
        left -= k;
    }
}

/* The amplitude of `hz` in the sound's last second. */
static float tone(float hz)
{
    const int16_t *p = s_audio + s_d.audio_n - 48000;
    double c = 0;
    double s = 0;
    for (int i = 0; i < 48000; i++) {
        const double a = 2 * 3.14159265358979 * hz * i / 48000;
        c += p[i] * cos(a);
        s += p[i] * sin(a);
    }
    return (float)(2 * sqrt(c * c + s * s) / 48000);
}

static void test_sound(void)
{
    /* 0.24 of 75 kHz at 1 kHz: after 50 us of de-emphasis, 0.954 of it. */
    const fm_air_station_t st = {
        .hz = 97700000, .amplitude = 60, .tone_hz = 1000, .pi = 0x1234, .names = {"TEST    "}};
    listen(&st, 1, 97700000, 0.5f, 3);
    CHECK(fabsf((float)s_d.audio_n - 3 * 48000) < 200);
    const float want = 0.24f * 0.954f * 0.8f * 32767;
    CHECK(fabsf(tone(1000) / want - 1) < 0.03f);
    CHECK(tone(2000) < want / 300);  /* harmonics */
    CHECK(tone(3000) < want / 300);
    CHECK(tone(19000) < want / 300); /* the pilot stays out of the sound */
    CHECK(fm_demod_pilot_db(&s_d) > 25);
    CHECK(fabsf(fm_demod_offset_hz(&s_d)) < 2000);

    /* A step beside it, half the station falls outside: well past the 50 kHz
     * the search accepts, on the right side. */
    listen(&st, 1, 97800000, 0.5f, 0.5f);
    CHECK(fm_demod_offset_hz(&s_d) < -60000);
    listen(&st, 1, 98500000, 20, 0.5f); /* nothing there */
    CHECK(fm_demod_pilot_db(&s_d) < 7);
    const fm_air_station_t mono = {.hz = 97700000, .amplitude = 60, .tone_hz = 1000, .mono = true};
    listen(&mono, 1, 97700000, 0.5f, 2);
    CHECK(fabsf(tone(1000) / want - 1) < 0.03f);
    CHECK(fm_demod_pilot_db(&s_d) < 10);
}

static void test_stations(void)
{
    const fm_air_station_t plain = {.hz = 97700000,
        .amplitude = 60,
        .tone_hz = 440,
        .pi = 0xE123,
        .pty = 10,
        .names = {"RADIO 1 "},
        .text =
            "Canci\x86n de ma\x9A"
            "ana"};
    listen(&plain, 1, 97700000, 1, 8);
    CHECK(!strcmp(s_r.name, "RADIO 1"));
    CHECK(!strcmp(s_r.text, "Canción de mañana"));
    CHECK(s_r.pi_known && s_r.pi == 0xE123);
    CHECK(s_r.pty == 10);
    CHECK(s_r.blocks_ok > s_r.blocks_all * 97 / 100);

    /* A clock 135 ppm off, the worst heard on the air, either way. */
    for (int sign = -1; sign <= 1; sign += 2) {
        fm_air_station_t off = plain;
        off.ppm = 135.0f * (float)sign;
        listen(&off, 1, 97700000, 1, 10);
        CHECK(!strcmp(s_r.name, "RADIO 1"));
        CHECK(s_r.blocks_ok > s_r.blocks_all * 90 / 100);
    }

    /* Noisy: fewer blocks, and still no wrong letter. */
    listen(&plain, 1, 97700000, 16, 25);
    CHECK(s_r.blocks_ok < s_r.blocks_all * 95 / 100);
    CHECK(!strcmp(s_r.name, "RADIO 1"));

    /* Nothing but noise says nothing. */
    listen(&plain, 1, 99000000, 30, 25);
    CHECK(!s_r.name[0] && !s_r.text[0] && !s_r.pi_known && s_r.pty == -1);

    /* A name in three parts becomes one, in the order of its text. */
    const fm_air_station_t turning = {.hz = 97700000,
        .amplitude = 60,
        .tone_hz = 440,
        .pi = 0xE124,
        .pty = 0,
        .names = {" CLARA  ", "DEL MAR ", " NOCHE  "},
        .text = "NOCHE CLARA DEL MAR"};
    listen(&turning, 1, 97700000, 1, 30);
    CHECK(!strcmp(s_r.name, "NOCHE CLARA DEL MAR"));
}

static void group(uint16_t pi, uint16_t b, uint16_t c, uint16_t d, int times)
{
    const uint16_t g[4] = {pi, b, c, d};
    while (times--) {
        fm_rds_group(&s_r, g, 15);
    }
}

static void name(const char *n, int times)
{
    while (times--) {
        for (int i = 0; i < 4; i++) {
            group(0xE001, (uint16_t)(1u << 10 | i), 0,
                (uint16_t)((uint8_t)n[2 * i] << 8 | (uint8_t)n[2 * i + 1]), 1);
        }
    }
}

static void test_groups(void)
{
    char out[16];
    /* From the basic set's table. */
    CHECK(fm_rds_utf8(out, sizeof out, "\x8A\x9A\xAB", 3) == 5);
    CHECK(!strcmp(out, "Ññ$"));
    fm_rds_utf8(out, sizeof out, "\xA9\xBB", 2);
    CHECK(!strcmp(out, "€°"));
    fm_rds_utf8(out, sizeof out, "\xCC\xDB", 2); /* no such letters in the fonts */
    CHECK(!strcmp(out, "Sc"));
    fm_rds_utf8(out, 4, "\xA9\xA9", 2); /* never half a character */
    CHECK(!strcmp(out, "€"));

    /* A name needs hearing twice. */
    fm_rds_reset(&s_r);
    name("KANAL 5 ", 1);
    CHECK(!s_r.name[0]);
    name("KANAL 5 ", 1);
    CHECK(!strcmp(s_r.name, "KANAL 5"));
    /* Another programme on the frequency takes its place. */
    group(0xE777, 1u << 10 | 4u << 5, 0, 0x2020, 3);
    CHECK(!s_r.name[0] && s_r.pi == 0xE777);

    /* A text that scrolls through the name does not become a sentence. */
    fm_rds_reset(&s_r);
    static const char *const SCROLL[8] = {
        "TODA LA ", "ODA LA M", "DA LA MU", "A LA MUS", " LA MUSI", "LA MUSIC", "A MUSICA", " MUSICA "};
    for (int k = 0; k < 3; k++) {
        for (int i = 0; i < 8; i++) {
            name(SCROLL[i], 2);
        }
    }
    CHECK(strlen(s_r.name) <= 8);

    /* A text without its carriage return, and a new one under the same flag. */
    fm_rds_reset(&s_r);
    for (int k = 0; k < 3; k++) {
        group(0xE001, 2u << 12 | 0, 0x4162, 0x6364, 1);
        group(0xE001, 2u << 12 | 1, 0x6566, 0x2020, 1);
    }
    CHECK(!strcmp(s_r.text, "Abcdef"));
    group(0xE001, 2u << 12 | 0, 0x5A5A, 0x0D20, 1);
    CHECK(!strcmp(s_r.text, "ZZ"));
    group(0xE001, 2u << 12 | 1u << 4 | 0, 0x2020, 0x0D20, 1); /* blank: gone */
    CHECK(!s_r.text[0]);
}

int main(void)
{
    CHECK(fm_demod_init(&s_d));
    fm_rds_init(&s_r);
    test_check_words();
    test_sound();
    test_stations();
    test_groups();
    printf("fm: %s\n", s_bad ? "FAILED" : "ok");
    return s_bad ? 1 : 0;
}
