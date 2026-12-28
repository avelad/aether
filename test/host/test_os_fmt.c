/* os_fmt's figures against the way each language writes them: the expected
 * strings are typed in by hand, never taken from the code's output. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "os_fmt.h"
#include "os_i18n.h"

static os_lang_t s_lang;
static int s_failed;

os_lang_t os_i18n_lang(void)
{
    return s_lang;
}

#define CHECK(want, call)                                               \
    do {                                                                \
        char b[64];                                                     \
        call;                                                           \
        if (strcmp(b, want) != 0) {                                     \
            printf("line %d: \"%s\", not \"%s\"\n", __LINE__, b, want); \
            s_failed++;                                                 \
        }                                                               \
    } while (0)
#define B b, sizeof b

int main(void)
{
    s_lang = OS_LANG_ES;
    CHECK("21,4", os_fmt_num(B, 21.4, 0, 1));
    CHECK("21", os_fmt_num(B, 21.0, 0, 1));
    CHECK("21,0", os_fmt_num(B, 21.0, 1, 1));
    CHECK("100", os_fmt_num(B, 100, 0, 0));
    CHECK("0", os_fmt_num(B, -0.04, 0, 1));
    CHECK("0,0", os_fmt_num(B, -0.04, 1, 1));
    CHECK("-0,1", os_fmt_num(B, -0.06, 0, 1));
    CHECK("—", os_fmt_num(B, NAN, 0, 1));
    CHECK("—", os_fmt_num(B, 1e300, 0, 1));
    CHECK("-67 dBm", os_fmt_dbm(B, -66.6));
    CHECK("0 dBm", os_fmt_dbm(B, -0.2));
    CHECK("87 %", os_fmt_percent(B, 87, 0));
    CHECK("4,25 %", os_fmt_percent(B, 4.25, 2));
    CHECK("433,92 MHz", os_fmt_mhz(B, 433920000u, 0, 3));
    CHECK("433,920 MHz", os_fmt_mhz(B, 433920000u, 3, 4));
    CHECK("439,9125 MHz", os_fmt_mhz(B, 439912500u, 3, 4));
    CHECK("2416 MHz", os_fmt_mhz(B, 2416000000u, 0, 3));
    CHECK("7 m", os_fmt_distance(B, 7.2));
    CHECK("850 m", os_fmt_distance(B, 846));
    CHECK("990 m", os_fmt_distance(B, 994.9));
    CHECK("1,0 km", os_fmt_distance(B, 995));
    CHECK("9,9 km", os_fmt_distance(B, 9949));
    CHECK("10 km", os_fmt_distance(B, 9950));
    CHECK("40,41678; -3,70379", os_fmt_coords(B, 40.41678, -3.70379, 5));
    CHECK("0 B", os_fmt_bytes(B, 0));
    CHECK("1023 B", os_fmt_bytes(B, 1023));
    CHECK("18 kB", os_fmt_bytes(B, 18 * 1024));
    CHECK("1,0 MB", os_fmt_bytes(B, 1024 * 1024 - 1));
    CHECK("1,5 MB", os_fmt_bytes(B, 1536 * 1024));
    CHECK("1,0 GB", os_fmt_bytes(B, 1024ull * 1024 * 1024 - 1));
    CHECK("2,8 GB", os_fmt_bytes(B, (uint64_t)(2.8 * 1024 * 1024 * 1024)));
    CHECK("59 s", os_fmt_span(B, 59));
    CHECK("1 min", os_fmt_span(B, 60));
    CHECK("59 min", os_fmt_span(B, 3599));
    CHECK("23 h", os_fmt_span(B, 86399));
    CHECK("1 día", os_fmt_span(B, 86400));
    CHECK("3 días", os_fmt_span(B, 3 * 86400 + 5));
    CHECK("ahora", os_fmt_ago(B, 0));
    CHECK("ahora", os_fmt_ago(B, 4));
    CHECK("hace 5 s", os_fmt_ago(B, 5));
    CHECK("hace 3 días", os_fmt_ago(B, 3 * 86400));
    CHECK("—", os_fmt_ago(B, -1));

    CHECK("1,2 de 4,8 MB · 350 kB/s · quedan 11 s", os_fmt_transfer(B, 1258291, 5033165, 350 * 1024));
    CHECK("240 de 601 kB", os_fmt_transfer(B, 240 * 1024, 601 * 1024, 0));
    CHECK("1,2 MB · 350 kB/s", os_fmt_transfer(B, 1258291, 0, 350 * 1024));
    CHECK("7,2 de 7,2 MB · 1,0 MB/s", os_fmt_transfer(B, 7549747, 7549747, 1024 * 1024));
    CHECK("0,0 de 7,2 MB · 20 kB/s · quedan 6 min", os_fmt_transfer(B, 0, 7549747, 20 * 1024));
    CHECK("12 de 300 B", os_fmt_transfer(B, 12, 300, 0));

    s_lang = OS_LANG_EN;
    CHECK("1.2 of 4.8 MB · 350 kB/s · 11 s left", os_fmt_transfer(B, 1258291, 5033165, 350 * 1024));
    CHECK("40.4168, -3.7038", os_fmt_coords(B, 40.41678, -3.70379, 4));
    CHECK("1.4 MB", os_fmt_bytes(B, 1468006));
    CHECK("87%", os_fmt_percent(B, 87, 0));
    CHECK("2 min ago", os_fmt_ago(B, 125));
    CHECK("1 day ago", os_fmt_ago(B, 90000));
    s_lang = OS_LANG_FR;
    CHECK("il y a 2 min", os_fmt_ago(B, 125));
    CHECK("87 %", os_fmt_percent(B, 87, 0));
    s_lang = OS_LANG_DE;
    CHECK("3 Tage", os_fmt_span(B, 3 * 86400));
    CHECK("vor 3 Tagen", os_fmt_ago(B, 3 * 86400));
    s_lang = OS_LANG_IT;
    CHECK("2 h fa", os_fmt_ago(B, 7200));
    s_lang = OS_LANG_PT;
    CHECK("há 1 dia", os_fmt_ago(B, 86400));

    os_fmt_rate_t r = {0};
    const uint32_t first = os_fmt_rate(&r, 1000, 5000000);
    const uint32_t early = os_fmt_rate(&r, 90000, 5500000);
    const uint32_t full = os_fmt_rate(&r, 401000, 7000000); /* 400,000 bytes in two seconds */
    const uint32_t stalled = os_fmt_rate(&r, 401000, 8000000);
    if (first != 0 || early != 0 || full != 200000 || stalled != 0) {
        printf("os_fmt_rate: %u %u %u %u\n", (unsigned)first, (unsigned)early, (unsigned)full,
            (unsigned)stalled);
        s_failed++;
    }

    char tiny[4];
    os_fmt_dbm(tiny, sizeof tiny, -100);
    if (strcmp(tiny, "-10") != 0) {
        s_failed++;
    }
    printf("os_fmt: %s\n", s_failed ? "FAILED" : "ok");
    return s_failed != 0;
}
