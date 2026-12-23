/*
 * apps/aprs's packet decoder and the store it keeps what it hears in.
 *
 * Expectations are other people's: the packets and values of the tests of
 * Ham::APRS::FAP (github.com/hessu/perl-aprs-fap, the parser behind aprs.fi),
 * with their callsigns replaced, the examples of the APRS frequency format
 * (aprs.org/info/freqspec.txt) and its tone table, and a few laid out by hand
 * from APRS 1.0.1. No callsign here was heard on the air.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aprs_packet.h"
#include "aprs_store.h"

static int s_failures;

static void check(const char *what, long long got, long long want)
{
    if (got != want) {
        printf("FAIL %s: got %lld, want %lld\n", what, got, want);
        s_failures++;
    }
}

static void near_to(const char *what, double got, double want, double tolerance)
{
    if (!(fabs(got - want) <= tolerance)) {
        printf("FAIL %s: got %.6f, want %.6f\n", what, got, want);
        s_failures++;
    }
}

static void same(const char *what, const char *got, const char *want)
{
    if (strcmp(got, want) != 0) {
        printf("FAIL %s: got \"%s\", want \"%s\"\n", what, got, want);
        s_failures++;
    }
}

static bool parse_n(const char *text, size_t n, aprs_packet_t *p)
{
    /* On the heap and exactly as long, so a read past it is caught. */
    uint8_t *b = malloc(n + 3);
    b[0] = '<';
    b[1] = 0xFF;
    b[2] = 0x01;
    memcpy(b + 3, text, n);
    const bool ok = aprs_parse(b, n + 3, p);
    free(b);
    return ok;
}

static aprs_packet_t parse(const char *text)
{
    aprs_packet_t p;
    if (!parse_n(text, strlen(text), &p)) {
        printf("FAIL not read: %s\n", text);
        s_failures++;
    }
    return p;
}

static void positions(void)
{
    aprs_packet_t p = parse("N0CALL-1>BEACON,N0CALL-2*,WIDE:!6028.51N/02505.68E#PHG7220/RELAY,WIDE, Jarvenpaa");
    check("plain: kind", p.kind, APRS_POSITION);
    near_to("plain: latitude", p.lat, 60.4752, 5e-5);
    near_to("plain: longitude", p.lon, 25.0947, 5e-5);
    same("plain: comment", p.comment, "RELAY,WIDE, Jarvenpaa");
    same("plain: relay", p.relay, "N0CALL-2");
    check("plain: a digipeater", aprs_symbol(p.table, p.code), APRS_SYM_DIGI);

    p = parse("N0CALL>APRS:!6028.51S/02505.68W#");
    near_to("south", p.lat, -60.4752, 5e-5);
    near_to("west", p.lon, -25.0947, 5e-5);
    p = parse("N0CALL>APRS:!602 .  S/0250 .  W#PHG7220");
    near_to("blurred: latitude", p.lat, -60.4167, 5e-5);
    near_to("blurred: longitude", p.lon, -25.0833, 5e-5);
    p = parse("N0CALL>APRS:!60  .  S/025  .  W#");
    near_to("blurred more: latitude", p.lat, -60.5, 5e-5);
    near_to("blurred more: longitude", p.lon, -25.5, 5e-5);

    p = parse("N0CALL-9>APOTC1,WIDE2-2:/180000z0609.31S/10642.85E>058/010/A=000079 13.8V 15CMobile Tracker");
    near_to("with a time: latitude", p.lat, -6.15517, 5e-6);
    near_to("with a time: longitude", p.lon, 106.71417, 5e-6);
    near_to("altitude", p.alt_m, 24.0792, 1e-3);
    near_to("speed", p.speed_kmh, 18.52, 1e-3);
    check("course", p.course, 58);
    check("battery", p.batt_mv, 13800);
    same("comment without them", p.comment, "13.8V 15CMobile Tracker");
    p = parse("N0CALL-9>APOTC1:/180000z0609.31S/10642.85E>058/010/A=-00079 13.8V");
    near_to("negative altitude", p.alt_m, -24.0792, 1e-3);

    p = parse("N0CALL>APZMDR,N0CALL-1*,WIDE2-1:!6253.52N/02739.47E>036/010/A=000465 |!!!!!!!!!!!!!!|");
    near_to("moving: latitude", p.lat, 62.8920, 5e-5);
    near_to("moving: altitude", p.alt_m, 141.732, 1e-3);
    same("telemetry is no comment", p.comment, "");
    check("a car", aprs_symbol(p.table, p.code), APRS_SYM_CAR);

    p = parse("N0CALL-15>APRS:!I0-X;T_Wv&{-Aigate testing");
    near_to("packed: latitude", p.lat, 60.0520, 5e-5);
    near_to("packed: longitude", p.lon, 24.5045, 5e-5);
    same("packed: comment", p.comment, "igate testing");
    check("packed: a gateway", aprs_symbol(p.table, p.code), APRS_SYM_IGATE);
    check("packed: not moving", p.has & APRS_HAS_MOVE, 0);
    p = parse("N0CALL-10>APZMDR,WIDE3-2:!//zPHTfVv>!V_ Tero, Green Volvo|!!!!!!!!!!!!!!|");
    near_to("packed, moving: latitude", p.lat, 60.3582, 5e-5);
    near_to("packed, moving: longitude", p.lon, 24.8084, 5e-5);
    near_to("packed, moving: speed", p.speed_kmh, 107.57, 0.01);
    check("packed, moving: course", p.course, 360);
    same("packed, moving: comment", p.comment, "Tero, Green Volvo");
    check("too short for a packed one", parse("N0CALL>APWW05:@075111h/@@.Y:*lol ").kind, APRS_OTHER);

    p = parse("N0CALL-15>APOT02,WIDE1-1:/102033h4133.03NX09029.49Wv204/000!W33! 12.3V 21C/A=000665");
    near_to("!W33!: latitude", p.lat, 41.55055, 5e-6);
    near_to("!W33!: longitude", p.lon, -90.49155, 5e-6);
    same("!W33!: comment", p.comment, "12.3V 21C");
    p = parse("N0CALL-9>APZMDR,WIDE2-2:!/0(yiTc5y>{2O http://aprs.fi/!w11!");
    near_to("!w11!: latitude", p.lat, 60.15273, 5e-6);
    near_to("!w11!: longitude", p.lon, 24.66222, 5e-6);
    same("!w11!: comment", p.comment, "http://aprs.fi/");
}

static void mic_e(void)
{
    aprs_packet_t p = parse("N0CALL-13>SX15S6:'I',l \x1C>/]");
    near_to("Mic-E still: latitude", p.lat, -38.2560, 5e-5);
    near_to("Mic-E still: longitude", p.lon, 145.1860, 5e-5);
    near_to("Mic-E still: speed", p.speed_kmh, 0, 1e-6);
    p = parse("N0CALL-2>TQ4W2V,WIDE2-1:`c51!f?>/]\"3x}=");
    near_to("Mic-E: latitude", p.lat, 41.7877, 5e-5);
    near_to("Mic-E: longitude", p.lon, -71.4202, 5e-5);
    near_to("Mic-E: speed", p.speed_kmh, 105.56, 0.01);
    check("Mic-E: course", p.course, 35);
    near_to("Mic-E: altitude", p.alt_m, 6, 1e-3);
    same("Mic-E: comment", p.comment, "]=");
    p = parse("N0CALL-9>VP1U88,TRACE2-2:'5'9\"^Rj/]\"4-}Foo !w66!Bar");
    near_to("Mic-E !w66!: latitude", p.lat, 60.26471, 5e-6);
    near_to("Mic-E !w66!: longitude", p.lon, 25.18821, 5e-6);
    check("Mic-E without a symbol table", parse("N0CALL-4>5U2V08:`'O<l!{,,\"4R}").kind, APRS_OTHER);
}

static void weather(void)
{
    aprs_packet_t p = parse("N0CALL-1>BEACON,WIDE2-1:=6030.35N/02443.91E_150/002g004t039r001P002p004h00b10125XRSW");
    check("weather: a station of it", aprs_symbol(p.table, p.code), APRS_SYM_WEATHER);
    check("weather: wind from", p.wind_dir, 150);
    near_to("weather: wind", p.wind_kmh / 3.6, 0.9, 0.05);
    near_to("weather: gusts", p.gust_kmh / 3.6, 1.8, 0.05);
    near_to("weather: temperature", p.temp_c, 3.9, 0.05);
    check("weather: humidity", p.humidity, 100);
    near_to("weather: pressure", p.press_hpa, 1012.5, 0.01);
    near_to("weather: rain in a day", p.rain24_mm, 1.0, 0.05);
    near_to("weather: rain in an hour", p.rain1_mm, 0.3, 0.05);
    check("weather: does not move", p.has & APRS_HAS_MOVE, 0);
    p = parse("N0CALL>APU25N:@011241z3558.58N/13629.67E_068/001g001t033r000p020P020b09860h98Oregon WMR100N");
    near_to("weather, other order: pressure", p.press_hpa, 986.0, 0.01);
    check("weather, other order: humidity", p.humidity, 98);
    same("weather, other order: comment", p.comment, "Oregon WMR100N");
    p = parse("N0CALL>APJLSX:@061750z3849.10N/07725.10W_.../...g...t...r008p011P011b.....h..");
    check("weather with gaps", p.has & APRS_WEATHER_BITS, APRS_HAS_RAIN1 | APRS_HAS_RAIN24);
    near_to("weather with gaps: rain", p.rain1_mm, 2.0, 0.05);
    p = parse("N0CALL-2>APU25N,WIDE2-2:@011444z/:JF!T/W-_e!bg001t054r000p010P010h65b10073WS 2300");
    near_to("weather, packed: temperature", p.temp_c, 12.2, 0.05);
    near_to("weather, packed: pressure", p.press_hpa, 1007.3, 0.01);
    same("weather, packed: comment", p.comment, "WS 2300");
    p = parse("N0CALL>APU25N:_12032359c180s001g002t033r010p040P080b09860h98Os010L500");
    check("weather alone: kind", p.kind, APRS_WEATHER);
    check("weather alone: wind from", p.wind_dir, 180);
    near_to("weather alone: wind", p.wind_kmh / 3.6, 0.4, 0.05);
    near_to("weather alone: rain in a day", p.rain24_mm, 10.2, 0.05);
    check("weather alone: no position", p.has & APRS_HAS_POS, 0);
    p = parse("N0CALL>APRS:=3851.38N/09908.75W_Home of N0CALL");
    check("a weather symbol and no weather", p.has, APRS_HAS_POS);
}

static void objects(void)
{
    aprs_packet_t p = parse("N0CALL-1>APRS:;SRAL HQ  *100927zS0%E/Th4_a  AKaupinmaenpolku9,open M-Th12-17,F12-14 lcl");
    check("object: kind", p.kind, APRS_OBJECT);
    same("object: name", p.name, "SRAL HQ");
    same("object: author", p.from, "N0CALL-1");
    near_to("object: latitude", p.lat, 60.2305, 5e-5);
    near_to("object: longitude", p.lon, 24.8790, 5e-5);
    same("object: comment", p.comment, "Kaupinmaenpolku9,open M-Th12-17,F12-14 lcl");
    p = parse("N0CALL-1>APRS:;LEADER   *092345z4903.50N/07201.75W>088/036");
    near_to("object: west", p.lon, -72.0292, 5e-5);
    check("object: alive", p.killed, false);
    check("object: gone", parse("N0CALL-1>APRS:;LEADER   _092345z4903.50N/07201.75W>088/036").killed, true);
    check("object broken", parse("N0CALL-1>APRS:;SRAL HQ *110507zS0%E/Th4_a AKaupinmaenpolku9").kind, APRS_OTHER);
    p = parse("N0CALL-1>APRS:)AID #2!4903.50N/07201.75WA");
    check("item: kind", p.kind, APRS_OBJECT);
    same("item: name", p.name, "AID #2");
}

static void other_kinds(void)
{
    aprs_packet_t p = parse("N0CALL-14>APU25N,WIDE2-2:>101205z>>Nashville,TN>>Toronto,ON");
    check("status: kind", p.kind, APRS_STATUS);
    same("status: text", p.comment, ">>Nashville,TN>>Toronto,ON");
    check("message", parse("N0CALL>APRS::N0CALL-9 :Hello{001").kind, APRS_MESSAGE);
    check("telemetry", parse("N0CALL>APRS:T#005,199,000,255,073,123,01101001").kind, APRS_OTHER);
}

static void frequencies(void)
{
    /* freqspec's examples, on a fixed station's comment. */
    static const struct {
        const char *text;
        uint32_t hz;
        aprs_tone_t tone;
        uint16_t tone_x10;
        bool shift;
        int32_t shift_hz;
        double range_km;
    } T[] = {
        {"146.52 MHz Enroute Alabama", 146520000, APRS_TONE_UNKNOWN, 0, false, 0, 0},
        {"146.82 MHz T107 AARC Repeater", 146820000, APRS_TONE_CTCSS, 1072, false, 0, 0},
        {"146.835MHz C107 R25m AARC", 146835000, APRS_TONE_CTCSS, 1072, false, 0, 40.2336},
        {"146.805MHz D256 R25k Repeater", 146805000, APRS_TONE_DCS, 256, false, 0, 25},
        {"146.40 MHz T067 +100 Repeater", 146400000, APRS_TONE_CTCSS, 670, true, 1000000, 0},
        {"442.440MHz T107 -500 Repeater", 442440000, APRS_TONE_CTCSS, 1072, true, -5000000, 0},
        {"145.500MHz Toff -000", 145500000, APRS_TONE_OFF, 0, true, 0, 0},
        {"145.500MHz 1750 -060", 145500000, APRS_TONE_1750, 0, true, -600000, 0},
        {"145.500mhz t079", 145500000, APRS_TONE_CTCSS, 797, false, 0, 0},
    };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) {
        char s[128];
        snprintf(s, sizeof s, "N0CALL>APRS:!4903.50N/07201.75Wr%s", T[i].text);
        const aprs_packet_t p = parse(s);
        check(T[i].text, p.freq_hz, T[i].hz);
        check(T[i].text, p.tone, T[i].tone);
        check(T[i].text, p.tone_x10, T[i].tone_x10);
        check(T[i].text, (p.has & APRS_HAS_SHIFT) != 0, T[i].shift);
        check(T[i].text, p.shift_hz, T[i].shift_hz);
        near_to(T[i].text, p.range_km, T[i].range_km, 1e-3);
    }
    /* After the seven bytes that can come first, with a delimiter or not. */
    static const char *const AFTER[] = {"088/036/146.520MHz", "PHG7220/146.520MHz", "PHG7220146.520MHz", "088/036146.520MHz"};
    for (size_t i = 0; i < sizeof AFTER / sizeof AFTER[0]; i++) {
        char s[128];
        snprintf(s, sizeof s, "N0CALL>APRS:!4903.50N/07201.75W>%s", AFTER[i]);
        const aprs_packet_t p = parse(s);
        check(AFTER[i], p.freq_hz, 146520000);
        check("a car that says where it listens is no repeater", aprs_is_repeater(&p), false);
    }
    aprs_packet_t p = parse("N0CALL-1>APRS:;145.600-R*111111z4027.00N/00346.00WrT088 -060 R40k");
    check("named after it: frequency", p.freq_hz, 145600000);
    check("named after it: shift", p.shift_hz, -600000);
    check("named after it: tone", p.tone_x10, 885);
    check("named after it: FM", p.mode, APRS_MODE_FM);
    check("named after it: a repeater", aprs_is_repeater(&p), true);
    /* As D-Star gateways write it, inside another station's packet. */
    p = parse("N0CALL-10>APLRG1,N0CALL-10*:}N0CALL-3>APDG01,TCPIP,N0CALL-10*:;REP-DEMO *230824z4026.10ND00342.00Wa"
              "RNG0001/A=000010 70cm Voice (D-Star) 438.20000MHz -7.6000MHz");
    same("gateway: name", p.name, "REP-DEMO");
    same("gateway: author", p.from, "N0CALL-3");
    same("gateway: relay", p.relay, "N0CALL-10");
    check("gateway: frequency", p.freq_hz, 438200000);
    check("gateway: shift", p.shift_hz, -7600000);
    check("gateway: D-Star", p.mode, APRS_MODE_DSTAR);
    check("gateway: tone not told", p.tone, APRS_TONE_UNKNOWN);
    near_to("gateway: range", p.range_km, 1.609, 1e-3);
    check("gateway: a repeater", aprs_is_repeater(&p), true);
    p = parse("N0CALL-1>APRS:;NET      *111111z4027.00N/00346.00W-145.500MHz Net Tu9PM");
    check("a net is no repeater", aprs_is_repeater(&p), false);
}

static void paths(void)
{
    same("direct", parse("N0CALL-7>APRS,WIDE1-1,WIDE2-1:>x").relay, "");
    same("the last marked", parse("N0CALL-7>APRS,N0CALL-1*,N0CALL-2*,WIDE2-1:>x").relay, "N0CALL-2");
    same("a word marked after it", parse("N0CALL-7>APRS,N0CALL-1,WIDE1*,WIDE2-1:>x").relay, "N0CALL-1");
    same("by the internet", parse("N0CALL-7>APRS,TCPIP*:>x").relay, "");
    same("a gateway's own", parse("N0CALL-7>APRS:}N0CALL-3>APRS,TCPIP*:>x").relay, "N0CALL-7");
    check("the same through any path", parse("N0CALL-7>APRS,WIDE1-1:>x").hash == parse("N0CALL-7>APRS,N0CALL-1*:>x").hash, 1);
    check("another text", parse("N0CALL-7>APRS:>x").hash == parse("N0CALL-7>APRS:>y").hash, 0);

    aprs_packet_t p;
    check("no header", aprs_parse((const uint8_t *)"N0CALL>APRS:>x", 14, &p), false);
    static const char *const BAD[] = {"", ">APRS:>x", "N0CALL:>x", "N0CALL>APRS", "N0 CALL>APRS:x", "N0CALL>AP\x80S:x",
        "N0CALL>APRS,:x", "N0CALL->APRS:x", "N0CALLTOOLONG-1>APRS:x"};
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        check(BAD[i], parse_n(BAD[i], strlen(BAD[i]), &p), false);
    }

    char out[32];
    aprs_text((const uint8_t *)"<\xFF\x01" "A\xE1\xC3\xB1\x07z\xE2\x82\xAC", 12, out, sizeof out);
    same("text that can be drawn", out, "A?\xC3\xB1?z???");
    aprs_text((const uint8_t *)"abcdefgh", 8, out, 5);
    same("text that does not fit", out, "abcd");
}

/* Damaged packets: nothing is read past the end (ASan), whatever comes. */
static void damaged(void)
{
    static const char *const T[] = {
        "N0CALL-9>VP1U88,TRACE2-2:'5'9\"^Rj/]\"4-}Foo !w66!Bar",
        "N0CALL-2>APU25N,WIDE2-2:@011444z/:JF!T/W-_e!bg001t054r000p010P010h65b10073WS |!!!!!!|",
        "N0CALL-10>APLRG1,N0CALL-10*:}N0CALL-3>APDG01,TCPIP:;REP       *230824z4026.10ND00342.00WaRNG0001 438.2MHz -7.6MHz 13.8V",
        "N0CALL-1>APRS:)AID #2!4903.50N/07201.75Wr146.40 MHz T067 +100",
    };
    uint32_t seed = 1;
    for (size_t k = 0; k < sizeof T / sizeof T[0]; k++) {
        const size_t n = strlen(T[k]);
        aprs_packet_t p;
        for (size_t cut = 0; cut <= n; cut++) {
            parse_n(T[k], cut, &p);
        }
        for (int i = 0; i < 50000; i++) {
            char b[256];
            memcpy(b, T[k], n);
            for (int c = 0; c < 1 + i % 4; c++) {
                seed = seed * 1103515245u + 12345u;
                b[(seed >> 8) % n] = (char)(seed >> 20);
            }
            if (parse_n(b, n, &p) && (p.has & APRS_HAS_POS) && !(fabs(p.lat) <= 90.01 && fabs(p.lon) <= 180.01)) {
                check("a position off the Earth", 1, 0);
            }
        }
    }
}

/* ------------------------------------------------------------------- store */

#define NOW  1800000000LL
#define S_US 1000000LL

static aprs_store_t s_st, s_again;

static int add(const char *text, int64_t s, int64_t unix)
{
    const aprs_packet_t p = parse(text);
    const aprs_heard_t h = {.us = s * S_US, .unix = unix, .rssi_x2 = -240, .snr_x4 = -40};
    return aprs_store_add(&s_st, &p, &h, -1);
}

static void store(void)
{
    memset(&s_st, 0, sizeof s_st);
    const int car = add("N0CALL-7>APRS,WIDE1-1:!4025.87N/00340.29W>210/026/A=002188On the way", 100, NOW);
    check("a station", car, 0);
    /* The digipeater repeats it 3 s later: the same beacon, heard directly. */
    check("repeated", add("N0CALL-7>APRS,N0CALL-10*:!4025.87N/00340.29W>210/026/A=002188On the way", 103, NOW + 3), car);
    check("counted once", s_st.e[car].s.count, 1);
    same("still direct", s_st.e[car].s.via, "");
    add("N0CALL-7>APRS:>Hello", 200, NOW + 100);
    same("its status", s_st.e[car].s.status, "Hello");
    same("keeps its comment", s_st.e[car].s.comment, "On the way");
    check("keeps its position", s_st.e[car].s.lat_e6, 40431167);
    check("one interval is not enough", aprs_store_interval(&s_st.e[car]), 0);
    add("N0CALL-7>APRS:!4025.80N/00340.29W>210/026", 700, NOW + 600);
    add("N0CALL-7>APRS:!4025.70N/00340.29W>210/026", 1900, NOW + 1800); /* one missed */
    add("N0CALL-7>APRS:!4025.60N/00340.29W>210/026", 2510, NOW + 2410);
    check("the interval is the usual one", aprs_store_interval(&s_st.e[car]), 610);
    check("five beacons", s_st.e[car].s.count, 5);
    check("no altitude in the last", s_st.e[car].s.has & APRS_HAS_ALT, 0);

    /* First through the digipeater, then the author itself. */
    const int far = add("N0CALL-8>APRS,N0CALL-10*:!4025.87N/00340.29W[", 3000, NOW + 2900);
    same("through the digipeater", s_st.e[far].s.via, "N0CALL-10");
    add("N0CALL-8>APRS,WIDE1-1:!4025.87N/00340.29W[", 3002, NOW + 2902);
    same("the author's own signal wins", s_st.e[far].s.via, "");
    check("and is the same beacon", s_st.e[far].s.count, 1);

    const int rep = add("N0CALL-7>APRS:;145.600-R*111111z4027.00N/00346.00WrT088 -060", 3100, NOW + 3000);
    check("an object apart from its author", rep != car, true);
    check("one repeater", aprs_store_count(&s_st, true), 1);
    check("two stations", aprs_store_count(&s_st, false), 2);
    check("found by its name", aprs_store_find(&s_st, "145.600-R", true), rep);
    check("not as a station", aprs_store_find(&s_st, "145.600-R", false), -1);

    /* A restart: the file, another clock. */
    uint8_t *file = malloc(APRS_FILE_MAX);
    const size_t n = aprs_store_encode(&s_st, file);
    check("the file's length", (long long)n, (long long)aprs_store_size(&s_st));
    check("read back", aprs_store_decode(&s_again, file, n, NOW + 7200), true);
    const int c2 = aprs_store_find(&s_again, "N0CALL-7", false);
    check("the station is there", c2 >= 0, true);
    check("as it was", memcmp(&s_again.e[c2].s, &s_st.e[car].s, sizeof s_st.e[car].s), 0);
    check("its age by the clock", aprs_store_age(&s_again.e[c2], 5 * S_US, NOW + 7200), 7200 - 2410);
    check("no age without a clock", aprs_store_age(&s_again.e[c2], 5 * S_US, 0), -1);
    check("the repeater too", aprs_store_count(&s_again, true), 1);

    /* Files cut short, changed or of something else. */
    for (size_t cut = 0; cut < n; cut += 7) {
        check("a file cut short", aprs_store_decode(&s_again, file, cut, NOW), false);
        check("leaves nothing", s_again.slots, 0);
    }
    for (size_t at = 0; at < n; at += 5) {
        file[at] ^= 0x10;
        check("a file changed", aprs_store_decode(&s_again, file, n, NOW), false);
        file[at] ^= 0x10;
    }

    /* Thirty days. */
    aprs_store_decode(&s_again, file, n, NOW);
    check("nothing goes in a day", aprs_store_expire(&s_again, 0, NOW + 86400, -1), false);
    check("nor without a clock", aprs_store_expire(&s_again, 0, 0, -1), false);
    check("the oldest go first", aprs_store_expire(&s_again, 0, NOW + 2500 + 30 * 86400, -1), true);
    check("only what is past it", aprs_store_find(&s_again, "N0CALL-7", false), -1);
    check("the rest stays", aprs_store_find(&s_again, "N0CALL-8", false) >= 0, true);

    /* An object announced as gone. */
    check("gone", add("N0CALL-7>APRS:;145.600-R_111111z4027.00N/00346.00Wr", 3200, NOW + 3100), -1);
    check("no repeater left", aprs_store_count(&s_st, true), 0);
    free(file);
}

static void clocks(void)
{
    uint8_t *file = malloc(APRS_FILE_MAX);
    memset(&s_st, 0, sizeof s_st);
    const int i = add("N0CALL-7>APRS:!4025.87N/00340.29W>", 100, 0);
    check("heard without a clock", s_st.e[i].s.heard, 0);
    aprs_store_date(&s_st, 160 * S_US, NOW);
    check("dated when it is set", s_st.e[i].s.heard, NOW - 60);
    check("and first heard", s_st.e[i].s.first, NOW - 60);

    memset(&s_st, 0, sizeof s_st);
    add("N0CALL-7>APRS:!4025.87N/00340.29W>", 100, 0);
    size_t n = aprs_store_encode(&s_st, file);
    aprs_store_decode(&s_again, file, n, NOW);
    check("kept without a date: age not told", aprs_store_age(&s_again.e[0], S_US, NOW + 50), -1);
    check("and it does expire", aprs_store_expire(&s_again, 0, NOW + 31 * 86400, -1), true);

    memset(&s_st, 0, sizeof s_st);
    add("N0CALL-7>APRS:!4025.87N/00340.29W>", 100, NOW + 400LL * 86400);
    n = aprs_store_encode(&s_st, file);
    aprs_store_decode(&s_again, file, n, NOW);
    check("a clock that ran ahead", aprs_store_age(&s_again.e[0], S_US, NOW + 50), -1);
    free(file);
}

static void full(void)
{
    memset(&s_st, 0, sizeof s_st);
    char s[64];
    for (int i = 0; i < APRS_ENTRIES_MAX; i++) {
        snprintf(s, sizeof s, "T%dX>APRS:!4025.87N/00340.29W>", i);
        check("a place each", add(s, 100 + i, NOW + i), i);
    }
    const aprs_packet_t p = parse("N0CALL>APRS:!4025.87N/00340.29W>");
    const aprs_heard_t h = {.us = 9999 * S_US, .unix = NOW + 9999};
    check("full: the oldest but the one kept", aprs_store_add(&s_st, &p, &h, 0), 1);
    check("the one kept", aprs_store_find(&s_st, "T0X", false), 0);
    check("the one let go", aprs_store_find(&s_st, "T1X", false), -1);
    uint8_t *file = malloc(APRS_FILE_MAX);
    const size_t n = aprs_store_encode(&s_st, file);
    check("a full file", (long long)n, (long long)APRS_FILE_MAX);
    check("read back full", aprs_store_decode(&s_again, file, n, NOW) && s_again.slots == APRS_ENTRIES_MAX, true);
    free(file);
}

int main(void)
{
    positions();
    mic_e();
    weather();
    objects();
    other_kinds();
    frequencies();
    paths();
    damaged();
    store();
    clocks();
    full();
    if (s_failures) {
        printf("aprs: %d failures\n", s_failures);
        return 1;
    }
    printf("APRS: published packets, frequency format, paths, damage and the kept file passed\n");
    return 0;
}
