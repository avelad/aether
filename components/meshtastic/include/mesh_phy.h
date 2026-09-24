/*
 * The radio seam.
 *
 * Everything above this line is plain C that knows nothing about SPI or the
 * chip. That is the whole point: the base board has an SX1262 and the AIR an
 * LR1121, they take different commands, and neither should reach the router,
 * the channel table or the app.
 *
 * Three implementations, never more than one linked:
 *
 *   mesh_phy_fake.c      host and simulator. Packets come from and go to a
 *                        callback, so the entire stack above is testable with
 *                        no radio in existence.
 *   mesh_phy_sx1262.c    the device (M2). Over the driver's InitSx1262() and
 *                        Semtech's own sx126x_* calls. No Arduino anywhere:
 *                        the RadioLib route this seam was originally designed
 *                        to quarantine disappeared when the driver pin moved
 *                        to main -- see docs/PHASE6-MESHTASTIC.md 1.
 *   mesh_phy_lr1121.c    the AIR's chip, later, behind the same interface.
 *
 * Swapping the second for the third is one file and no caller changes.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What a modem preset resolves to. Frequency is in Hz because the interesting
 * values are not round: SFNarrow sits on 869.618 MHz, and carrying kHz as a
 * float has already caused one rounding argument in this project. */
typedef struct {
    uint32_t freq_hz;
    uint32_t bandwidth_hz;   /* 62500 for SFNarrow, 125000/250000 for the rest */
    uint8_t  spread_factor;  /* 7-12 */
    uint8_t  coding_rate;    /* 5-8, meaning 4/5 .. 4/8 */
    int8_t   tx_power_dbm;   /* what we ASK for; see mesh_phy_t.max_power_dbm */
    uint16_t preamble_len;
    uint8_t  sync_word;      /* 0x2B for Meshtastic; not the LoRaWAN 0x34 */
    bool     boosted_rx_gain;
} mesh_radio_cfg_t;

/* rssi in dBm, snr in dB. Both are per-packet and both are worth keeping: a
 * strong RSSI with a negative SNR is a nearby interferer, not a good link. */
typedef void (*mesh_phy_rx_cb_t)(const uint8_t *buf, size_t len,
                                 int rssi, float snr, void *user);

typedef struct {
    /* Bring the radio up on this configuration. Called again on every config
     * change, so it must be idempotent and must not lose queued receives. */
    bool (*configure)(const mesh_radio_cfg_t *cfg);

    /* Blocking-until-queued, not until-transmitted. Returns false if the radio
     * refused it — a full queue, or a duty-cycle budget already spent. */
    bool (*send)(const uint8_t *buf, size_t len);

    void (*set_rx_handler)(mesh_phy_rx_cb_t fn, void *user);

    /* Milliseconds of transmit time this hour, for the duty-cycle budget. The
     * EU 869.4-869.65 MHz sub-band allows 10%, which is a real constraint and
     * not a formality — see docs/PHASE6-MESHTASTIC.md 2. */
    uint32_t (*airtime_ms)(void);

    /* Rolling utilization: all detected LoRa activity over one minute, and
     * our transmissions over one hour, both as percentages. */
    float (*channel_utilization_pct)(void);
    float (*air_util_tx_pct)(void);

    /* The ceiling the fitted PA can actually reach. Both the SX1262 and the
     * LR1121 stop at +22 dBm, so a community config asking for 27 has to be
     * clamped AND the clamping said out loud, rather than showing 27 while
     * transmitting 22. */
    int8_t (*max_power_dbm)(void);
} mesh_phy_t;

/* The linked implementation. Exactly one translation unit defines this. */
const mesh_phy_t *mesh_phy(void);

#ifdef __cplusplus
}
#endif
