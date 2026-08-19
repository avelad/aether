/*
 * svc_mesh — owns the LoRa radio and turns what it hears into mesh traffic.
 *
 * The piece M2 was missing. mesh_phy has a radio behind it now and the stack
 * above knows how to decode; this is what connects the two and reconciles both
 * with the radio gate, so switching Meshtastic off in the control centre stops
 * a receiver rather than only a preference.
 *
 * RECEIVING COMES FIRST, AND THAT IS DELIBERATE. Nothing here transmits yet.
 * After the GNSS -- days spent reasoning above a radio whose antenna was the
 * fault -- the honest order is to prove this chain can hear real traffic before
 * anything is built on the assumption that it can, and before putting energy
 * into the air. svc_mesh_stats() exists so that proof is visible on the device
 * instead of inferred from a screen two layers up.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* What the radio actually is, not what we hoped: "SX1262", "LR2021"
     * (present but not driven yet), or "none". */
    const char *radio;
    bool        configured;

    /* What it was tuned to. Frequency in Hz because 869.61875 MHz is not round. */
    char        preset[24];
    uint32_t    freq_hz;
    uint32_t    bandwidth_hz;
    uint8_t     spread_factor;
    uint8_t     coding_rate;
    int8_t      tx_power_dbm;   /* what leaves the antenna, after the PA clamp */

    /* What it has heard. `malformed` is not noise to be hidden: a rising count
     * beside a rising `heard` is a wrong coding rate or a foreign network, and
     * telling them apart is most of what a first field test is for. */
    uint32_t    heard;
    uint32_t    malformed;
    int         last_rssi;
    float       last_snr;
    int64_t     last_heard_us;  /* esp_timer, 0 when nothing yet */

    uint32_t    airtime_ms;     /* transmitted this hour, for the 10% budget */
} svc_mesh_stats_t;

void svc_mesh_start(void);
void svc_mesh_stop(void);
bool svc_mesh_running(void);

/* Re-read the configuration and retune. Called when Settings changes a preset
 * or a channel, because a preset that does not reach the radio is a setting
 * that lies. */
void svc_mesh_reconfigure(void);

void svc_mesh_stats(svc_mesh_stats_t *out);

#ifdef __cplusplus
}
#endif
