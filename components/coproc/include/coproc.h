/* The P4's half of the co-processor link.
 *
 * The other half is `coproc/firmware`, and the protocol between them is
 * `rid_link` — one component, included by both, so a frame is built and
 * checked identically at each end.
 *
 * WHY THE UPDATE PATH EXISTS BEFORE THE RADIO. The P4 cannot put the
 * co-processor into download mode: only EN and WakeUp reach it and neither is
 * the GPIO9 boot strap. After the single manual flash documented in
 * coproc/README.md, `coproc_update()` is the ONLY way that firmware ever
 * changes again — including while it is being written. Building the sniffer
 * first would have made every iteration of it cost a USB-TTL adapter and two
 * button presses.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "rid_link.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Boot, before the shell: takes the link's DMA buffers while there is a block
 * for them. Powers nothing. */
void coproc_init(void);

/* Power-cycles the co-processor, brings the SDIO link up and waits for it to
 * answer. False leaves nothing running.
 *
 * The power cycle is not optional: esp-hosted or our own firmware, whatever
 * was on the other side was mid-conversation with somebody, and the link has
 * no way to ask it to start again. */
bool coproc_start(void);
void coproc_stop(void);

bool coproc_is_up(void);

/* The firmware string the co-processor reports. False if it does not answer. */
bool coproc_version(char *out, size_t cap);

/* WHOSE FIRMWARE ANSWERED THE BUS, for a link that came up and then would not
 * answer a request. LILYGO ships the co-processor with an ESP-AT SDIO slave
 * (coproc/README.md): it enumerates like ours and never speaks rid_link, and
 * the P4 cannot replace it -- only a USB-TTL adapter can. Decided on the stage
 * register our firmware writes before its slave is up (zero means not ours),
 * not on a timeout, which a busy or crashed firmware of ours would also give.
 * `hint`, if given, gets whatever text the chip pushed unasked -- for the log.
 * Needs the link up and the caller holding it, like every request. */
typedef enum {
    COPROC_FW_UNKNOWN = 0,   /* no link, or the register could not be read */
    COPROC_FW_OURS,
    COPROC_FW_FOREIGN,
} coproc_fw_t;
coproc_fw_t coproc_identify(char *hint, size_t cap);

/* coproc_identify() has said FOREIGN since this boot. Every request to that
 * chip would time out, and every retry costs a power cycle -- MEASURED on a
 * factory V1: svc_scan cycled the C6 every 6 s for as long as it was left. */
bool coproc_foreign(void);

/* Logs how far the co-processor's firmware got, read from registers rather
 * than from the packet path -- it has no console, because its SDIO slave holds
 * UART0's pins. */
void coproc_report(void);

/* The co-processor's most recent log line, pulled rather than pushed. The push
 * path (RID_LINK_MSG_LOG) is the right one until the thing being diagnosed is
 * a flood, which is exactly when it stops working -- see RID_LINK_REQ_LOG_TAIL. */
bool coproc_log_tail(char *out, size_t cap);

/* Push an image at `path` -- a co-processor image the Updates app found on the
 * card (os_update) -- into the co-processor's inactive slot and tell it to
 * boot that next. `progress` is called with 0..100 and may be NULL.
 *
 * The co-processor verifies a SHA-256 of the whole image before accepting it,
 * and confirms itself only once its own link is up — so a bad image is undone
 * by its bootloader rather than needing a screwdriver. This call returns after
 * the co-processor has accepted the image, not after it has booted it. */
bool coproc_update(const char *path, void (*progress)(int pct));

/* The same push, from an image linked into this application rather than from
 * the card.
 *
 * THIS IS THE ROUTE THAT DOES NOT NEED A PERSON. The card route needs somebody
 * to take the card out, copy a file onto it and press Install, which makes
 * every co-processor change cost a trip to a laptop; an image the P4 already
 * carries can be pushed the moment the two disagree about which firmware is
 * running. See os_update_boot() in components/os_update. */
bool coproc_update_image(const uint8_t *img, size_t len, void (*progress)(int pct));

/* The version string an ESP-IDF image carries in its own esp_app_desc_t. False
 * if `img` is not one. This is how the P4 knows whether the image it carries is
 * the image the co-processor is running, without either side being configured
 * with an answer that can go stale. */
bool coproc_image_version(const uint8_t *img, size_t len, char *out, size_t cap);

/* THE EXACT ANSWER TO "IS IT RUNNING THIS IMAGE". Both of these are the
 * app_elf_sha256 an ESP-IDF build writes into esp_app_desc_t -- one read out of
 * the image this app carries, the other asked of the co-processor -- so a
 * rebuild of an uncommitted tree changes them and a version string does not.
 *
 * coproc_app_sha() is false against a co-processor older than the request,
 * which is the case the version string is still there for. */
bool coproc_image_elf_sha(const uint8_t *img, size_t len, uint8_t out[32]);
bool coproc_app_sha(uint8_t out[32]);

/* --- how fast is this link, measured rather than assumed ------------------
 *
 * Asks the co-processor to send filler as fast as it can for `ms`
 * milliseconds and counts what arrives. This is the only honest source of a
 * throughput number for this bus: everything else it carries is produced by
 * radios at their own pace, so timing it measures the radios.
 *
 * `wire / reads` IS THE NUMBER THAT MATTERS MOST. On this bus the transaction
 * is the cost and the bytes inside it are nearly free, so the average size of
 * a read is what a change to the transport actually moved.
 *
 * IT NEEDS THE LINK TO ITSELF -- the caller must hold it (see
 * svc_scan_link_borrow), because a second task pumping the same bus will eat
 * some of the frames being counted and the answer will be quietly low. */
typedef struct {
    uint32_t frames;    /* link-test frames decoded */
    uint32_t payload;   /* their body bytes: what a caller would actually get */
    uint32_t wire;      /* bytes moved over SDIO, block padding included */
    uint32_t reads;     /* SDIO read transactions it took */
    uint32_t polls;     /* length-register reads, including the empty ones */
    uint32_t waits;     /* times it found nothing and waited on the interrupt */
    uint32_t us;        /* how long the window really was */

    /* WHERE THE TIME WENT, which is the only way to argue about this bus
     * without guessing. Every one of these was a guess first and wrong. */
    uint32_t us_avail;  /* asking how much is there */
    uint32_t us_take;   /* the bulk read itself */
    uint32_t us_wait;   /* clearing the interrupt and waiting on it */
    uint32_t us_parse;  /* COBS, CRC and dispatch */

    /* WHAT ARRIVED DAMAGED. A throughput number with these non-zero is not a
     * throughput number, it is a description of a bus being pushed too hard --
     * which is the only honest way to raise the clock. */
    uint32_t bad_crc, bad_cobs, bad_ver, overruns;
} coproc_link_test_t;

bool coproc_link_test(uint32_t ms, coproc_link_test_t *out);

/* --- what it heard ------------------------------------------------------
 *
 * Observations are delivered from coproc_poll(), on the caller's thread, so
 * nothing here runs on an interrupt and the callback may take the UI lock or
 * touch a table. `o` does not outlive the call.
 *
 * The co-processor forwards raw advertisement bytes rather than a parsed
 * record -- see rid_link_ble_obs_t for why -- so the P4 hands them to the
 * parsers it already has. */
/* THREE KINDS ON ONE CHANNEL, tagged rather than three callbacks: the P4 does
 * the same thing with all of them -- fold it into a table -- and a caller that
 * has to register three functions is a caller that can forget one. `kind` is
 * the RID_LINK_MSG_* the co-processor sent. */
typedef struct {
    uint8_t kind;
    union {
        rid_link_ble_obs_t ble;    /* RID_LINK_MSG_BLE_OBS  */
        rid_link_wifi_obs_t wifi;   /* RID_LINK_MSG_WIFI_OBS */
        rid_link_odid_t odid;   /* RID_LINK_MSG_ODID     */
        /* Not an observation, and it travels here anyway. A GATT walk's
         * results arrive unasked-for over several seconds, exactly like a
         * sighting, and they have to reach the same thread the tables live on.
         * A second delivery path would be a second ring, a second lost
         * counter, and one more thing to remember to drain. */
        rid_link_gatt_t gatt;   /* RID_LINK_MSG_GATT     */
    };
} coproc_obs_t;

typedef void (*coproc_obs_cb)(const coproc_obs_t *o);
void coproc_on_observation(coproc_obs_cb cb);

/* Reads whatever has arrived and dispatches it. Returns when the link is quiet
 * for `wait_ms` or after a batch, whichever comes first. */
void coproc_poll(uint32_t wait_ms);

/* The last STATUS heard. False before the first one arrives. */
bool coproc_status(rid_link_status_t *out);

/* Tells the co-processor which stack to run. It boots with none running --
 * COPROCESSOR §1.1 chose a boot negotiation over a strapping pin it does
 * not have and NVS that vanishes when it is reflashed -- so nothing is heard
 * until this is called.
 *
 * `radios` is a RID_LINK_RADIO_* mask: which ears to run. It matters because
 * the co-processor's two cannot listen at the same time -- one 2.4 GHz path,
 * and a BLE scan leaves a promiscuous Wi-Fi receiver nothing -- so they take
 * turns, and an ear nobody is reading costs the other one its share.
 *
 * False if it did not enter the MODE asked for. An ear that refused to start
 * is not a failure here: the mode was entered, half of it works, and which
 * half is in the status' `radios`. */
bool coproc_set_mode(uint8_t mode, uint8_t radios);   /* rid_link_mode_t */

/* --- the station, and the frames it carries ------------------------------
 *
 * The co-processor associates; the IP stack is here. So this half is two
 * things: a pair of requests that say which network, and a frame pipe that
 * carries 802.3 both ways with nothing of ours wrapped around it.
 *
 * MODE FIRST, ALWAYS. Both requests are refused by the far side unless it is
 * in RID_LINK_MODE_WIFI_STA: a station holds one channel and the Wi-Fi survey
 * hops, so the two cannot share the MAC, and a request that quietly changed
 * mode would change what the chip listens to without anybody deciding to.
 * coproc_set_mode() is how that decision is expressed and it is not implied by
 * these. BLE is a separate stack and is unaffected either way.
 *
 * The SSID is 32 OCTETS, not a string: it need not be text, need not be
 * printable and need not be terminated, so it comes with a length.
 *
 * A non-empty `username` makes it an Enterprise join (PEAP/TTLS): `password`
 * is then the EAP password and `identity` the outer identity, which the far
 * side replaces with the username when it is empty. NULL or empty for both is a
 * personal or open network. See RID_LINK_REQ_STA_CONNECT for how a
 * co-processor too old to know Enterprise reads it. */
bool coproc_sta_connect(
    const uint8_t *ssid, size_t ssid_len, const char *password, const char *identity, const char *username);
bool coproc_sta_disconnect(void);

/* Ask the co-processor to say again what the station is doing. The answer comes
 * back as a RID_LINK_MSG_STA through coproc_on_sta(), not in the reply, so
 * there is one shape of that answer and not two.
 *
 * It exists for signal strength, which is the only field here that moves while
 * somebody stands still. A screen showing the figure from the moment of
 * association is a screen telling you nothing about where you are now. */
bool coproc_sta_refresh(void);

/* Ask for a survey of the air WITHOUT leaving the network. The results arrive
 * as ordinary Wi-Fi observations through coproc_on_observation(), because that
 * is what they are -- see RID_LINK_REQ_STA_SCAN. */
bool coproc_sta_scan(void);

/* One frame to the air. False when the link refused it -- which is a dropped
 * packet, not an error: the stack above retransmits and there is nothing
 * useful to do here that it does not do better. */
bool coproc_eth_send(const uint8_t *frame, size_t len);

/* Frames and station state arrive on coproc_poll()'s thread, like everything
 * else. `frame` does not outlive the call.
 *
 * They are NOT delivered through coproc_obs_cb. An observation goes into a
 * table for a screen to draw later; a frame goes into lwIP now, from a
 * different subsystem, and folding the two together would mean svc_scan
 * holding a reference to the network stack in order to pass it along. */
typedef void (*coproc_eth_cb)(const uint8_t *frame, size_t len);
typedef void (*coproc_sta_cb)(const rid_link_sta_t *st);
void coproc_on_eth(coproc_eth_cb cb);
void coproc_on_sta(coproc_sta_cb cb);

/* --- GATT ---------------------------------------------------------------
 *
 * Sends one RID_LINK_REQ_GATT_* and waits only for the co-processor to say it
 * started. The answers come back through the observation callback, over the
 * seconds that follow -- a walk is a chain of round trips at the far device's
 * connection interval, and there is nothing here to block on.
 *
 * MUST BE CALLED ON WHOEVER OWNS THE LINK. Like every other request, it writes
 * to the bus and pumps for its reply; two tasks doing that to one link is the
 * bug svc_scan_link_borrow() exists to prevent. svc_scan posts these from its
 * link task for exactly that reason. */
bool coproc_gatt_request(uint8_t op, const void *arg, size_t arglen);

/* --- the management peripheral (RID_LINK_MSG_PERIPH, _PERIPH_DATA) ---------
 *
 * Its state changes and the file-service bytes a peer writes, delivered from
 * inside the link owner's pump like the other sinks. */
typedef void (*coproc_periph_cb)(const rid_link_periph_t *p);
typedef void (*coproc_periph_data_cb)(const uint8_t *data, size_t len);
void coproc_on_periph(coproc_periph_cb state, coproc_periph_data_cb data);

/* Bytes for the peer, at most RID_LINK_BODY_MAX. The link owner only. */
bool coproc_periph_send(const uint8_t *data, size_t len);

/* RID_LINK_REQ_PERIPH_* and RID_LINK_REQ_BOND_*: false for a refusal and for
 * a co-processor too old to answer. `out`/`outlen` take the RSP's bytes.
 * The link owner only. */
bool coproc_periph_request(uint8_t op, const void *arg, size_t arglen, uint8_t *out, size_t *outlen);

/* --- baseband capture (RID_LINK_MODE_SDR) -----------------------------------
 *
 * One burst, then its samples, I0 Q0 I1 Q1... into `iq` (2 * cap->n values).
 * The co-processor must already be in RID_LINK_MODE_SDR (coproc_set_mode()).
 * A timed burst (RID_LINK_SDR_AT) that was not taken -- RID_LINK_SDR_MISSED or
 * _EARLY in cap->flags -- is true with cap->n 0 and the clock in cap->now.
 * False for a refusal, a burst the radio did not finish, or no answer. The
 * link owner only. */
bool coproc_sdr_capture(const rid_link_sdr_req_t *req, rid_link_sdr_cap_t *cap, int16_t *iq);

#ifdef __cplusplus
}
#endif
