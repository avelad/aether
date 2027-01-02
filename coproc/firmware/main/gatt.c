/*
 * GATT central: connect to one device, read what it says it is, disconnect.
 *
 * THE SHAPE IS DICTATED BY THE FAR END, NOT BY THIS CHIP. A walk is a chain of
 * round trips at the PERIPHERAL's connection interval -- discover services,
 * discover characteristics per service, read each interesting one -- and every
 * link in that chain is a callback from NimBLE's host task. So there is no
 * loop here and no waiting: each callback does its work, sends what it found,
 * and starts the next step. gatt_tick() exists only because a device may
 * accept a connection and then never answer, which no callback can notice.
 *
 * RESULTS ARE STREAMED, NOT COLLECTED. The whole tree is kilobytes against a
 * 244-byte frame, and -- the deciding reason -- a walk takes seconds, so a
 * screen that shows nothing until the end looks broken. Each service,
 * characteristic and value goes out the moment it arrives, tagged with the
 * request's sequence number so a stale answer cannot land in a new walk.
 *
 * ONLY THE NAMED CHARACTERISTICS ARE READ. Reading everything a chatty device
 * offers is dozens of round trips at an interval this end does not control,
 * and the result screen has no use for most of it. The list is the same one
 * the simulator's bridge uses, so both sources produce the same screen.
 */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "os/os_mbuf.h"

#include "gatt.h"
#include "link.h"
#include "rid_link.h"
#include "scan.h"
#include "wifi.h"

static const char *TAG = "gatt";

/* The states, errors and property bits come from rid_link, which is the one
 * component both firmwares compile -- see the note there. Shortened here only
 * because these names appear on nearly every line below. */
#define ST_IDLE        RID_LINK_GATT_ST_IDLE
#define ST_CONNECTING  RID_LINK_GATT_ST_CONNECTING
#define ST_DISCOVERING RID_LINK_GATT_ST_DISCOVERING
#define ST_READING     RID_LINK_GATT_ST_READING
#define ST_DONE        RID_LINK_GATT_ST_DONE
#define ST_LIVE        RID_LINK_GATT_ST_LIVE
#define ST_FAILED      RID_LINK_GATT_ST_FAILED
#define ST_CANCELLED   RID_LINK_GATT_ST_CANCELLED

#define ER_NONE     RID_LINK_GATT_ER_NONE
#define ER_CONNECT  RID_LINK_GATT_ER_CONNECT
#define ER_TIMEOUT  RID_LINK_GATT_ER_TIMEOUT
#define ER_DISCOVER RID_LINK_GATT_ER_DISCOVER
#define ER_DROPPED  RID_LINK_GATT_ER_DROPPED
#define ER_AUTH     RID_LINK_GATT_ER_AUTH
#define ER_OTHER    RID_LINK_GATT_ER_OTHER

#define PROP_READ   RID_LINK_GATT_PROP_READ
#define PROP_WRITE  RID_LINK_GATT_PROP_WRITE
#define PROP_NOTIFY RID_LINK_GATT_PROP_NOTIFY

/* HOW LONG A DEVICE GETS. Two numbers, because the failures are different: one
 * that never answers the connection is out of range or asleep, and one that
 * connects and then goes quiet is refusing without saying so. Both end the
 * walk, and both free the radio, which is the point. */
#define CONNECT_MS 8000
#define STEP_MS    6000

static uint8_t s_seq;
static uint8_t s_state = ST_IDLE;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static uint32_t s_generation;
static uint16_t s_closing = BLE_HS_CONN_HANDLE_NONE;
static bool s_start_pending, s_attempt_pending;
static uint32_t s_attempt_generation;
static ble_addr_t s_peer;
static uint32_t s_progress_ms;      /* when anything last happened */

/* WHAT THIS REMEMBERS, AND WHY SO LITTLE. The tree itself is the P4's to hold;
 * this keeps only what the next step needs -- the handle ranges to walk and the
 * handles to read. Bounded at the protocol's caps, so a device with a hundred
 * services costs the same memory as one with two. */
static struct {
    uint16_t start, end;
} s_svc[RID_LINK_GATT_MAX_SVC];
static uint8_t s_nsvc;

static struct {
    uint16_t val_handle;
    uint16_t end;                   /* of the characteristic, for its descriptors */
    uint8_t svc;
    uint8_t props;
    bool indicates;                 /* and does not notify: it wants another bit in the switch */
    char uuid[40];
} s_chr[RID_LINK_GATT_MAX_CHR];
static uint8_t s_nchr;
/* The handles above were read whole, from s_peer: a live value needs no second walk. */
static bool s_tree;

static uint8_t s_disc_i;            /* the service whose characteristics are due */
static uint8_t s_read_i;            /* the characteristic being read */
static uint8_t s_reads_done, s_reads_total;
static bool s_auth_refused;

/* The characteristic to hold a link open for; 0xFF while the link is a walk's. */
static uint8_t s_live_chr = 0xFF;
static uint16_t s_live_cccd;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* ------------------------------------------------------------------ output */

static void emit(uint8_t kind, uint8_t a, uint8_t b, uint8_t props, const char *text, size_t len)
{
    rid_link_gatt_t g = {.seq = s_seq, .kind = kind, .a = a, .b = b, .props = props};
    if (text && len) {
        if (len > RID_LINK_GATT_TEXT_MAX) {
            len = RID_LINK_GATT_TEXT_MAX;
        }
        memcpy(g.text, text, len);
        g.len = (uint8_t)len;
    }
    uint8_t body[RID_LINK_GATT_HDR + RID_LINK_GATT_TEXT_MAX];
    const size_t n = rid_link_gatt_encode(&g, body, sizeof body);
    /* QUEUED, NEVER BLOCKING: this runs on NimBLE's host task, and link_send()
     * waits for the P4 to collect the packet. Stalling here stalls the very
     * stack that is producing the answer. A dropped record loses one row on a
     * screen; a stalled host task loses the radio. */
    if (n) {
        link_send_queued(RID_LINK_MSG_GATT, body, n);
    }
}

static void say_state(uint8_t st, uint8_t err, const char *why)
{
    s_state = st;
    emit(RID_LINK_GATT_STATE, st, err, 0, why, why ? strlen(why) : 0);
}

static void say_progress(void)
{
    emit(RID_LINK_GATT_PROG, s_reads_done, s_reads_total, 0, NULL, 0);
}

/* THE SAME SPELLING THE SIMULATOR'S BRIDGE PRODUCES, which is CoreBluetooth's:
 * four uppercase hex digits for a 16-bit UUID and the dashed uppercase form for
 * a 128-bit one. NimBLE's own ble_uuid_to_str() writes "0x180a", and a P4 that
 * had to know which source a record came from in order to recognise the Device
 * Information Service is a P4 whose screen differs between the simulator and
 * the board -- which is exactly what the simulator is for. */
static size_t uuid_str(const ble_uuid_t *u, char *out, size_t cap)
{
    if (!u || cap < 40) {
        if (cap) {
            out[0] = '\0';
        }
        return 0;
    }
    switch (u->type) {
    case BLE_UUID_TYPE_16:
        return (size_t)snprintf(out, cap, "%04X", BLE_UUID16(u)->value);
    case BLE_UUID_TYPE_32:
        return (size_t)snprintf(out, cap, "%08lX", (unsigned long)BLE_UUID32(u)->value);
    case BLE_UUID_TYPE_128: {
        /* NimBLE holds the 128 bits least significant byte first; the printed
         * form is the other way round. */
        const uint8_t *v = BLE_UUID128(u)->value;
        return (size_t)snprintf(out, cap,
            "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", v[15], v[14], v[13],
            v[12], v[11], v[10], v[9], v[8], v[7], v[6], v[5], v[4], v[3], v[2], v[1], v[0]);
    }
    default:
        out[0] = '\0';
        return 0;
    }
}

/* The characteristics worth a round trip. Same list as the bridge's KNOWN, and
 * for the same reason: these are the ones the result screen names. */
static bool worth_reading(const char *uuid)
{
    static const char *const K[] = {
        "2A29",
        "2A24",
        "2A25",
        "2A26",
        "2A27",
        "2A28",
        "2A50",
        "2A19",
        "2A00",
        "2A01",
    };
    for (size_t i = 0; i < sizeof K / sizeof K[0]; i++) {
        if (strcmp(uuid, K[i]) == 0) {
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------- the ending */

static void release_radio(void)
{
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
        s_closing = s_conn;
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
    }
}

static void finish(uint8_t st, uint8_t err, const char *why)
{
    /* An already-finished walk stays finished. Several things can notice the
     * same failure -- the read callback, the disconnect event and the tick --
     * and a second ending would tell the P4 the walk failed after it had
     * already been told it succeeded. */
    if (s_state == ST_IDLE || s_state == ST_DONE || s_state == ST_FAILED || s_state == ST_CANCELLED) {
        return;
    }
    release_radio();
    s_tree |= st == ST_DONE;
    say_state(st, err, why);
    /* The sniffer takes the radio back on the next pass of radios_tick(),
     * which is within the second: nothing here restarts it, so a walk that
     * ends badly and a walk that ends well recover by the same path. */
}

/* ------------------------------------------------------------------ reads */

static void start_reads(void);
static void read_next(void);

/* Whether what it answered is that it wants a bond first. */
static bool wants_bond(int status)
{
    const int att = status - BLE_HS_ERR_ATT_BASE;
    return att == BLE_ATT_ERR_INSUFFICIENT_AUTHEN || att == BLE_ATT_ERR_INSUFFICIENT_AUTHOR ||
           att == BLE_ATT_ERR_INSUFFICIENT_ENC || att == BLE_ATT_ERR_INSUFFICIENT_KEY_SZ;
}

static int read_cb(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    if ((uintptr_t)arg != s_generation || conn != s_conn) {
        return 0;
    }
    if (s_state != ST_READING) {
        return 0;
    }
    s_progress_ms = now_ms();

    const uint8_t i = s_read_i;
    if (i >= s_nchr) {
        return 0;
    }

    if (err && err->status != 0) {
        /* A DEVICE THAT ADVERTISED READABLE AND THEN REFUSED is the common
         * case, not an anomaly -- most of them want a bond first. It is worth
         * telling apart from a link that died, because "pair with it" is
         * something a person can act on. */
        uint8_t flags = RID_LINK_GATT_V_FAILED;
        if (wants_bond(err->status)) {
            flags |= RID_LINK_GATT_V_AUTH;
            s_auth_refused = true;
        }
        emit(RID_LINK_GATT_VAL, i, flags, 0, NULL, 0);
    } else if (attr && attr->om) {
        uint8_t raw[RID_LINK_GATT_VAL_BYTES];
        uint16_t n = OS_MBUF_PKTLEN(attr->om); // NOLINT(bugprone-casting-through-void): NimBLE macro
        if (n > sizeof raw) {
            n = sizeof raw;
        }
        if (n && os_mbuf_copydata(attr->om, 0, n, raw) != 0) {
            n = 0;
        }

        char hex[RID_LINK_GATT_TEXT_MAX];
        for (uint16_t k = 0; k < n; k++) {
            snprintf(hex + k * 2, 3, "%02x", raw[k]);
        }
        emit(RID_LINK_GATT_VAL, i, RID_LINK_GATT_V_HAS, 0, hex, (size_t)n * 2);
    }

    s_reads_done++;
    say_progress();
    s_read_i++;
    read_next();
    return 0;
}

static void read_next(void)
{
    while (s_read_i < s_nchr) {
        if ((s_chr[s_read_i].props & PROP_READ) && worth_reading(s_chr[s_read_i].uuid)) {
            const int rc =
                ble_gattc_read(s_conn, s_chr[s_read_i].val_handle, read_cb, (void *)(uintptr_t)s_generation);
            if (rc == 0) {
                return;
            }
            /* The stack refused to even start it. Count it and move on rather
             * than end the walk: one unreadable characteristic is not a reason
             * to throw away the ones that did answer. */
            emit(RID_LINK_GATT_VAL, s_read_i, RID_LINK_GATT_V_FAILED, 0, NULL, 0);
            s_reads_done++;
            say_progress();
        }
        s_read_i++;
    }
    finish(
        ST_DONE, s_auth_refused ? ER_AUTH : ER_NONE, s_auth_refused ? "insufficient authentication" : NULL);
}

static void start_reads(void)
{
    s_reads_done = 0;
    s_reads_total = 0;
    for (uint8_t i = 0; i < s_nchr; i++) {
        if ((s_chr[i].props & PROP_READ) && worth_reading(s_chr[i].uuid)) {
            s_reads_total++;
        }
    }

    say_state(ST_READING, ER_NONE, NULL);
    say_progress();
    s_read_i = 0;
    read_next();
}

/* -------------------------------------------------------------- discovery */

static void disc_chrs_next(void);

static int chr_cb(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg)
{
    if ((uintptr_t)arg != s_generation || conn != s_conn) {
        return 0;
    }
    if (s_state != ST_DISCOVERING) {
        return 0;
    }
    s_progress_ms = now_ms();

    if (err && err->status == BLE_HS_EDONE) {
        /* This service is walked. The one before it can now be closed off:
         * NimBLE gives no end handle for a characteristic, and the next one's
         * definition handle is what bounds it. */
        s_disc_i++;
        disc_chrs_next();
        return 0;
    }
    if (err && err->status != 0) {
        /* One service refusing to enumerate is not the end of the tree. Skip
         * it: a device commonly hides one service behind a bond and offers the
         * rest freely, and the DIS is usually among the freely offered. */
        s_disc_i++;
        disc_chrs_next();
        return 0;
    }
    if (!chr || s_nchr >= RID_LINK_GATT_MAX_CHR) {
        return 0;
    }

    const uint8_t i = s_nchr;
    s_chr[i].val_handle = chr->val_handle;
    s_chr[i].end = s_svc[s_disc_i].end;
    s_chr[i].svc = s_disc_i;
    s_chr[i].props = 0;
    s_chr[i].indicates =
        (chr->properties & (BLE_GATT_CHR_PROP_NOTIFY | BLE_GATT_CHR_PROP_INDICATE)) == BLE_GATT_CHR_PROP_INDICATE;
    if (chr->properties & BLE_GATT_CHR_PROP_READ) {
        s_chr[i].props |= PROP_READ;
    }
    if (chr->properties & (BLE_GATT_CHR_PROP_WRITE | BLE_GATT_CHR_PROP_WRITE_NO_RSP)) {
        s_chr[i].props |= PROP_WRITE;
    }
    if (chr->properties & (BLE_GATT_CHR_PROP_NOTIFY | BLE_GATT_CHR_PROP_INDICATE)) {
        s_chr[i].props |= PROP_NOTIFY;
    }
    const size_t ul = uuid_str(&chr->uuid.u, s_chr[i].uuid, sizeof s_chr[i].uuid);

    /* Bound the previous characteristic in this service: everything between
     * its value handle and this one's definition is its descriptors, which is
     * where the notify switch lives. */
    if (i > 0 && s_chr[i - 1].svc == s_disc_i && chr->def_handle > 0) {
        s_chr[i - 1].end = (uint16_t)(chr->def_handle - 1);
    }

    s_nchr++;
    emit(RID_LINK_GATT_CHR, i, s_disc_i, s_chr[i].props, s_chr[i].uuid, ul);
    return 0;
}

static void disc_chrs_next(void)
{
    while (s_disc_i < s_nsvc) {
        const int rc = ble_gattc_disc_all_chrs(
            s_conn, s_svc[s_disc_i].start, s_svc[s_disc_i].end, chr_cb, (void *)(uintptr_t)s_generation);
        if (rc == 0) {
            return;
        }
        s_disc_i++;
    }
    if (s_nchr == 0) {
        finish(ST_FAILED, ER_DISCOVER, "nothing readable");
        return;
    }
    start_reads();
}

static int svc_cb(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg)
{
    if ((uintptr_t)arg != s_generation || conn != s_conn) {
        return 0;
    }
    if (s_state != ST_DISCOVERING) {
        return 0;
    }
    s_progress_ms = now_ms();

    if (err && err->status == BLE_HS_EDONE) {
        if (s_nsvc == 0) {
            finish(ST_FAILED, ER_DISCOVER, "no services");
            return 0;
        }
        s_disc_i = 0;
        disc_chrs_next();
        return 0;
    }
    if (err && err->status != 0) {
        finish(ST_FAILED, ER_DISCOVER, "discovery refused");
        return 0;
    }
    if (!svc || s_nsvc >= RID_LINK_GATT_MAX_SVC) {
        return 0;
    }

    char uuid[40];
    const size_t ul = uuid_str(&svc->uuid.u, uuid, sizeof uuid);
    s_svc[s_nsvc].start = svc->start_handle;
    s_svc[s_nsvc].end = svc->end_handle;
    emit(RID_LINK_GATT_SVC, s_nsvc, 0, 0, uuid, ul);
    s_nsvc++;
    return 0;
}

/* ------------------------------------------------------------------- live */

static int cccd_write_cb(
    uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)attr;
    if ((uintptr_t)arg != s_generation || conn != s_conn) {
        return 0;
    }
    if (err && err->status != 0) {
        finish(ST_FAILED, wants_bond(err->status) ? ER_AUTH : ER_OTHER, "it would not subscribe");
        return 0;
    }
    s_progress_ms = now_ms();
    say_state(ST_LIVE, ER_NONE, NULL);
    return 0;
}

static int dsc_cb(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val_handle,
    const struct ble_gatt_dsc *dsc, void *arg)
{
    (void)chr_val_handle;
    if ((uintptr_t)arg != s_generation || conn != s_conn) {
        return 0;
    }
    if (err && err->status == BLE_HS_EDONE) {
        if (s_live_cccd == 0) {
            finish(ST_FAILED, ER_OTHER, "no notify switch");
        }
        return 0;
    }
    if (err && err->status != 0) {
        finish(ST_FAILED, ER_OTHER, "no notify switch");
        return 0;
    }
    if (!dsc || s_live_cccd) {
        return 0;
    }

    /* 0x2902, the Client Characteristic Configuration. Writing 1 into it is
     * what "subscribe" actually is, and 2 for one that only indicates: a
     * medical thermometer, for one. */
    if (ble_uuid_u16(&dsc->uuid.u) == 0x2902) {
        s_live_cccd = dsc->handle;
        const uint8_t on[2] = {s_chr[s_live_chr].indicates ? 0x02 : 0x01, 0x00};
        if (ble_gattc_write_flat(
                s_conn, s_live_cccd, on, sizeof on, cccd_write_cb, (void *)(uintptr_t)s_generation) != 0) {
            finish(ST_FAILED, ER_OTHER, "it would not subscribe");
        }
    }
    return 0;
}

/* The link is up: look for the characteristic's switch and turn it on. */
static void subscribe(void)
{
    say_state(ST_DISCOVERING, ER_NONE, NULL);
    if (ble_gattc_disc_all_dscs(s_conn, s_chr[s_live_chr].val_handle, s_chr[s_live_chr].end, dsc_cb,
            (void *)(uintptr_t)s_generation) != 0) {
        finish(ST_FAILED, ER_OTHER, "no notify switch");
    }
}

/* --------------------------------------------------------------- the link */

static int gap_cb(struct ble_gap_event *ev, void *arg)
{
    bool ending_attempt = ev->type == BLE_GAP_EVENT_CONNECT && (uintptr_t)arg == s_attempt_generation;
    if (ev->type == BLE_GAP_EVENT_DISCONNECT && ev->disconnect.conn.conn_handle == s_closing) {
        s_closing = BLE_HS_CONN_HANDLE_NONE;
    }
    if ((uintptr_t)arg != s_generation) {
        if (ev->type == BLE_GAP_EVENT_CONNECT && ev->connect.status == 0) {
            s_closing = ev->connect.conn_handle;
            ble_gap_terminate(s_closing, BLE_ERR_REM_USER_CONN_TERM);
        }
        if (ending_attempt) {
            s_attempt_pending = false;
        }
        return 0;
    }
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (s_state != ST_CONNECTING) {
            if (ev->connect.status == 0) {
                s_closing = ev->connect.conn_handle;
                ble_gap_terminate(s_closing, BLE_ERR_REM_USER_CONN_TERM);
            }
            if (ending_attempt) {
                s_attempt_pending = false;
            }
            return 0;
        }
        if (ev->connect.status != 0) {
            s_conn = BLE_HS_CONN_HANDLE_NONE;
            finish(ST_FAILED, ER_CONNECT, "it would not answer");
            if (ending_attempt) {
                s_attempt_pending = false;
            }
            return 0;
        }
        s_conn = ev->connect.conn_handle;
        s_progress_ms = now_ms();
        if (ending_attempt) {
            s_attempt_pending = false;
        }
        if (s_live_chr != 0xFF) {
            subscribe();
            return 0;
        }
        s_nsvc = s_nchr = 0;
        say_state(ST_DISCOVERING, ER_NONE, NULL);
        if (ble_gattc_disc_all_svcs(s_conn, svc_cb, (void *)(uintptr_t)s_generation) != 0) {
            finish(ST_FAILED, ER_DISCOVER, "discovery would not start");
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        if (ev->disconnect.conn.conn_handle != s_conn) {
            return 0;
        }
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        /* A disconnect DURING a walk is the device leaving; a disconnect after
         * one is this firmware hanging up, which finish() already reported. */
        finish(ST_FAILED, ER_DROPPED, "the link dropped");
        return 0;

    case BLE_GAP_EVENT_NOTIFY_RX: {
        if (s_state != ST_LIVE || s_live_chr >= s_nchr) {
            return 0;
        }
        if (ev->notify_rx.attr_handle != s_chr[s_live_chr].val_handle) {
            return 0;
        }
        s_progress_ms = now_ms();

        uint8_t raw[RID_LINK_GATT_VAL_BYTES];
        uint16_t n = OS_MBUF_PKTLEN(ev->notify_rx.om); // NOLINT(bugprone-casting-through-void): NimBLE macro
        if (n > sizeof raw) {
            n = sizeof raw;
        }
        if (n && os_mbuf_copydata(ev->notify_rx.om, 0, n, raw) != 0) {
            n = 0;
        }
        char hex[RID_LINK_GATT_TEXT_MAX];
        for (uint16_t k = 0; k < n; k++) {
            snprintf(hex + k * 2, 3, "%02x", raw[k]);
        }
        emit(RID_LINK_GATT_LIVE, s_live_chr, 0, 0, hex, (size_t)n * 2);
        return 0;
    }

    case BLE_GAP_EVENT_MTU:
    default:
        return 0;
    }
}

/* Connects to s_peer. What for is s_live_chr's to say: a walk, or one value. */
static void connect_peer(uint8_t seq)
{
    /* A walk in progress loses. There is one radio, and the P4 does not send a
     * second request without a person having asked for it. */
    if (s_attempt_pending) {
        ble_gap_conn_cancel();
    }
    release_radio();
    s_generation++;
    s_state = ST_IDLE;
    s_seq = seq;
    s_progress_ms = now_ms();

    /* THE EARS STAND DOWN FIRST, and not as a courtesy: NimBLE refuses to
     * initiate a connection while a scan is running (BLE_HOST_ALLOW_CONNECT_
     * WITH_SCAN is off by default), and the Wi-Fi capture would be fighting
     * this connection for the same 2.4 GHz path the whole time. They come back
     * on their own -- radios_tick() resumes whichever ears are in service once
     * gatt_busy() goes false. */
    sniff_listen(false);
    wifi_sniff_listen(false);

    say_state(ST_CONNECTING, ER_NONE, NULL);
    s_start_pending = true;
}

bool gatt_connect(uint8_t seq, uint8_t addr_type, const uint8_t addr[6])
{
    if (!addr) {
        return false;
    }
    s_nsvc = s_nchr = s_disc_i = s_read_i = 0;
    s_reads_done = s_reads_total = 0;
    s_auth_refused = false;
    s_tree = false;
    s_live_chr = 0xFF;
    s_live_cccd = 0;

    /* MOST SIGNIFICANT BYTE FIRST on the wire, because that is what the P4
     * prints; NimBLE wants it the other way round. Same swap the observer
     * does, in the other direction. */
    ble_addr_t peer = {.type = addr_type};
    for (int i = 0; i < 6; i++) {
        peer.val[i] = addr[5 - i];
    }
    s_peer = peer;
    connect_peer(seq);
    return true;
}

bool gatt_live(uint8_t seq, const char *uuid)
{
    if (!uuid || !s_tree) {
        return false;
    }
    uint8_t i = 0;
    while (i < s_nchr && !(strcmp(s_chr[i].uuid, uuid) == 0 && (s_chr[i].props & PROP_NOTIFY))) {
        i++;
    }
    if (i == s_nchr) {
        return false;
    }
    s_live_chr = i;
    s_live_cccd = 0;
    connect_peer(seq);
    return true;
}

static bool begin_connection(void)
{
    s_start_pending = false;
    const struct ble_gap_conn_params params = {
        .scan_itvl = 0x0010,
        .scan_window = 0x0010,
        .itvl_min = BLE_GAP_INITIAL_CONN_ITVL_MIN,
        .itvl_max = BLE_GAP_INITIAL_CONN_ITVL_MAX,
        .latency = 0,
        .supervision_timeout = 0x0100, /* 2.56 s */
        .min_ce_len = 0x0010,
        .max_ce_len = 0x0300,
    };
    s_attempt_generation = s_generation;
    s_attempt_pending = true;
    const int rc = ble_gap_connect(
        BLE_OWN_ADDR_PUBLIC, &s_peer, CONNECT_MS, &params, gap_cb, (void *)(uintptr_t)s_generation);
    if (rc != 0) {
        s_attempt_pending = false;
        ESP_LOGW(TAG, "connect refused: %d", rc);
        finish(ST_FAILED, ER_CONNECT, "the radio would not start");
        return false;
    }
    return true;
}

void gatt_cancel(uint8_t seq)
{
    if (s_state == ST_IDLE) {
        return;
    }
    if (seq != 0 && seq != s_seq) {
        return; /* a stale cancel from an old walk */
    }
    /* Cancelling an attempt that has not connected yet needs its own call:
     * ble_gap_terminate() has no handle to work with. */
    if (s_state == ST_CONNECTING) {
        ble_gap_conn_cancel();
    }
    s_start_pending = false;
    release_radio();
    finish(ST_CANCELLED, ER_NONE, NULL);
    s_generation++;
    s_state = ST_IDLE;
}

bool gatt_busy(void)
{
    return s_closing != BLE_HS_CONN_HANDLE_NONE || s_attempt_pending || s_state == ST_CONNECTING ||
           s_state == ST_DISCOVERING || s_state == ST_READING || s_state == ST_LIVE;
}

void gatt_tick(uint32_t now)
{
    if (s_closing != BLE_HS_CONN_HANDLE_NONE) {
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(s_closing, &desc) != 0) {
            s_closing = BLE_HS_CONN_HANDLE_NONE;
        }
    }
    if (s_state == ST_CONNECTING && s_start_pending && s_closing == BLE_HS_CONN_HANDLE_NONE &&
        !s_attempt_pending) {
        begin_connection();
    }
    if (s_state != ST_CONNECTING && s_state != ST_DISCOVERING && s_state != ST_READING &&
        s_state != ST_LIVE) {
        return;
    }

    /* A LIVE SUBSCRIPTION HAS NO DEADLINE, on purpose: it is a person watching
     * a value change, and a characteristic that updates every thirty seconds
     * is not a fault. It ends when the P4 says so, or when the device leaves.
     * Every other state is a step that should have answered by now. */
    if (s_state == ST_LIVE) {
        return;
    }

    const uint32_t limit = (s_state == ST_CONNECTING) ? CONNECT_MS : STEP_MS;
    if ((uint32_t)(now - s_progress_ms) < limit) {
        return;
    }

    ESP_LOGW(TAG, "no answer in %ums, giving the radio back", (unsigned)limit);
    if (s_state == ST_CONNECTING) {
        ble_gap_conn_cancel();
    }
    s_start_pending = false;
    finish(ST_FAILED, ER_TIMEOUT, "it stopped answering");
}
