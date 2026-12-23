/*
 * apps/lorawan's frame decoder and the turns its radio takes.
 *
 * Expectations are other people's: the frame in lora-packet's README
 * (github.com/anthonykirby/lora-packet), the PHYPayload, DevAddr and MAC
 * command vectors of brocaar/lorawan's tests, and the prefixes of The Things
 * Network's NetID list. The rest is laid out by hand from LoRaWAN L2 1.0.4;
 * no address or identifier here was heard on the air.
 */
#include <stdio.h>
#include <string.h>

#include "lw_frame.h"
#include "lw_turn.h"

static int s_failures;

static void check(const char *what, long long got, long long want)
{
    if (got != want) {
        printf("FAIL %s: got %lld, want %lld\n", what, got, want);
        s_failures++;
    }
}

static size_t bytes(const char *hex, uint8_t *out)
{
    size_t n = 0;
    unsigned v;
    int used;
    while (sscanf(hex, " %2x%n", &v, &used) == 1) {
        out[n++] = (uint8_t)v;
        hex += used;
    }
    return n;
}

static lw_frame_t parse(const char *hex, bool down)
{
    uint8_t b[LW_FRAME_MAX];
    lw_frame_t f;
    lw_parse(b, bytes(hex, b), down, &f);
    return f;
}

static void published(void)
{
    /* lora-packet: "Unconfirmed Data Up", DevAddr 49BE7DF1, FCnt 2, FPort 1,
     * FRMPayload 95437876, no FOpts. */
    lw_frame_t f = parse("40F17DBE4900020001954378762B11FF0D", false);
    check("readme sound", f.sound, 1);
    check("readme type", f.type, LW_DATA_UP);
    check("readme addr", f.addr, 0x49BE7DF1);
    check("readme fcnt", f.fcnt, 2);
    check("readme port", f.port, 1);
    check("readme payload", f.payload_len, 4);
    check("readme commands", f.cmd_count, 0);

    /* brocaar: ADR, FCnt 1, FPort 1, 4 bytes. */
    f = parse("40 04030201 80 0100 01 A6946426 15D6C3B5 82", false);
    check("adr sound", f.sound, 1);
    check("adr", f.adr, 1);
    check("adr addr", f.addr, 0x01020304);
    check("adr fcnt", f.fcnt, 1);

    /* brocaar: "Mac-commands in FOpts": LinkCheckReq, LinkADRAns with the
     * channel mask and the power acknowledged (0x05), and FPort 1. */
    f = parse("40 04030201 03 0000 02 0305 01 6A3798F5 B64DC039", false);
    check("fopts sound", f.sound, 1);
    check("fopts count", f.cmd_count, 2);
    check("fopts first", f.cmd[0].cid, 2);
    check("fopts first len", f.cmd[0].len, 0);
    check("fopts second", f.cmd[1].cid, 3);
    check("fopts second value", f.cmd[1].p[0], 5);
    check("fopts port", f.port, 1);
    check("fopts payload", f.payload_len, 4);

    /* brocaar: commands encrypted on port 0. */
    f = parse("40 04030201 00 0000 00 69369E EE6AA508", false);
    check("port 0 sound", f.sound, 1);
    check("port 0", f.port, 0);
    check("port 0 payload", f.payload_len, 3);

    /* brocaar, 1.1: FOpts encrypted, with nothing after them. They must not
     * pass for commands. */
    f = parse("60 04030201 03 0000 DFB4F1 E24F1F9F", true);
    check("1.1 sound", f.sound, 1);
    check("1.1 rest", f.cmds_rest, 1);
    check("1.1 count", f.cmd_count, 0);
    check("1.1 no port", f.port, -1);

    /* brocaar: rejoin requests, type 2 with NetID 010203, DevEUI
     * 0102030405060708 and counter 219; type 1 with JoinEUI
     * 0102030405060708, DevEUI 090A0B0C0D0E0F10. */
    f = parse("C0 02 030201 0807060504030201 DB00 3C8642AE", false);
    check("rejoin 2", f.join && f.sound, 1);
    check("rejoin 2 eui", f.dev_eui[0] == 1 && f.dev_eui[7] == 8, 1);
    check("rejoin 2 counter", f.nonce, 219);
    f = parse("C0 01 0807060504030201 100F0E0D0C0B0A09 DB00 EAC31072", false);
    check("rejoin 1", f.join && f.sound, 1);
    check("rejoin 1 eui", f.dev_eui[0] == 9 && f.dev_eui[7] == 0x10, 1);
    check("rejoin 1 counter", f.nonce, 219);
}

static void by_hand(void)
{
    /* AppEUI and DevEUI least significant byte first, DevNonce. */
    lw_frame_t f = parse("00 0807060504030201 1716151413121110 2D86 01020304", false);
    check("join sound", f.sound && f.join, 1);
    check("join eui", f.join_eui[0] == 1 && f.join_eui[7] == 8, 1);
    check("dev eui", f.dev_eui[0] == 0x10 && f.dev_eui[7] == 0x17, 1);
    check("nonce", f.nonce, 0x862D);

    /* LinkCheckAns margin 12, 3 gateways; LinkADRReq to DR5 at full power,
     * channels 0-7, once. */
    f = parse("60 05903B00 88 0007 020C03 0350FF0001 11223344", true);
    check("answers sound", f.sound, 1);
    check("answers addr", f.addr, 0x003B9005);
    check("answers fcnt", f.fcnt, 0x0700);
    check("answers count", f.cmd_count, 2);
    check("answers margin", f.cmd[0].p[0], 12);
    check("answers gateways", f.cmd[0].p[1], 3);
    check("answers adr", f.cmd[1].p[0], 0x50);
    check("name down", strcmp(lw_cmd_name(2, false), "LinkCheckAns"), 0);
    check("name up", strcmp(lw_cmd_name(2, true), "LinkCheckReq"), 0);
    check("name none", lw_cmd_name(0x0E, true) == NULL, 1);
    check("name unknown", lw_cmd_name(0x55, true) == NULL, 1);

    int bw = 0;
    check("DR0", lw_eu_sf(0, &bw), 12);
    check("DR5", lw_eu_sf(5, &bw), 7);
    check("DR5 bw", bw, 125);
    check("DR6", lw_eu_sf(6, &bw), 7);
    check("DR6 bw", bw, 250);
    check("DR7", lw_eu_sf(7, &bw), 0);

    /* An acknowledgement with more waiting; the same bit going up asks
     * nothing. */
    f = parse("60 04030201 30 0100 01020304", true);
    check("ack", f.ack && f.more && f.sound, 1);
    check("ack no port", f.port, -1);
    f = parse("40 04030201 30 0100 01020304", false);
    check("class b is not more", f.more, 0);
    check("join accept", parse("20 000102030405060708090A0B 01020304", true).sound, 1);
}

static void unsound(void)
{
    static const struct {
        const char *what, *hex;
        bool down;
    } BAD[] = {
        {"heard the other way", "40F17DBE4900020001954378762B11FF0D", true},
        {"reserved bits", "44F17DBE4900020001954378762B11FF0D", false},
        {"major version", "41F17DBE4900020001954378762B11FF0D", false},
        {"options past the end", "40F17DBE490F020001954378762B11FF0D", false},
        {"reserved FCtrl going down", "60F17DBE4940020001954378762B11FF0D", true},
        {"commands twice", "60F17DBE4901020006 00 5511FF0D 01", true},
        {"port 0 empty", "40F17DBE49000200 00 11FF0D01", false},
        {"reserved port", "40F17DBE49000200 E0 55 11FF0D01", false},
        {"short", "40F17DBE49000200 010203", false},
        {"join of another length", "00 0807060504030201 1716151413121110 2D86 010203", false},
        {"join going down", "00 0807060504030201 1716151413121110 2D86 01020304", true},
        {"accept of another length", "20 000102030405060708090A 01020304", true},
        {"proprietary", "E0 0102030405060708090A0B0C0D0E", false},
    };
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        check(BAD[i].what, parse(BAD[i].hex, BAD[i].down).sound, 0);
    }
    lw_frame_t f;
    check("nothing", lw_parse((const uint8_t *)"", 0, true, &f), 0);
    /* Damaged past the address, it still says who it seemed to be. */
    f = parse("40F17DBE490F020001954378762B11FF0D", false);
    check("address kept", f.data && f.addr == 0x49BE7DF1, 1);
}

static void networks(void)
{
    /* brocaar's DevAddr of each NetID type. The prefix lengths are the ones
     * the NetID list prints for types 0, 3, 6 and 7: /7, /15, /22, /25. */
    static const struct {
        uint32_t addr;
        int bits;
    } T[] = {
        {0x5BFFFFFF, 7}, {0xADFFFFFF, 8}, {0xD6DFFFFF, 12}, {0xEB6FFFFF, 15},
        {0xF5B6FFFF, 17}, {0xFADB7FFF, 19}, {0xFD6DB7FF, 22}, {0xFEB6DB7F, 25}, {0xFFFFFFFF, 0},
    };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) {
        check("prefix bits", lw_addr_prefix_bits(T[i].addr), T[i].bits);
    }
    static const struct {
        uint32_t addr;
        const char *name;
    } N[] = {
        {0x26000000, "The Things Network"}, {0x27FFFFFF, "The Things Network"}, {0x10ABCDEF, "Orbiwise"},
        {0xE0040001, "Netmore"}, {0xE005FFFF, "Netmore"}, {0xFC00E4FF, "Acklio"}, {0xFE00107F, "Techtenna"},
    };
    const char *name;
    for (size_t i = 0; i < sizeof N / sizeof N[0]; i++) {
        check(N[i].name, lw_net(N[i].addr, &name) == LW_NET_NAMED && name && strcmp(name, N[i].name) == 0, 1);
    }
    check("private", lw_net(0x00123456, &name), LW_NET_PRIVATE);
    check("experimental", lw_net(0x03FFFFFF, &name), LW_NET_PRIVATE);
    check("unassigned", lw_net(0x0A000000, &name), LW_NET_UNKNOWN);
    check("reserved", lw_net(0xE0000001, &name), LW_NET_UNKNOWN);
    check("no prefix", lw_net(0xFF000000, &name), LW_NET_UNKNOWN);
}

static void intervals(void)
{
    const int64_t s = 1000000;
    check("next", lw_interval_s(10, 5 * s, 11, 305 * s), 300);
    check("two missed", lw_interval_s(10, 0, 13, 900 * s), 300);
    check("wraps", lw_interval_s(65535, 0, 1, 120 * s), 60);
    check("repeated", lw_interval_s(10, 0, 10, 3 * s), 0);
    check("restarted", lw_interval_s(5000, 0, 1, 60 * s), 0);
}

/* Within a round every channel is heard at every spreading factor, never more
 * than the radio takes nor further apart than it can. */
static void turns(void)
{
    static const struct {
        lw_hear_t hear;
        int sf_count;
        unsigned round;
        uint16_t down;
        uint16_t up;
    } T[] = {
        {LW_HEAR_DOWN, 4, 1, 0x1E00, 0},      /* SF9 to SF12 */
        {LW_HEAR_DOWN, 1, 2, 0x1200, 0},      /* SF9 and SF12 */
        {LW_HEAR_UP, 4, 6, 0, 0x1F80},        /* SF7 to SF12 */
        {LW_HEAR_UP, 1, 18, 0, 0x1F80},
        {LW_HEAR_BOTH, 4, 12, 0x1E00, 0x1F80},
        {LW_HEAR_BOTH, 1, 36, 0x1200, 0x1F80},
    };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) {
        uint16_t down = 0;
        uint16_t up[3] = {0};
        for (unsigned n = 0; n < T[i].round; n++) {
            const lw_turn_t t = lw_turn(T[i].hear, T[i].sf_count, n);
            check("spreading factors at once", __builtin_popcount(t.sfs), T[i].sf_count);
            check("together", (t.sfs >> __builtin_ctz(t.sfs)) < 16, 1);
            if (T[i].hear == LW_HEAR_BOTH) {
                check("the two alternate", t.up, n % 2);
            }
            if (!t.up) {
                check("the replies' channel", t.freq_hz, 869525000);
                down |= t.sfs;
                continue;
            }
            const unsigned ch = (t.freq_hz - 868100000u) / 200000u;
            check("a join channel", ch < 3 && t.freq_hz == 868100000u + ch * 200000u, 1);
            up[ch % 3] |= t.sfs;
        }
        check("replies heard", down, T[i].down);
        for (int ch = 0; ch < 3; ch++) {
            check("sendings heard", up[ch], T[i].up);
        }
    }
}

/* Noise: nothing reads past the bytes it was given (the sanitizers watch),
 * and little of it looks sound: a random header passes 2 types in 8 with 5
 * bits clear, 1 in 128, before anything else. */
static void noise(void)
{
    uint32_t x = 2463534242u;
    int sound = 0;
    for (int n = 0; n < 200000; n++) {
        uint8_t b[64];
        const size_t len = (size_t)(n % 64) + 1;
        for (size_t i = 0; i < len; i++) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            b[i] = (uint8_t)(x >> 11);
        }
        lw_frame_t f;
        lw_parse(b, len, n & 1, &f);
        sound += f.sound;
    }
    check("noise seldom looks sound", sound < 200000 / 128, 1);
}

int main(void)
{
    published();
    by_hand();
    unsound();
    networks();
    intervals();
    turns();
    noise();
    printf("lorawan: %s\n", s_failures ? "FAILED" : "ok");
    return s_failures != 0;
}
