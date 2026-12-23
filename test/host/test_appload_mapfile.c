/* A layer's file (appload_mapfile.h). The expected bytes are written out by
 * hand from the format in appload_mapfile.c's header, so a writer and a
 * reader that share a mistake do not pass. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "appload_mapfile.h"

static int s_fail;

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        s_fail++;
    }
}

/* One point: 40.4168 N, 3.7038 W, heard at Unix time 1783717776. */
static const uint8_t FILE_ONE[] = {
    'A', 'E', 'M', 'P', 1, 0, 1, 0,     /* version 1, one point */
    0x40, 0x1D, 0x17, 0x18,             /* 404168000 */
    0x50, 0xD8, 0xCA, 0xFD,             /* -37038000 */
    0x90, 0x5F, 0x51, 0x6A, 0, 0, 0, 0, /* 1783717776 */
    0x65, 0x8A, 0xFF, 0,                /* 0xFF8A65 */
    3, 0, 0, 0,                         /* a car */
    8, 'N', '0', 'C', 'A', 'L', 'L', '-', '7',
    2, 'A', 'b',
    0,
    3, 'v', 0xC3, 0xAD,
    1, '1',
};

static os_map_point_t one(void)
{
    os_map_point_t p = {.lat = 40.4168, .lon = -3.7038, .heard = 1783717776, .color = 0xFF8A65, .symbol = OS_MAP_CAR};
    strcpy(p.id, "N0CALL-7");
    strcpy(p.name, "Ab");
    strcpy(p.via, "v\xC3\xAD");
    strcpy(p.detail, "1");
    return p;
}

static void text(const char *in, const char *want)
{
    char out[16];
    appload_map_text(in, strlen(in) + 1, out, sizeof out);
    check(want, strcmp(out, want) == 0);
}

int main(void)
{
    static uint8_t file[APPLOAD_MAPFILE_MAX];
    static os_map_point_t back[OS_MAP_POINTS_MAX];
    size_t kept = 0;
    os_map_point_t p = one();

    size_t n = appload_mapfile_encode(&p, 1, sizeof p, file, sizeof file, &kept);
    check("bytes written", n == sizeof FILE_ONE && kept == 1 && memcmp(file, FILE_ONE, n) == 0);
    check("one point read", appload_mapfile_decode(FILE_ONE, sizeof FILE_ONE, back, 1) == 1);
    check("its place", fabs(back[0].lat - 40.4168) < 1e-7 && fabs(back[0].lon + 3.7038) < 1e-7);
    check("its time, colour and symbol",
        back[0].heard == 1783717776 && back[0].color == 0xFF8A65 && back[0].symbol == OS_MAP_CAR);
    check("its text", !strcmp(back[0].id, "N0CALL-7") && !strcmp(back[0].name, "Ab") && !back[0].kind[0] &&
                          !strcmp(back[0].via, "v\xC3\xAD") && !strcmp(back[0].detail, "1"));

    /* Cut anywhere, it is nothing, and never read past its end (ASan). */
    for (size_t cut = 0; cut < sizeof FILE_ONE; cut++) {
        uint8_t *part = malloc(cut ? cut : 1);
        memcpy(part, FILE_ONE, cut);
        check("cut file", appload_mapfile_decode(part, cut, back, 1) == 0);
        free(part);
    }
    /* Any byte changed: no crash, and whatever comes out is well formed. */
    for (size_t i = 0; i < sizeof FILE_ONE; i++) {
        for (int v = 0; v < 256; v++) {
            uint8_t bad[sizeof FILE_ONE];
            memcpy(bad, FILE_ONE, sizeof bad);
            bad[i] = (uint8_t)v;
            if (appload_mapfile_decode(bad, sizeof bad, back, 1) == 1) {
                char again[sizeof back[0].detail];
                appload_map_text(back[0].name, sizeof back[0].name, again, sizeof again);
                check("in range", fabs(back[0].lat) <= 90 && fabs(back[0].lon) <= 180 && back[0].id[0] &&
                                      (unsigned)back[0].symbol <= OS_MAP_WARNING && !strcmp(again, back[0].name));
            }
        }
    }

    /* Left out: no id, no position, off the globe. */
    os_map_point_t some[5];
    for (int i = 0; i < 5; i++) {
        some[i] = one();
    }
    some[0].id[0] = '\0';
    some[1].lat = NAN;
    some[2].lon = 180.5;
    some[3].lat = -INFINITY;
    n = appload_mapfile_encode(some, 5, sizeof some[0], file, sizeof file, &kept);
    check("bad points left out", n == sizeof FILE_ONE && kept == 1 && memcmp(file, FILE_ONE, n) == 0);

    /* A buffer it does not fit in is refused, not cut. */
    for (size_t cap = 0; cap < sizeof FILE_ONE; cap++) {
        check("too small", appload_mapfile_encode(&p, 1, sizeof p, file, cap, &kept) == 0);
    }

    /* An app built against a longer point, and one that stops before `detail`. */
    struct {
        os_map_point_t p;
        char later[24];
    } longer[2] = {{.p = one()}, {.p = one()}};
    memset(longer[0].later, 0xEE, sizeof longer[0].later);
    n = appload_mapfile_encode(&longer[0].p, 2, sizeof longer[0], file, sizeof file, &kept);
    check("longer points", kept == 2 && appload_mapfile_decode(file, n, back, 2) == 2 &&
                               !strcmp(back[1].id, "N0CALL-7") && !strcmp(back[1].detail, "1"));
    n = appload_mapfile_encode(&p, 1, offsetof(os_map_point_t, detail), file, sizeof file, &kept);
    check("shorter points", kept == 1 && appload_mapfile_decode(file, n, back, 1) == 1 && !back[0].detail[0]);

    /* The most there can be fits. */
    static os_map_point_t full[OS_MAP_POINTS_MAX];
    for (int i = 0; i < OS_MAP_POINTS_MAX; i++) {
        full[i] = one();
        memset(full[i].id, 'i', sizeof full[i].id); /* not even terminated */
        memset(full[i].name, 'n', sizeof full[i].name);
        memset(full[i].kind, 'k', sizeof full[i].kind);
        memset(full[i].via, 'v', sizeof full[i].via);
        memset(full[i].detail, 'd', sizeof full[i].detail);
    }
    n = appload_mapfile_encode(full, OS_MAP_POINTS_MAX, sizeof full[0], file, sizeof file, &kept);
    check("a full layer", n && kept == OS_MAP_POINTS_MAX &&
                              appload_mapfile_decode(file, n, back, OS_MAP_POINTS_MAX) == OS_MAP_POINTS_MAX &&
                              strlen(back[511].detail) == sizeof back[0].detail - 1);

    text("ma\xC3\xB1" "ana", "ma\xC3\xB1" "ana");
    text("a\xE1" "b", "a?b");              /* Latin-1 */
    text("\xC3", "?");                     /* cut character */
    text("\xC0\x80x", "??x");              /* overlong NUL */
    text("\xED\xA0\x80", "???");           /* a surrogate */
    text("a\x01\x7F\nb", "a??\nb");        /* control characters */
    text("\xF0\x9F\x93\xA1!", "\xF0\x9F\x93\xA1!");
    text("12345678901234\xC3\xB1", "12345678901234"); /* no room for the whole character */

    printf("appload_mapfile: %s\n", s_fail ? "FAILED" : "ok");
    return s_fail ? 1 : 0;
}
