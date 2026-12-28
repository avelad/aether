/*
 * os_svc — which radios and background services the user allows to run.
 *
 * Two places switch these (Settings and the control-centre tiles) and both used
 * to write straight to NVS through their own private copy of the same two
 * accessors. Nothing ever read them: the services ran regardless, so the
 * switches were decoration. This is the storage and policy half of the
 * supervisor that was missing; os_core is the half that acts on it.
 *
 * It lives in its own component rather than in os_core because os_core already
 * depends on os_ctrl, and os_ctrl needs to read the flags — putting them in
 * os_core would close a dependency cycle.
 *
 * `dflt` is what an untouched device does, and it is a real question here: NVS
 * cannot tell "never set" from "set to 0" unless you look at the return code,
 * which the two old copies did not.
 *
 * ---------------------------------------------------------------- the radios
 *
 * Four transmitters and two things that only listen. What matters is which
 * chip each one is, because that is what decides what can run beside what
 * (ARCHITECTURE §2, §8.1):
 *
 *   Remote ID  ] the SAME chip, the C6 (C5 on the AIR), and one 2.4 GHz
 *   Wi-Fi      ] antenna. What that antenna is doing is a MODE, and the P4
 *   Bluetooth  ] picks it:
 *
 *       Remote ID          both sniffers, taking turns; no association
 *       Wi-Fi              a station, associable
 *       Bluetooth          a BLE observer
 *       Wi-Fi + Bluetooth  a station and an observer, sharing the antenna
 *                          through the controller's coexistence scheduler
 *       airplane / none    the rail is off
 *
 *   The Wi-Fi MAC is the only genuinely exclusive part: a promiscuous survey
 *   hops channels and an association holds one, so Remote ID's Wi-Fi ear and
 *   a station cannot both exist. BLE is a separate stack and coexists with
 *   either.
 *
 *   Meshtastic — LoRa on its own chip (an SX1262 or an LR2021), so it
 *                is free to run beside any of the above.
 *   Ethernet   — the P4's own MAC and an IP101 PHY. Not a radio at all, and
 *                svc_net touches no co-processor: this is why "I need the
 *                internet" does not force Wi-Fi on and Remote ID off.
 *   GNSS       — a receiver. It emits nothing, which is why airplane mode
 *                leaves it alone, as iOS and Android do.
 *
 * So the one exclusion is Wi-Fi/Bluetooth against Remote ID -- the Wi-Fi MAC
 * cannot do both jobs -- and it is the hardware's, not a policy we chose.
 * os_radio_set() enforces it rather than leaving each caller to remember.
 *
 * UNVERIFIED, needs the board: ARCHITECTURE §2 leaves open whether the base
 * board's SKY13453 antenna switch forces LoRa and the C6 to share a path in a
 * way that breaks concurrent RX. If it does, Meshtastic becomes exclusive with
 * Remote ID too and this model needs a third arm.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- background services (plain persisted preferences) --- */

bool os_svc_enabled(const char *key, bool dflt);
void os_svc_set_enabled(const char *key, bool on);

/* --- radios --- */

typedef enum {
    OS_RADIO_RID = 1u << 0,   /* C6 sniffer: Remote ID, and the scanner feeds */
    OS_RADIO_WIFI = 1u << 1,   /* C6 hosted: Wi-Fi station — internet          */
    OS_RADIO_BT = 1u << 2,   /* C6 hosted: Bluetooth host — connections/GATT */
    OS_RADIO_MESH = 1u << 3,   /* LoRa, its own chip                           */
} os_radio_t;

/* Everything the C6 owns. Turning any of these on settles the chip's mode. */
#define OS_RADIO_C6 (OS_RADIO_RID | OS_RADIO_WIFI | OS_RADIO_BT)
/* The hosted-mode pair: these two can be on together, neither with Remote ID. */
#define OS_RADIO_HOSTED (OS_RADIO_WIFI | OS_RADIO_BT)

bool os_radio_on(os_radio_t r);

/* Switch one radio. Enforces the C6's single-mode rule and clears airplane mode
 * only if you ask for that separately — turning a radio back on by hand while
 * airplane mode is set is allowed and remembered, as on a phone. */
void os_radio_set(os_radio_t r, bool on);

/* A radio lent to the app on screen: os_radio_on() says off and the hardware
 * follows, while the person's choice stays in NVS, so a reset brings it back.
 * os_radio_resume() ends every loan; the shell calls it when a card app closes.
 * os_radio_set() on the same radio, or airplane mode, ends the loan too: what
 * the person chooses wins. */
void os_radio_pause(os_radio_t r);
void os_radio_resume(void);

/* True if any of the bits is on. Apps that work off more than one radio ask
 * with a mask: the Wi-Fi scanner lists networks from the sniffer OR from a
 * station scan, so either will do. */
bool os_radio_any(uint32_t mask);

/* RADIOS THAT ARE ON AND STILL CANNOT WORK. A V1 whose C6 runs LILYGO's factory
 * firmware has its three co-processor radios switched on and nothing behind
 * them (os_update finds out and sets OS_RADIO_C6 here). The switches keep
 * meaning what the person chose; an app that needs one of these asks
 * os_radio_usable(), which is os_radio_any() minus this mask, and the launcher
 * dims it with the reason. */
void os_radio_set_unusable(uint32_t mask);
uint32_t os_radio_unusable(void);
bool os_radio_usable(uint32_t mask);

/* Airplane mode: every transmitter off — the whole C6 and LoRa. GNSS and
 * Ethernet are untouched because neither emits. Setting it off does NOT restore
 * what was on before; that is deliberate, so leaving airplane mode cannot
 * surprise anyone by starting a radio. */
bool os_airplane(void);
void os_airplane_set(bool on);

/* Make the hardware agree with the preferences. Call once at startup, after
 * board_init(): NVS survives a reboot and the rails do not, so a device left in
 * airplane mode otherwise comes back with its co-processor powered. Every
 * os_radio_set() and os_airplane_set() reconciles on its own from then on. */
void os_radio_apply(void);

/* WHO LETS GO OF THE CO-PROCESSOR BEFORE ITS RAIL IS CUT.
 *
 * The C6 is not only a rail: while the receiver or a Wi-Fi station holds the
 * SDIO link, cutting its power under them leaves a task pumping a chip that is
 * not there. MEASURED on V1: airplane mode with a network joined would keep
 * net_hosted polling a dead bus for good -- a timeout error every few
 * milliseconds and a status still reading "connected".
 *
 * So when no radio wants the co-processor, the rail is not cut here
 * if a release is registered: the release asks every user to stop, and the last
 * one to let go of the link cuts the rail itself (coproc_stop()). os_svc sits
 * below all of them and cannot name them, hence a hook. Called on the UI task,
 * so it must only ask, never wait. With none registered the rail is cut at
 * once, which is right at boot, before anything has touched the link. */
void os_svc_set_coproc_release(void (*release)(void));

/* ------------------------------------------------------- who has which chip
 *
 * A radio switched on is not a radio in use. Meshtastic's LR2021 is lent to
 * the Walkie, Sub-GHz, Espectro and the ADS-B receiver; the keyboard's CC1101,
 * nRF24 and NFC reader each serve one app at a time. This registry says who
 * holds each chip right now, so the status bar can show the user and not the
 * setting.
 *
 * A claim is an app id (os_app_t.id): the shell takes the icon and the name
 * from the app, so nothing here is localized. FOREGROUND claims belong to the
 * app on screen and the shell drops them when it closes, whether the app did
 * or not. A BACKGROUND claim (the ADS-B receiver) outlives its app.
 *
 * THE APP ON SCREEN COMES FIRST. A foreground claim on the LR2021 reserves it
 * (board_lora_reserve): a background holder gives it back and waits until the
 * last foreground claim on it is released.
 *
 * LVGL task only. */
typedef enum {
    OS_CHIP_LORA = 0,   /* the LR2021 (or SX1262) Meshtastic runs on   */
    OS_CHIP_CC1101,     /* keyboard accessory, sub-GHz                  */
    OS_CHIP_NRF24,      /* keyboard accessory, 2.4 GHz                  */
    OS_CHIP_NFC,        /* ST25R3916, keyboard accessory or AIR onboard */
    OS_CHIP_COUNT,
} os_chip_t;

typedef struct {
    os_chip_t chip;
    const char *owner;      /* app id; a string literal that outlives the claim */
    bool background;
    bool tx;         /* transmitting right now */
} os_chip_use_t;

#define OS_CHIP_USES_MAX 8

/* Claim `chip` for `owner`. Claiming again only updates `background`. */
void os_chip_claim(os_chip_t chip, const char *owner, bool background);
void os_chip_release(os_chip_t chip, const char *owner);
/* Every foreground claim -- the shell calls it when the app on screen closes. */
void os_chip_release_foreground(void);
/* Mark `owner`'s claims as transmitting or not. */
void os_chip_set_tx(const char *owner, bool tx);
/* The claims, oldest first. Returns how many were copied. */
int os_chip_uses(os_chip_use_t *out, int max);
/* The foreground claim on `chip`, or NULL. */
const char *os_chip_foreground(os_chip_t chip);
/* Bumped on every change, for a reader that redraws only when needed. */
uint32_t os_chip_revision(void);

/* The unwanted-tracker watch. On by default: it is receive-only and its whole
 * value is being on when you did not think to switch it on. */
#define OS_SVC_TRACKERS      "trk"
#define OS_SVC_TRACKERS_DFLT true

/* The wired driver. ON by default: a cable somebody plugged in is a cable they
 * want used, and unlike every radio here it costs nothing to have running --
 * it never touches the co-processor, so the radios carry on as they were. */
#define OS_SVC_ETH      "eth"
#define OS_SVC_ETH_DFLT true

#define OS_SVC_MESH      "mesh_bg"
#define OS_SVC_MESH_DFLT false

/* Remote ID's default is ON: it is a receive-only safety feature, and a
 * handheld that is silently not listening for aircraft is worse than one that
 * says it isn't. */
#define OS_SVC_RID      "rid_bg"
#define OS_SVC_RID_DFLT true

#ifdef __cplusplus
}
#endif
