/* os_rf.h as an app calls it, against the simulator's radios (radio_sim.c):
 * the board's LoRa chip as AETHER_SIM_LORA picks it, and the keyboard's
 * CC1101. A session starts, hears its synthetic air, reports a full ring as
 * lost records, refuses what its radio cannot do and closes; two radios
 * receive at once, and wM-Bus is decoded where the chip has no modem. */
#include "board_sim.h"
#include "os_rf.h"
#include "svc_sdr.h"
#include <math.h>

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
    step("it starts at its C field: a meter's SND_NR, whole",
        rec.bytes >= 10 && buf[0] == 0x44 && board_sim_wmbus_ours(buf, rec.bytes));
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

    /* LORA: LoRaWAN's RX2 as its gateways send it, on four
     * spreading factors at once. */
    setenv("AETHER_SIM_RF_MS", "30", 1);
    step("the LR2021 does LoRa, four spreading factors at once",
        rf_test_find(OS_RF_CHIP_LR2021, &idx, &info) && (info.modes & OS_RF_LORA) && info.lora_sf_count == 4);
    os_rf_cfg_t l = {.size = sizeof l, .mode = OS_RF_LORA, .freq_hz = 869525000u, .sync = {0x34}, .sync_bits = 8,
                     .lora_sfs = 0xFu << 9, .lora_invert_iq = 1};
    step("a LoRa session opens", os_rf_open(idx, &l, &s) == OS_RF_OK && s);
    uint16_t heard = 0;
    bool whole = true;
    for (int n = 0; n < 12 && rf_test_next(s, &rec, buf, sizeof buf, 1000); n++) {
        heard |= (uint16_t)(1u << rec.lora_sf);
        /* One of the simulated frames is a downlink with reserved bits set. */
        whole = whole && rec.type == OS_RF_REC_LORA && rec.bytes > 11 && (buf[0] == 0x60 || buf[0] == 0xA3) &&
                rec.lora_cr == 5 && rec.lora_crc == 0 && rec.rssi_x2 < 0;
    }
    step("downlinks come whole, without a CRC", whole);
    step("in every spreading factor asked for", heard == l.lora_sfs);
    os_rf_stats_t ls = {.size = sizeof ls};
    os_rf_stats(s, &ls);
    step("a packet with a bad CRC is counted, not handed over", ls.bad > 0);
    os_rf_close(s);
    unsetenv("AETHER_SIM_RF_MS");

    /* V1's SX1262 with the keyboard's CC1101: two radios, a session on each
     * at once, wM-Bus decoded by the firmware on both. */
    setenv("AETHER_SIM_LORA", "sx1262", 1);
    setenv("AETHER_KEYBOARD", "1", 1);
    int cc = -1;
    os_rf_info_t cc_info;
    step("the SX1262 is listed", rf_test_find(OS_RF_CHIP_SX1262, &idx, &info));
    step("four spreading factors at once are too many for it", os_rf_open(idx, &l, &s) == OS_RF_E_SF && !s);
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
            kam = kam && board_sim_wmbus_ours(buf, rec.bytes);
            bad_marked = bad_marked || rec.crc_bad == 0x2u;
        }
        if (rf_test_next(kb, &rec, buf, sizeof buf, 1000) && rec.type == OS_RF_REC_FRAME) {
            kb_c1 += rec.proto_mode == OS_RF_WMBUS_C1;
            kb_t1 += rec.proto_mode == OS_RF_WMBUS_T1;
            kam = kam && board_sim_wmbus_ours(buf, rec.bytes);
            bad_marked = bad_marked || rec.crc_bad == 0x2u;
        }
    }
    step("the SX1262 decodes C1 and leaves T1", sx_c1 >= 2 && sx_t1 == 0);
    step("the CC1101 decodes both", kb_c1 >= 2 && kb_t1 >= 2);
    step("the frames are the meters', whole, from the C field", kam);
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

    /* PULSES: radio_sim.c sends a Nexus-TH frame (rtl_433's nexus.c) at
     * -60 dBm every 4 s amid slicer noise; the burst must carry it whole. */
    setenv("AETHER_SIM_LORA", "sx1262", 1);
    step("the SX1262 does PULSES, OOK and FSK",
        rf_test_find(OS_RF_CHIP_SX1262, &idx, &info) && (info.modes & OS_RF_PULSES) &&
            info.pulse_mods == ((1u << OS_RF_PULSE_OOK) | (1u << OS_RF_PULSE_FSK)));
    setenv("AETHER_SIM_LORA", "lr2021", 1);
    step("the LR2021 does PULSES, OOK and FSK",
        rf_test_find(OS_RF_CHIP_LR2021, &idx, &info) && (info.modes & OS_RF_PULSES) &&
            info.pulse_mods == ((1u << OS_RF_PULSE_OOK) | (1u << OS_RF_PULSE_FSK)) && info.pulse_res_us == 8);
    os_rf_cfg_t pc = {.size = sizeof pc, .mode = OS_RF_PULSES, .freq_hz = 433920000u,
                      .pulse_mod = OS_RF_PULSE_FSK};
    step("an FSK PULSES session opens on the LR2021", os_rf_open(idx, &pc, &s) == OS_RF_OK && s);
    os_rf_close(s);
    s = NULL;
    pc.pulse_mod = OS_RF_PULSE_OOK;
    pc.pulse_gap_us = 500;
    step("a gap under 1 ms", os_rf_open(idx, &pc, &s) == OS_RF_E_PULSE);
    pc.pulse_gap_us = 0;
    step("a PULSES session opens at 433.92 MHz", os_rf_open(idx, &pc, &s) == OS_RF_OK && s);
    static int32_t runs[4096];
    bool got = false;
    uint32_t id = 0;
    int16_t peak = 0;
    int16_t floor_x2 = 0;
    for (int n = 0; n < 8 && !got; n++) {
        if (!rf_test_next(s, &rec, (uint8_t *)runs, sizeof runs, 6000) || rec.type != OS_RF_REC_PULSES) {
            break;
        }
        const uint32_t count = rec.bytes / 4u;
        for (uint32_t i = 0; i + 73 < count && !got; i++) {
            if (runs[i] != -4000) {
                continue;
            }
            uint64_t bits = 0;
            bool ok = true;
            for (uint32_t b = 0; b < 36 && ok; b++) {
                const int32_t hi = runs[i + 1 + 2 * b];
                const int32_t lo = runs[i + 2 + 2 * b];
                ok = hi == 500 && (lo == -1000 || lo == -2000);
                bits = (bits << 1) | (lo == -2000);
            }
            if (ok) {
                got = true;
                id = (uint32_t)(bits >> 28);
                peak = rec.rssi_x2;
                floor_x2 = rec.noise_x2;
            }
        }
    }
    step("a burst carries the Nexus frame, id A3", got && id == 0xA3);
    step("its peak is the frame's, its floor the noise's", peak == -120 && floor_x2 <= -224 && floor_x2 >= -230);
    os_rf_close(s);
    setenv("AETHER_KEYBOARD", "1", 1);
    step("the CC1101 does PULSES, OOK and FSK",
        rf_test_find(OS_RF_CHIP_CC1101, &idx, &info) &&
            info.pulse_mods == ((1u << OS_RF_PULSE_OOK) | (1u << OS_RF_PULSE_FSK)) && info.pulse_res_us == 1);
    pc.pulse_mod = OS_RF_PULSE_FSK;
    pc.deviation_hz = 47600u;
    step("an FSK PULSES session opens on it", os_rf_open(idx, &pc, &s) == OS_RF_OK && s);
    os_rf_close(s);
    unsetenv("AETHER_KEYBOARD");

    /* IQ: the co-processor's bursts (svc_sdr's simulated air: the B1
     * downlink as a steady block at 2131-2149 MHz). */
    const bool c5 = svc_sdr_chip()->c5; /* AETHER_SIM_BOARD=v2 or air */
    const uint32_t slow = c5 ? 20000000u : 16000000u;
    step("the co-processor is listed for IQ", rf_test_find(c5 ? OS_RF_CHIP_C5 : OS_RF_CHIP_C6, &idx, &info));
    step("it takes IQ only, up to 2700 MHz, three rates, 16384 samples",
        info.modes == OS_RF_IQ && info.band_count == 1 && info.bands[0].lo_hz == (c5 ? 2095000000u : 1850000000u) &&
            info.bands[0].hi_hz == 2700000000u && info.iq_rate_count == 3 && info.iq_rate_hz[0] == 80000000u &&
            info.iq_rate_hz[2] == slow && info.iq_flat_hz[2] == 5000000u && info.iq_samples_max == 16384u &&
            info.iq_samples_quick == (c5 ? 0u : 4092u) && info.iq_clock_hz == 16000000u && info.os_chip == -1);
    os_rf_cfg_t q = {.size = sizeof q, .mode = OS_RF_IQ, .freq_hz = 2140000000u, .iq_rate_hz = slow,
                     .iq_samples = 16384u, .iq_period_ticks = 80000u};
    os_rf_cfg_t bad = q;
    bad.iq_rate_hz = c5 ? 16000000u : 20000000u;
    step("a rate it does not have", os_rf_open(idx, &bad, &s) == OS_RF_E_RATE && s == NULL);
    bad = q;
    bad.iq_samples = 16385u;
    step("a burst past 16384", os_rf_open(idx, &bad, &s) == OS_RF_E_SAMPLES);
    bad = q;
    bad.ring_bytes = 32768u;
    step("a ring that holds no burst", os_rf_open(idx, &bad, &s) == OS_RF_E_SAMPLES);
    bad = q;
    bad.iq_gain = (uint8_t)(info.iq_gain_max + 1);
    step("a gain past the top", os_rf_open(idx, &bad, &s) == OS_RF_E_GAIN);
    bad = q;
    bad.freq_hz = 1800000000u;
    step("1800 MHz is below what arrives", os_rf_open(idx, &bad, &s) == OS_RF_E_FREQ);
    bad.mode = OS_RF_PACKET;
    step("PACKET is not its mode", os_rf_open(idx, &bad, &s) == OS_RF_E_MODE);

    static int16_t iq[2 * 16384];
    const bool wifi_was = os_radio_on(OS_RADIO_WIFI);
    os_radio_set(OS_RADIO_WIFI, true);
    step("no IQ session while the Wi-Fi is on",
        os_rf_wifi_on() && os_rf_open(idx, &q, &s) == OS_RF_E_BUSY && !s);
    os_rf_wifi_off();
    step("os_rf_wifi_off keeps the Wi-Fi off", !os_radio_on(OS_RADIO_WIFI) && !os_rf_wifi_on());
    step("an IQ session opens", os_rf_open(idx, &q, &s) == OS_RF_OK && s);
    step("a second is refused", os_rf_open(idx, &q, &t) == OS_RF_E_BUSY);
    step("and so is the sweep while it is open", !svc_sdr_start((const uint32_t[]){2400000u}, 1,
                                                    SVC_SDR_VIEW_10, 60, 1));
    step("its first record is STARTED at 2140 MHz",
        os_rf_read(s, &rec, iq, sizeof iq, 4000) && rec.type == OS_RF_REC_STARTED && rec.freq_hz == 2140000000u);
    uint32_t t_prev = 0;
    bool spaced = true;
    double p_b1 = 0;
    for (int n = 0; n < 4; n++) {
        rec.size = sizeof rec;
        const bool got = os_rf_read(s, &rec, iq, sizeof iq, 2000) && rec.type == OS_RF_REC_IQ;
        step("a burst of 16384 samples, 64 KiB", got && rec.bytes == 65536u && rec.iq_rate_hz == slow);
        spaced = spaced && (n == 0 || rec.iq_t - t_prev == 80000u * (1u + rec.lost));
        t_prev = rec.iq_t;
        for (int i = 0; i < 16384; i++) {
            p_b1 += (double)iq[2 * i] * iq[2 * i] + (double)iq[2 * i + 1] * iq[2 * i + 1];
        }
    }
    step("bursts every period on the co-processor's clock", spaced);
    step("os_rf_iq_at lines the next one up", os_rf_iq_at(s, t_prev + 1000000u) == OS_RF_OK);
    bool at_ok = false;
    for (int n = 0; n < 4 && !at_ok; n++) {
        rec.size = sizeof rec;
        at_ok = os_rf_read(s, &rec, iq, sizeof iq, 2000) && rec.type == OS_RF_REC_IQ &&
                (rec.iq_t - (t_prev + 1000000u)) % 80000u == 0;
    }
    step("and the grid follows it", at_ok);
    /* 2150 MHz: the block is all below the centre, so the phase advances
     * backwards from one sample to the next -- the spectrum the right way up. */
    step("tuning inside the band", os_rf_tune(s, 2150000000u) == OS_RF_OK);
    double re = 0, im = 0;
    for (int n = 0; n < 6; n++) {
        rec.size = sizeof rec;
        if (os_rf_read(s, &rec, iq, sizeof iq, 2000) && rec.type == OS_RF_REC_IQ && rec.freq_hz == 2150000000u) {
            for (int i = 0; i + 1 < 16384; i++) {
                /* x[i+1] * conj(x[i]) */
                re += (double)iq[2 * i + 2] * iq[2 * i] + (double)iq[2 * i + 3] * iq[2 * i + 1];
                im += (double)iq[2 * i + 3] * iq[2 * i] - (double)iq[2 * i + 2] * iq[2 * i + 1];
            }
        }
    }
    /* At the C5's 20 MS/s the invented block, 18 MHz wide, folds onto itself. */
    step("a block below the centre reads below it", c5 || (im < -0.2 * fabs(re) && im < 0));
    step("tuning out of the band is refused", os_rf_tune(s, 2800000000u) == OS_RF_E_FREQ);
    os_rf_close(s);
    q.freq_hz = 2300000000u;
    step("it opens again once closed", os_rf_open(idx, &q, &s) == OS_RF_OK);
    double p_quiet = 0;
    for (int n = 0; n < 4; n++) {
        if (rf_test_next(s, &rec, (uint8_t *)iq, sizeof iq, 2000) && rec.type == OS_RF_REC_IQ) {
            for (int i = 0; i < 16384; i++) {
                p_quiet += (double)iq[2 * i] * iq[2 * i] + (double)iq[2 * i + 1] * iq[2 * i + 1];
            }
        }
    }
    step("the downlink is 10 dB over a quiet stretch", p_b1 > 10 * p_quiet && p_quiet > 0);
    os_rf_close(s);
    /* One slot, read slowly: bursts are lost, counted on the grid. */
    q.ring_bytes = 65536u;
    step("a one-burst session opens", os_rf_open(idx, &q, &s) == OS_RF_OK);
    usleep(400000);
    os_rf_stats_t iq_st = {.size = sizeof iq_st};
    os_rf_stats(s, &iq_st);
    step("bursts the app did not take are lost", iq_st.lost > 0);
    uint32_t iq_lost = 0;
    for (int n = 0; n < 4 && !iq_lost; n++) {
        rec.size = sizeof rec;
        if (os_rf_read(s, &rec, iq, sizeof iq, 1000) && rec.type == OS_RF_REC_IQ) {
            iq_lost = rec.lost;
        }
    }
    step("and the next burst says how many", iq_lost > 0);
    os_rf_stats(s, &iq_st);
    os_rf_close(s);
    os_radio_set(OS_RADIO_WIFI, wifi_was);

    /* The LR2021's I/Q, whatever the Wi-Fi does: bursts with no gap between. */
    step("the LR2021 is there again", rf_test_find(OS_RF_CHIP_LR2021, &idx, &info));
    step("it lists IQ at 250 kS/s", (info.modes & OS_RF_IQ) && info.iq_rate_hz[0] == 250000u &&
                                        info.iq_clock_hz == 1000000u);
    os_rf_cfg_t g = {.size = sizeof g, .mode = OS_RF_IQ, .freq_hz = 956400000u, .iq_rate_hz = 250000u,
                     .iq_samples = 4096, .iq_period_ticks = 16384, .ring_bytes = 8 * 16384u, .iq_gain = 11};
    bad = g;
    bad.iq_rate_hz = 16000000u;
    step("the co-processor's rate is not its", os_rf_open(idx, &bad, &s) == OS_RF_E_RATE && !s);
    step("a gapless session opens", os_rf_open(idx, &g, &s) == OS_RF_OK && s);
    step("STARTED at 956.4 MHz",
        os_rf_read(s, &rec, iq, sizeof iq, 4000) && rec.type == OS_RF_REC_STARTED && rec.freq_hz == 956400000u);
    bool joined = true;
    for (int n = 0; n < 6; n++) {
        rec.size = sizeof rec;
        const bool got = os_rf_read(s, &rec, iq, sizeof iq, 2000) && rec.type == OS_RF_REC_IQ;
        step("a burst of 4096 samples", got && rec.bytes == 16384u && rec.iq_rate_hz == 250000u);
        joined = joined && (n == 0 || rec.iq_t - t_prev == 16384u);
        t_prev = rec.iq_t;
    }
    step("one after another", joined);
    step("with the signal's strength", rec.rssi_x2 == -124);
    step("it tunes", os_rf_tune(s, 936000000u) == OS_RF_OK);
    bool there = false;
    for (int n = 0; n < 40 && !there; n++) {
        rec.size = sizeof rec;
        there = os_rf_read(s, &rec, iq, sizeof iq, 500) && rec.type == OS_RF_REC_STARTED &&
                rec.freq_hz == 936000000u;
    }
    step("and says so", there);
    os_rf_close(s);
    step("the sweep may start again", svc_sdr_start((const uint32_t[]){2400000u}, 1, SVC_SDR_VIEW_10, 60, 1));
    svc_sdr_stop();

    printf("rf: %s\n", s_story_fail == before ? "all checks passed" : "FAILED");
    return s_story_fail == before ? 0 : 1;
}
