/* Host test for the AIR's NMEA filter (components/board/board_nrf9151_nmea.c).
 * Build+run with test/host/run.sh.
 *
 * The wire format comes from its producers, not from the filter. LILYGO's
 * Serial Modem patch writes each sentence with
 *     urc_send_to(gnss_pipe, "\r\n#XGNSSNMEA: %.*s\r\n", len, nmea_str);
 * (Xinyuan-LilyGO/T-Display-K230-nRF9151, serial_modem_k230/patches/0001),
 * and the other lines are the ones Nordic's Serial Modem documents around
 * #XGNSS (ncs-serial-modem doc/app/at_gnss.rst: "#XGNSS: 1,1", "OK",
 * "#XGNSSPOS: ..."). The two sentences are the textbook GGA and RMC examples,
 * published with their decoded values: 12:35:19 UTC, 48 07.038' N,
 * 11 31.000' E, 545.4 m, 8 satellites, HDOP 0.9, 22.4 knots on 84.4 degrees,
 * 23 March 1994. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "board_nrf9151_nmea.h"
#include "svc_gnss.h"

static int fails;
#define CHECK(cond, msg)                 \
    do {                                 \
        if (!(cond)) {                   \
            printf("  FAIL: %s\n", msg); \
            fails++;                     \
        }                                \
    } while (0)
#define NEAR(a, b, eps) (fabs((double)(a) - (double)(b)) < (eps))

#define GGA "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47"
#define RMC "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A"

/* What the modem's UART carries around one fix: a command echo, its reply,
 * the status notification, the two sentences, the position notification. */
static const char WIRE[] =
    "AT#XGNSS=1,0,1\r\n"
    "\r\n#XGNSS: 1,1\r\n"
    "\r\nOK\r\n"
    "\r\n#XGNSSNMEA: " GGA
    "\r\n"
    "\r\n#XGNSSNMEA: " RMC
    "\r\n"
    "\r\n#XGNSSPOS: 48.117300,11.516667,545.400000,4.2,11.523,84.4,"
    "\"1994-03-23 12:35:19\"\r\n";

static const char EXPECT[] = GGA "\n" RMC "\n";

static void test_whole_stream(void)
{
    printf("whole stream: only the sentences, prefix stripped\n");
    board_nrf9151_nmea_t f;
    board_nrf9151_nmea_reset(&f);
    char out[512];
    size_t w = board_nrf9151_nmea_feed(&f, WIRE, sizeof WIRE - 1, out, sizeof out);
    CHECK(w == sizeof EXPECT - 1, "output length should be the two sentences");
    CHECK(w == sizeof EXPECT - 1 && memcmp(out, EXPECT, w) == 0, "output should be exactly GGA\\nRMC\\n");
}

static void test_every_split(void)
{
    printf("a read can end anywhere: every split point, and byte by byte\n");
    const size_t n = sizeof WIRE - 1;
    int bad = 0;
    for (size_t k = 0; k <= n; k++) {
        board_nrf9151_nmea_t f;
        board_nrf9151_nmea_reset(&f);
        char out[512];
        size_t w = board_nrf9151_nmea_feed(&f, WIRE, k, out, sizeof out);
        w += board_nrf9151_nmea_feed(&f, WIRE + k, n - k, out + w, sizeof out - w);
        if (w != sizeof EXPECT - 1 || memcmp(out, EXPECT, w) != 0) {
            bad++;
        }
    }
    CHECK(bad == 0, "every two-chunk split should give the same two sentences");

    board_nrf9151_nmea_t f;
    board_nrf9151_nmea_reset(&f);
    char out[512];
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        w += board_nrf9151_nmea_feed(&f, WIRE + i, 1, out + w, sizeof out - w);
    }
    CHECK(w == sizeof EXPECT - 1 && memcmp(out, EXPECT, w) == 0,
        "byte-by-byte feeding should give the same two sentences");
}

static void test_bare_sentence(void)
{
    printf("a sentence sent without the URC prefix still passes\n");
    static const char in[] = "OK\r\n" RMC "\r\n";
    board_nrf9151_nmea_t f;
    board_nrf9151_nmea_reset(&f);
    char out[256];
    size_t w = board_nrf9151_nmea_feed(&f, in, sizeof in - 1, out, sizeof out);
    CHECK(w == strlen(RMC) + 1 && memcmp(out, RMC "\n", w) == 0, "a bare $ line should pass unchanged");
}

static void test_overlong_line(void)
{
    printf("an overlong line is dropped whole; the next one passes\n");
    char in[400];
    size_t n = 0;
    memcpy(in + n, "#XGNSSNMEA: $GPGSV,", 19);
    n += 19;
    memset(in + n, '9', 200);
    n += 200;            /* longer than a line */
    memcpy(in + n, "\r\n", 2);
    n += 2;
    memcpy(in + n, "#XGNSSNMEA: " GGA "\r\n", 12 + strlen(GGA) + 2);
    n += 12 + strlen(GGA) + 2;
    board_nrf9151_nmea_t f;
    board_nrf9151_nmea_reset(&f);
    char out[512];
    size_t w = board_nrf9151_nmea_feed(&f, in, n, out, sizeof out);
    CHECK(w == strlen(GGA) + 1 && memcmp(out, GGA "\n", w) == 0,
        "only the GGA after the overlong line should come out");
}

static void test_reset_drops_partial(void)
{
    printf("reset forgets a cut sentence instead of gluing it to the next\n");
    static const char head[] = "\r\n#XGNSSNMEA: $GPRMC,1235";
    static const char tail[] =
        "19,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A\r\n"
        "\r\n#XGNSSNMEA: " GGA "\r\n";
    board_nrf9151_nmea_t f;
    board_nrf9151_nmea_reset(&f);
    char out[512];
    size_t w = board_nrf9151_nmea_feed(&f, head, sizeof head - 1, out, sizeof out);
    CHECK(w == 0, "a partial line should produce nothing yet");
    board_nrf9151_nmea_reset(&f);   /* an AT command took the rest of it */
    w = board_nrf9151_nmea_feed(&f, tail, sizeof tail - 1, out, sizeof out);
    CHECK(w == strlen(GGA) + 1 && memcmp(out, GGA "\n", w) == 0,
        "only the whole GGA should come out after the reset");
}

static void test_capacity(void)
{
    printf("a sentence that does not fit is dropped whole, nothing overruns\n");
    board_nrf9151_nmea_t f;
    board_nrf9151_nmea_reset(&f);
    char out[64 + 8];
    memset(out, 0x5a, sizeof out);
    /* GGA is 65 characters, 66 bytes with its newline: it cannot fit in 64. */
    size_t w = board_nrf9151_nmea_feed(&f, WIRE, sizeof WIRE - 1, out, 64);
    CHECK(w == 0, "neither sentence fits in 64 bytes");
    int guard_ok = 1;
    for (size_t i = 64; i < sizeof out; i++) {
        if (out[i] != 0x5a) {
            guard_ok = 0;
        }
    }
    CHECK(guard_ok, "nothing should be written past cap");
}

static void test_sizing_rule(void)
{
    printf("feeding cap - LINE_MAX at a time drops no sentence\n");
    /* Forty fixes back to back, read the way board_gps_read() reads them. */
    static char wire[40 * (sizeof WIRE)];
    size_t n = 0;
    for (int i = 0; i < 40; i++) {
        memcpy(wire + n, WIRE, sizeof WIRE - 1);
        n += sizeof WIRE - 1;
    }
    const size_t cap = 200;
    const size_t chunk = cap - BOARD_NRF9151_NMEA_LINE_MAX;
    board_nrf9151_nmea_t f;
    board_nrf9151_nmea_reset(&f);
    int lines = 0, bad = 0;
    for (size_t at = 0; at < n; at += chunk) {
        char out[200];
        const size_t take = n - at < chunk ? n - at : chunk;
        const size_t w = board_nrf9151_nmea_feed(&f, wire + at, take, out, cap);
        for (size_t i = 0; i < w; i++) {
            if (out[i] == '\n') {
                lines++;
            }
        }
        if (w > cap) {
            bad++;
        }
    }
    CHECK(bad == 0, "no call should report more than cap");
    CHECK(lines == 80, "all 80 sentences should come through");
}

static void test_through_parser(void)
{
    printf("what comes out is what svc_gnss's parser reads\n");
    board_nrf9151_nmea_t f;
    board_nrf9151_nmea_reset(&f);
    char out[512];
    size_t w = board_nrf9151_nmea_feed(&f, WIRE, sizeof WIRE - 1, out, sizeof out);
    gnss_parser_t *p = gnss_parser_create();
    gnss_parser_feed(p, out, w);
    gnss_state_t st;
    gnss_parser_state(p, &st);
    CHECK(st.valid, "RMC status A should be a valid fix");
    CHECK(NEAR(st.lat, 48.0 + 7.038 / 60.0, 1e-6), "latitude 48 07.038' N");
    CHECK(NEAR(st.lon, 11.0 + 31.0 / 60.0, 1e-6), "longitude 11 31.000' E");
    CHECK(NEAR(st.altitude_m, 545.4, 0.01), "altitude 545.4 m");
    CHECK(st.sats_used == 8, "8 satellites used");
    CHECK(NEAR(st.hdop, 0.9, 0.001), "HDOP 0.9");
    CHECK(NEAR(st.speed_kmh, 22.4 * 1.852, 0.01), "22.4 knots");
    CHECK(NEAR(st.course_deg, 84.4, 0.01), "course 84.4");
    CHECK(st.hour == 12 && st.minute == 35 && st.second == 19, "12:35:19 UTC");
    CHECK(st.day == 23 && st.month == 3, "23 March");
    gnss_parser_destroy(p);
}

int main(void)
{
    test_whole_stream();
    test_every_split();
    test_bare_sentence();
    test_overlong_line();
    test_reset_drops_partial();
    test_capacity();
    test_sizing_rule();
    test_through_parser();
    if (fails) {
        printf("nrf9151 nmea: %d FAILED\n", fails);
        return 1;
    }
    printf("nrf9151 nmea: all passed\n");
    return 0;
}
