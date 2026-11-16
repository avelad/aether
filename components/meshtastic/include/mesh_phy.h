/*
 * The radio seam.
 *
 * Everything above this line is plain C that knows nothing about SPI or the
 * chip. Different boards use different radios, and none of their commands
 * should reach the router, the channel table or the app.
 *
 * Two implementations, never more than one linked:
 *
 *   mesh_phy_fake.c      host and simulator. Packets come from and go to a
 *                        callback, so the entire stack above is testable with
 *                        no radio in existence.
 *   mesh_phy_board.c     the device. Uses board_lora_*; board owns the
 *                        chip-specific driver and supported radio types.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "mesh_access.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What a modem preset resolves to. Frequency is in Hz because the interesting
 * values are not round: SFNarrow sits on 869.618 MHz, and carrying kHz as a
 * float has already caused one rounding argument in this project. */
typedef struct {
    uint32_t freq_hz;
    uint8_t  region;          /* canonical Meshtastic RegionCode */
    uint32_t bandwidth_hz;   /* 62500 for SFNarrow, 125000/250000 for the rest */
    uint8_t  spread_factor;  /* 7-12 */
    uint8_t  coding_rate;    /* 5-8, meaning 4/5 .. 4/8 */
    int8_t   tx_power_dbm;   /* what we ASK for; see mesh_phy_t.max_power_dbm */
    uint16_t preamble_len;
    uint8_t  sync_word;      /* 0x2B for Meshtastic; not the LoRaWAN 0x34 */
    bool     boosted_rx_gain;
} mesh_radio_cfg_t;

/* rssi in dBm, snr in dB. Both are per-packet and both are worth keeping: a
 * strong RSSI with a negative SNR is a nearby interferer, not a good link.
 * agc_step is the receiver's gain step during the packet, 1..13 (13 the most
 * gain), or 0 where the radio does not report one (board_lora_rx_info_t). */
typedef void (*mesh_phy_rx_cb_t)(const uint8_t *buf, size_t len,
                                 int rssi, float snr, int agc_step, void *user);

typedef struct {
    /* Bring the radio up on this configuration. Called again on every config
     * change, so it must be idempotent and must not lose queued receives. */
    bool (*configure)(const mesh_radio_cfg_t *cfg);

    /* Synchronous compatibility seam. The service uses submit/result below. */
    bool (*send)(const uint8_t *buf, size_t len);

    /* A copied frame and its priority (0 ACK, 1 alert, 2 manual, 3 routine).
     * result() retains a terminal outcome until the owner consumes it. */
    bool (*submit)(uint32_t token, const uint8_t *buf, size_t len, uint8_t priority);
    bool (*result)(uint32_t token, mesh_access_job_t *out, bool consume);
    void (*cancel)(void);
    bool (*withdraw)(uint32_t token);
    void (*congestion_control)(bool enabled);
    uint32_t (*packet_airtime_ms)(size_t len);

    /* Fail-closed TX gate for passive discovery, independent of UI state. */
    void (*listen_only)(bool enabled);

    void (*set_rx_handler)(mesh_phy_rx_cb_t fn, void *user);

    /* Milliseconds of transmit time this hour, under the active region's
     * rolling-hour budget. */
    uint32_t (*airtime_ms)(void);

    /* Rolling utilization: all detected LoRa activity over one minute, and
     * our transmissions over one hour, both as percentages. */
    float (*channel_utilization_pct)(void);
    float (*air_util_tx_pct)(void);

    /* The ceiling the fitted PA can actually reach. Both the SX1262 and the
     * LR2021 stop at +22 dBm, so a community config asking for 27 has to be
     * clamped AND the clamping said out loud, rather than showing 27 while
     * transmitting 22. */
    int8_t (*max_power_dbm)(void);
} mesh_phy_t;

/* The linked implementation. Exactly one translation unit defines this. */
const mesh_phy_t *mesh_phy(void);

#ifdef __cplusplus
}
#endif
