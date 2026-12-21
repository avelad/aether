/* os_rf.h as an app calls it, against the simulator's radios (radio_sim.c):
 * the board's LoRa chip as AETHER_SIM_LORA picks it, and the keyboard's
 * CC1101. A session starts, hears its synthetic air, reports a full ring as
 * lost records, refuses what its radio cannot do and closes; two radios
 * receive at once, and wM-Bus is decoded where the chip has no modem. */
#include "os_rf.h"

static bool rf_test_find(os_rf_chip_t chip, int *index, os_rf_info_t *info)
{
    for (int i = 0; i < os_rf_count(); i++) {
        info->size = sizeof *info;
        if (os_rf_info(i, info) && info->chip == chip) {
            *index = i;
            return true;
        }
    }
    return false;
}

/* The next record that is not STARTED, waiting up to `ms`. */
static bool rf_test_next(os_rf_session_t *s, os_rf_rec_t *rec, uint8_t *buf, size_t cap, uint32_t ms)
{
    for (;;) {
        rec->size = sizeof *rec;
        if (!os_rf_read(s, rec, buf, cap, ms)) {
            return false;
        }
        if (rec->type != OS_RF_REC_STARTED) {
            return true;
        }
    }
}

static int run_rf_test(void)
{
    const int before = s_story_fail;
    uint8_t buf[600];
    os_rf_rec_t rec;
    os_rf_info_t info;
    int idx = -1;

    /* The LR2021 and its wM-Bus modem. */
    setenv("AETHER_SIM_LORA", "lr2021", 1);
    step("the LR2021 is listed", rf_test_find(OS_RF_CHIP_LR2021, &idx, &info));
    step("it does FRAME wM-Bus T1 and C1",
        (info.modes & OS_RF_FRAME) && (info.protocols & (1u << OS_RF_PROTO_WMBUS)) &&
            info.wmbus_modes == ((1u << OS_RF_WMBUS_T1) | (1u << OS_RF_WMBUS_C1)));
    step("it pauses Meshtastic and is the LoRa chip", info.pauses_mesh && info.os_chip == OS_CHIP_LORA);

    os_rf_cfg_t cfg = {.size = sizeof cfg, .mode = OS_RF_FRAME, .proto = OS_RF_PROTO_WMBUS,
                       .proto_mode = OS_RF_WMBUS_C1};
    os_rf_session_t *s = NULL;
    step("a C1 session opens", os_rf_open(idx, &cfg, &s) == OS_RF_OK && s);
    os_rf_session_t *t = (os_rf_session_t *)1;
    step("a second session is refused", os_rf_open(idx, &cfg, &t) == OS_RF_E_BUSY && t == NULL);
    rec.size = sizeof rec;
    step("its first record is STARTED at 868.95 MHz",
        os_rf_read(s, &rec, buf, sizeof buf, 2000) && rec.type == OS_RF_REC_STARTED && rec.freq_hz == 868950000u);
    step("a frame comes within 3 s", rf_test_next(s, &rec, buf, sizeof buf, 3000) && rec.type == OS_RF_REC_FRAME);
    step("it starts at its C field: SND_NR from KAM", rec.bytes >= 10 && buf[0] == 0x44 && buf[1] == 0x2D &&
                                                          buf[2] == 0x2C);
    step("with its RSSI and LQI", rec.rssi_x2 < -100 && rec.rssi_x2 > -260 && rec.lqi > 0);
    /* A record cut to the reader's buffer says how long it was. */
    step("a short buffer gets the start and the length",
        rf_test_next(s, &rec, buf, 4, 3000) && rec.bytes > 4 && buf[0] == 0x44);
    os_rf_stats_t st = {.size = sizeof st};
    os_rf_stats(s, &st);
    step("stats count the records", st.records >= 3 && st.lost == 0 && st.ring_peak > 0);
    step("tuning outside the band is refused", os_rf_tune(s, 100000000u) == OS_RF_E_FREQ);
    os_rf_close(s);
    step("a closed session reads nothing", !os_rf_read(s, &rec, buf, sizeof buf, 0));

    /* Requests the radio cannot take, named. */
    os_rf_cfg_t p = {.size = sizeof p, .mode = OS_RF_PACKET, .freq_hz = 868950000u, .mod = OS_RF_MOD_FSK,
                     .bitrate = 100000u, .deviation_hz = 50000u, .sync = {0x54, 0x3D}, .sync_bits = 16,
                     .length = 600};
    step("600 bytes is past the LR2021's 512", os_rf_open(idx, &p, &s) == OS_RF_E_LENGTH && s == NULL);
    p.length = 32;
    p.freq_hz = 2400000000u;
    step("2.4 GHz is outside its band", os_rf_open(idx, &p, &s) == OS_RF_E_FREQ);
    step("an index past the count", os_rf_open(9, &p, &s) == OS_RF_E_NO_RADIO);

    /* A ring that the app does not read: records are lost, counted, and the
     * first one in after the gap says how many went. */
    p.freq_hz = 868950000u;
    p.length = 512;
    p.ring_bytes = 4096;
    setenv("AETHER_SIM_RF_MS", "40", 1);
    step("a PACKET session opens", os_rf_open(idx, &p, &s) == OS_RF_OK);
    usleep(1500000); /* ~25 packets of 512 bytes; the 4 KiB ring takes 7 */
    os_rf_stats_t full = {.size = sizeof full};
    os_rf_stats(s, &full);
    step("a full ring loses records and counts them", full.lost > 0 && full.ring_peak <= 4096);
    /* Read what is waiting, then keep reading: the first record that gets in
     * once there is room carries the count. */
    int packets = 0;
    uint32_t lost_seen = 0;
    for (int n = 0; n < 40 && !lost_seen; n++) {
        rec.size = sizeof rec;
        if (!os_rf_read(s, &rec, buf, sizeof buf, 1000)) {
            break;
        }
        packets += rec.type == OS_RF_REC_PACKET && rec.bytes == 512;
        lost_seen = rec.lost;
    }
    step("what fitted is read back whole", packets >= 5);
    step("the first record after the gap says how many were lost", lost_seen > 0 && lost_seen <= full.lost + 2);
    os_rf_close(s);
    unsetenv("AETHER_SIM_RF_MS");

    /* V1's SX1262 with the keyboard's CC1101: two radios, a session on each
     * at once, wM-Bus decoded by the firmware on both. */
    setenv("AETHER_SIM_LORA", "sx1262", 1);
    setenv("AETHER_KEYBOARD", "1", 1);
    int cc = -1;
    os_rf_info_t cc_info;
    step("the SX1262 is listed", rf_test_find(OS_RF_CHIP_SX1262, &idx, &info));
    step("and the CC1101", rf_test_find(OS_RF_CHIP_CC1101, &cc, &cc_info));
    step("both take T1 and C1 at once",
        (info.modes & OS_RF_FRAME) && (info.wmbus_modes & (1u << OS_RF_WMBUS_T1C1)) &&
            (cc_info.wmbus_modes & (1u << OS_RF_WMBUS_T1C1)) && info.packet_max == 255);
    os_rf_cfg_t c1 = cfg;
    c1.proto_mode = OS_RF_WMBUS_C1;
    os_rf_cfg_t t1c1 = cfg;
    t1c1.proto_mode = OS_RF_WMBUS_T1C1;
    os_rf_session_t *sx = NULL;
    os_rf_session_t *kb = NULL;
    step("C1 opens on the SX1262", os_rf_open(idx, &c1, &sx) == OS_RF_OK);
    step("T1+C1 opens on the CC1101 beside it", os_rf_open(cc, &t1c1, &kb) == OS_RF_OK);
    int sx_c1 = 0;
    int sx_t1 = 0;
    int kb_c1 = 0;
    int kb_t1 = 0;
    bool kam = true;
    bool bad_marked = false;
    for (int n = 0; n < 12; n++) {
        if (rf_test_next(sx, &rec, buf, sizeof buf, 0) && rec.type == OS_RF_REC_FRAME) {
            sx_c1 += rec.proto_mode == OS_RF_WMBUS_C1;
            sx_t1 += rec.proto_mode == OS_RF_WMBUS_T1;
            kam = kam && rec.bytes == 16 && buf[0] == 0x44 && buf[1] == 0x2D && buf[2] == 0x2C;
            bad_marked = bad_marked || rec.crc_bad == 0x2u;
        }
        if (rf_test_next(kb, &rec, buf, sizeof buf, 1000) && rec.type == OS_RF_REC_FRAME) {
            kb_c1 += rec.proto_mode == OS_RF_WMBUS_C1;
            kb_t1 += rec.proto_mode == OS_RF_WMBUS_T1;
            kam = kam && rec.bytes == 16 && buf[0] == 0x44 && buf[1] == 0x2D && buf[2] == 0x2C;
            bad_marked = bad_marked || rec.crc_bad == 0x2u;
        }
    }
    step("the SX1262 decodes C1 and leaves T1", sx_c1 >= 2 && sx_t1 == 0);
    step("the CC1101 decodes both", kb_c1 >= 2 && kb_t1 >= 2);
    step("the frames are the meter's, from the C field", kam);
    step("a bad block is marked, the frame kept", bad_marked);
    os_rf_close(sx);
    os_rf_close(kb);
    p.length = 255;
    p.ring_bytes = 0;
    step("a 255-byte PACKET session opens on the SX1262", os_rf_open(idx, &p, &s) == OS_RF_OK);
    step("a packet comes within 4 s",
        rf_test_next(s, &rec, buf, sizeof buf, 4000) && rec.type == OS_RF_REC_PACKET && rec.bytes == 255);
    os_rf_close(s);
    unsetenv("AETHER_KEYBOARD");

    printf("rf: %s\n", s_story_fail == before ? "all checks passed" : "FAILED");
    return s_story_fail == before ? 0 : 1;
}
