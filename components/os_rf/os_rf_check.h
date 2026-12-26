/*
 * What os_rf says about a radio and whether a request fits it -- private to
 * os_rf, plain C over board_radio.h's types, tested on the host
 * (test/host/test_os_rf.c).
 */
#pragma once

#include "board_radio.h"
#include "os_rf.h"

#define OS_RF_RING_DEFAULT (64u * 1024u)
#define OS_RF_RING_MIN (4u * 1024u)
#define OS_RF_RING_MAX (1024u * 1024u)
/* PULSES: os_rf_cfg_t's limits. */
#define OS_RF_PULSE_GAP_MIN 1000u
#define OS_RF_PULSE_GAP_MAX 1000000u
#define OS_RF_PULSE_SQUELCH_MAX 60u
#define OS_RF_PULSE_MIN_MAX 10000u
#define OS_RF_PULSE_RUNS_MIN 16u
#define OS_RF_PULSE_RUNS_MAX 16384u
#define OS_RF_PULSE_RUNS_DEFAULT 4096u
/* LORA: os_rf_cfg_t's zeroes. */
#define OS_RF_LORA_BW_DEFAULT 125000u
#define OS_RF_LORA_PREAMBLE_DEFAULT 8u
/* IQ on a radio that streams it (board_iq.h). Its clock is a count of
 * microseconds, four to a sample. */
#define OS_RF_CUT_RATE_HZ 250000u
#define OS_RF_CUT_FLAT_HZ 100000u
#define OS_RF_CUT_CLOCK_HZ 1000000u
#define OS_RF_CUT_TICKS (OS_RF_CUT_CLOCK_HZ / OS_RF_CUT_RATE_HZ)
#define OS_RF_CUT_SAMPLES_MAX 65536u
/* FRAME wM-Bus without a frequency: T1 and C1 share 868.95 MHz. */
#define OS_RF_WMBUS_HZ 868950000u

/* The whole os_rf_info_t for a chip. */
void os_rf_info_from_caps(board_radio_chip_t chip, const board_radio_caps_t *caps, os_rf_info_t *out);
/* The sync word a radio without a wM-Bus modem waits for, for FRAME wM-Bus:
 * T1 and C1 both send it. */
#define OS_RF_WMBUS_SYNC 0x543Du

/* The bursts a session holds for the app, from cfg's ring_bytes (0: four). */
os_rf_err_t os_rf_iq_slots(const os_rf_cfg_t *cfg, uint32_t *slots);
/* The same for IQ on one of these chips: on OK, how many bursts it holds. */
os_rf_err_t os_rf_cut_check(const board_radio_caps_t *caps, const os_rf_cfg_t *cfg, uint32_t *slots);
/* Checks a whole cfg (an app's, zero-extended to this API's size) against the
 * chip; on OK fills the board's cfg and the ring size, and *decode: 0, or the
 * wM-Bus modes (1 << os_rf_wmbus_mode_t) the firmware's decoder takes from
 * the board's packets. */
os_rf_err_t os_rf_check(const board_radio_caps_t *caps, const os_rf_cfg_t *cfg, board_radio_rx_cfg_t *out,
    uint32_t *ring_bytes, uint32_t *decode);
