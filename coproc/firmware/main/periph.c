/*
 * The management peripheral (periph.h): one GATT service, two characteristics
 * and a tunnel.
 *
 * RX, written by the peer, carries file-service bytes to the P4; TX notifies
 * the P4's answers back. Both need an encrypted, authenticated link: the
 * stack refuses an unencrypted write with "insufficient authentication",
 * which is what makes the peer start pairing, and this file forwards nothing
 * before the encryption change says so.
 *
 * PAIRING IS LE SECURE CONNECTIONS WITH A PASSKEY THIS CHIP MAKES UP. The
 * co-processor has no screen, so the six digits go to the P4, which shows
 * them; the peer types them. A remembered peer (a bond, kept in this chip's
 * NVS) reconnects encrypted with no passkey; the P4 still asks the person to
 * allow the file service, every session.
 *
 * BONDING IS ON ONLY WHILE THE PERIPHERAL IS. The security settings are the
 * stack's, shared with the GATT walk's central role (gatt.c), and a walked
 * device that asks for security must not end up remembered: so they are set
 * when advertising starts and put back when the peripheral stops.
 */
#include "periph.h"

#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "gatt.h"
#include "link.h"
#include "rid_link.h"

static const char *TAG = "periph";

void ble_store_config_init(void);

#define INSTANCE    1          /* the scanner never advertises: instance 0 is free too */
#define ADV_ITVL    160        /* 100 ms in 0.625 ms units */
#define TX_RING     (32 * 1024) /* answers in flight: three 4 KB reads and change */
#define RX_CHUNK    512
#define RX_RING     (16 * 1024) /* writes without response the link has not taken yet */

/* a3e1xxxx-6b9c-4f2e-9a51-7d3c2f0e8b41, written little-endian as NimBLE wants */
#define UUID_BASE(b12, b13) 0x41, 0x8b, 0x0e, 0x2f, 0x3c, 0x7d, 0x51, 0x9a, 0x2e, 0x4f, 0x9c, 0x6b, b12, b13, 0xe1, 0xa3
static const ble_uuid128_t SVC_UUID = BLE_UUID128_INIT(UUID_BASE(0x01, 0x00));
static const ble_uuid128_t RX_UUID = BLE_UUID128_INIT(UUID_BASE(0x02, 0x00));
static const ble_uuid128_t TX_UUID = BLE_UUID128_INIT(UUID_BASE(0x03, 0x00));

static uint16_t s_tx_handle;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_mtu = 23;
static bool s_advertising;
static bool s_secure;
static bool s_subscribed;
static bool s_shown_passkey; /* this connection needed one: it was not remembered */
static bool s_registered;
static rid_link_periph_t s_rec;

static uint8_t *s_ring;
static size_t s_head, s_len;

/* Peer -> P4. A write without response cannot be refused, so what the link
 * does not take at once waits here. It never fills: the file service keeps
 * at most three 4 KB requests in flight, and waits for their answers. */
static uint8_t *s_rx;
static size_t s_rx_head, s_rx_len;
static SemaphoreHandle_t s_rx_lock;
static SemaphoreHandle_t s_lock; /* recursive: see drain() */
static bool s_draining;

/* ------------------------------------------------------------ to the P4 */

static void addr_msb(const ble_addr_t *a, uint8_t out[6])
{
    for (int i = 0; i < 6; i++) {
        out[i] = a->val[5 - i];
    }
}

static void report(uint8_t state, uint8_t why)
{
    s_rec.state = state;
    s_rec.why = why;
    if (state != RID_LINK_PERIPH_PASSKEY) {
        s_rec.passkey = 0;
    }
    uint8_t body[RID_LINK_PERIPH_HDR + RID_LINK_PERIPH_NAME_MAX];
    const size_t n = rid_link_periph_encode(&s_rec, body, sizeof body);
    if (n) {
        link_send_queued(RID_LINK_MSG_PERIPH, body, n);
    }
}

/* ------------------------------------------------------------ security */

static void security(bool on)
{
    ble_hs_cfg.sm_io_cap = on ? BLE_SM_IO_CAP_DISP_ONLY : BLE_SM_IO_CAP_NO_IO;
    ble_hs_cfg.sm_bonding = on;
    ble_hs_cfg.sm_mitm = on;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = on ? (BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID) : 0;
    ble_hs_cfg.sm_their_key_dist = on ? (BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID) : 0;
}

/* ------------------------------------------------------------ the tunnel */

static void ring_clear(void)
{
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    s_head = s_len = 0;
    xSemaphoreGiveRecursive(s_lock);
}

/* As many notifications as the stack takes. A slice leaves the ring only
 * once the stack has it; when it has no buffer, NOTIFY_TX or the tick tries
 * again.
 *
 * RE-ENTERED FROM INSIDE ITSELF: NimBLE raises NOTIFY_TX from within
 * ble_gatts_notify_custom(), on the calling task, and that event drains. So
 * the lock is recursive and the inner call returns at once: the outer loop is
 * still sending. A plain mutex there deadlocks this chip's main loop on the
 * first answer, and the link to the P4 with it. */
static void drain(void)
{
    if (!s_ring || s_conn == BLE_HS_CONN_HANDLE_NONE || !s_secure || !s_subscribed) {
        return;
    }
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    if (s_draining) {
        xSemaphoreGiveRecursive(s_lock);
        return;
    }
    s_draining = true;
    uint8_t slice[512];
    while (s_len) {
        size_t n = (size_t)s_mtu - 3;
        if (n > sizeof slice) {
            n = sizeof slice;
        }
        if (n > s_len) {
            n = s_len;
        }
        for (size_t i = 0; i < n; i++) {
            slice[i] = s_ring[(s_head + i) % TX_RING];
        }
        struct os_mbuf *om = ble_hs_mbuf_from_flat(slice, (uint16_t)n);
        if (!om) {
            break;
        }
        if (ble_gatts_notify_custom(s_conn, s_tx_handle, om) != 0) {
            break; /* the stack freed om; the slice stays in the ring */
        }
        s_head = (s_head + n) % TX_RING;
        s_len -= n;
    }
    s_draining = false;
    xSemaphoreGiveRecursive(s_lock);
}

void periph_tx(const uint8_t *data, size_t len)
{
    if (!s_ring || !s_secure) {
        return;
    }
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    if (len > TX_RING - s_len) {
        /* The file service's window keeps far less than this in flight; a
         * stream with a hole is worse than none, so the peer is dropped. */
        xSemaphoreGiveRecursive(s_lock);
        ESP_LOGE(TAG, "%u bytes do not fit: disconnecting", (unsigned)len);
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        return;
    }
    for (size_t i = 0; i < len; i++) {
        s_ring[(s_head + s_len + i) % TX_RING] = data[i];
    }
    s_len += len;
    xSemaphoreGiveRecursive(s_lock);
    drain();
}

/* What waits in the RX ring, to the P4, oldest first. One flusher at a time,
 * so the stream stays in order whichever task calls. */
static void rx_flush(void)
{
    if (!s_rx || xSemaphoreTake(s_rx_lock, 0) != pdTRUE) {
        return;
    }
    uint8_t buf[RX_CHUNK];
    while (s_rx_len) {
        size_t n = s_rx_len < sizeof buf ? s_rx_len : sizeof buf;
        for (size_t i = 0; i < n; i++) {
            buf[i] = s_rx[(s_rx_head + i) % RX_RING];
        }
        if (!link_send_waiting(RID_LINK_MSG_PERIPH_DATA, buf, n, 50)) {
            break; /* the tick or the next write tries again */
        }
        s_rx_head = (s_rx_head + n) % RX_RING;
        s_rx_len -= n;
    }
    xSemaphoreGive(s_rx_lock);
}

static int rx_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)attr;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR || conn != s_conn) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    if (!s_secure) {
        return BLE_ATT_ERR_INSUFFICIENT_AUTHEN;
    }
    uint8_t buf[RX_CHUNK];
    uint16_t n = 0;
    if (ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof buf, &n) != 0) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    xSemaphoreTake(s_rx_lock, portMAX_DELAY);
    const bool fits = n <= RX_RING - s_rx_len;
    if (fits) {
        for (uint16_t i = 0; i < n; i++) {
            s_rx[(s_rx_head + s_rx_len + i) % RX_RING] = buf[i];
        }
        s_rx_len += n;
    }
    xSemaphoreGive(s_rx_lock);
    if (!fits) {
        /* Past the file service's window: a client that ignores it. A stream
         * with a hole is worse than none. */
        ESP_LOGE(TAG, "receive ring full: disconnecting");
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
        return BLE_ATT_ERR_PREPARE_QUEUE_FULL;
    }
    rx_flush();
    return 0;
}

static int tx_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn;
    (void)attr;
    (void)ctxt;
    (void)arg;
    return BLE_ATT_ERR_READ_NOT_PERMITTED;
}

static const struct ble_gatt_svc_def SVCS[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &SVC_UUID.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            {
                .uuid = &RX_UUID.u,
                .access_cb = rx_access,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC |
                    BLE_GATT_CHR_F_WRITE_AUTHEN,
            },
            {
                .uuid = &TX_UUID.u,
                .access_cb = tx_access,
                .val_handle = &s_tx_handle,
                .flags = BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN,
            },
            {0},
        },
    },
    {0},
};

/* ------------------------------------------------------------ the peer's name */

/* The peer's GAP Device Name ("MacBook de …", "Pixel 8"), so the P4 can list
 * a remembered peer by name rather than by address. Phones and computers
 * expose it to the devices they connect to; one that does not stays nameless. */
static int name_read(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)arg;
    if (conn != s_conn || !s_secure) {
        return 1;
    }
    if (err->status == 0 && attr) {
        char name[RID_LINK_PERIPH_NAME_MAX + 1] = "";
        uint16_t n = 0;
        ble_hs_mbuf_to_flat(attr->om, name, RID_LINK_PERIPH_NAME_MAX, &n);
        name[n] = '\0';
        if (n) {
            memcpy(s_rec.name, name, sizeof s_rec.name);
            report(RID_LINK_PERIPH_SECURE, RID_LINK_PERIPH_WHY_NONE);
        }
        return 1; /* the first match is the one */
    }
    return 0;
}

/* ------------------------------------------------------------ the link */

/* The link is encrypted and authenticated: the session starts. */
static void secured(const struct ble_gap_conn_desc *desc)
{
    s_secure = true;
    s_rec.addr_type = desc->peer_id_addr.type;
    addr_msb(&desc->peer_id_addr, s_rec.addr);
    s_rec.bonded = !s_shown_passkey;
    s_rec.name[0] = '\0'; /* the peer's, from here on (rid_link.h) */
    report(RID_LINK_PERIPH_SECURE, RID_LINK_PERIPH_WHY_NONE);
    ble_gattc_read_by_uuid(s_conn, 1, 0xffff, BLE_UUID16_DECLARE(BLE_SVC_GAP_CHR_UUID16_DEVICE_NAME), name_read, NULL);
    drain();
}

static void stopped(uint8_t why)
{
    s_advertising = false;
    s_secure = s_subscribed = false;
    s_conn = BLE_HS_CONN_HANDLE_NONE;
    ring_clear();
    if (s_rx_lock) {
        xSemaphoreTake(s_rx_lock, portMAX_DELAY);
        s_rx_head = s_rx_len = 0;
        xSemaphoreGive(s_rx_lock);
    }
    security(false);
    memset(s_rec.addr, 0, sizeof s_rec.addr);
    s_rec.bonded = 0;
    report(RID_LINK_PERIPH_OFF, why);
}

static int gap_event(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    struct ble_gap_conn_desc desc;
    switch (ev->type) {
    case BLE_GAP_EVENT_ADV_COMPLETE:
        s_advertising = false;
        if (ev->adv_complete.reason == BLE_HS_ETIMEOUT && s_conn == BLE_HS_CONN_HANDLE_NONE) {
            stopped(RID_LINK_PERIPH_WHY_TIMEOUT);
        }
        return 0;

    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status != 0) {
            stopped(RID_LINK_PERIPH_WHY_GONE);
            return 0;
        }
        s_conn = ev->connect.conn_handle;
        s_advertising = false;
        /* Not s_subscribed: a remembered peer's subscription is restored when
         * the link encrypts, which can come before this event (ENC_CHANGE);
         * stopped() clears it when a connection ends. */
        s_secure = s_shown_passkey = false;
        s_mtu = 23;
        s_rec.mtu = 23;
        if (ble_gap_conn_find(s_conn, &desc) == 0) {
            s_rec.addr_type = desc.peer_ota_addr.type;
            addr_msb(&desc.peer_ota_addr, s_rec.addr);
        }
        report(RID_LINK_PERIPH_CONNECTED, RID_LINK_PERIPH_WHY_NONE);
        if (ble_gap_conn_find(s_conn, &desc) == 0 && desc.sec_state.encrypted && desc.sec_state.authenticated) {
            /* Encrypted before this event (see ENC_CHANGE): nothing to ask. */
            secured(&desc);
        } else {
            /* Ask at once: a remembered peer restores encryption without a
             * word, and a new one starts pairing before its first write. */
            ble_gap_security_initiate(s_conn);
        }
        /* THE LINK'S SPEED IS NEGOTIATED, AND NOBODY ASKS FOR US. Left alone
         * the ATT MTU stays 23 and a 512-byte write becomes 29 round trips;
         * so this side asks for a large MTU, long link-layer packets and a
         * short interval. The peer grants what it will (MTU and CONN_UPDATE
         * say what it did). */
        ble_gattc_exchange_mtu(s_conn, NULL, NULL);
        ble_gap_set_data_len(s_conn, 251, 2120);
        /* The 2 Mbit/s PHY halves each packet's time on air; a peer that
         * cannot keeps 1M. */
        ble_gap_set_prefered_le_phy(s_conn, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_CODED_ANY);
        {
            const struct ble_gap_upd_params up = {
                .itvl_min = 12, /* 15 ms, the shortest phones and computers grant */
                .itvl_max = 24, /* 30 ms */
                .latency = 0,
                .supervision_timeout = 400, /* 4 s */
            };
            ble_gap_update_params(s_conn, &up);
        }
        return 0;

    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (ev->passkey.params.action == BLE_SM_IOACT_DISP) {
            struct ble_sm_io io = {.action = BLE_SM_IOACT_DISP, .passkey = esp_random() % 1000000};
            s_shown_passkey = true;
            s_rec.passkey = io.passkey;
            report(RID_LINK_PERIPH_PASSKEY, RID_LINK_PERIPH_WHY_NONE);
            ble_sm_inject_io(ev->passkey.conn_handle, &io);
        }
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        /* ENCRYPTION CAN COME BEFORE CONNECT. With the extended-advertising
         * API NimBLE holds CONNECT back until the advertising set reports its
         * end, and a remembered peer can encrypt in between. Then CONNECT,
         * which finds the link encrypted, starts the session; starting it
         * here would be undone by CONNECT a moment later. */
        if (ev->enc_change.conn_handle != s_conn) {
            if (ev->enc_change.status != 0) {
                ble_gap_terminate(ev->enc_change.conn_handle, BLE_ERR_AUTH_FAIL);
            }
            return 0;
        }
        /* A REMEMBERED PEER OFTEN ENCRYPTS BEFORE OUR SECURITY REQUEST IS
         * ANSWERED, and that request then times out 30 s later as a failed
         * ENC_CHANGE on a link that is fine. Only a link that is not
         * encrypted and authenticated has failed. */
        if (ev->enc_change.status != 0 && s_secure && ble_gap_conn_find(ev->enc_change.conn_handle, &desc) == 0 &&
            desc.sec_state.encrypted && desc.sec_state.authenticated) {
            ESP_LOGI(TAG, "security request ended (%d); the link is already encrypted", ev->enc_change.status);
            return 0;
        }
        if (ev->enc_change.status != 0 || ble_gap_conn_find(ev->enc_change.conn_handle, &desc) != 0 ||
            !desc.sec_state.authenticated) {
            ESP_LOGW(TAG, "pairing failed: %d", ev->enc_change.status);
            s_rec.why = RID_LINK_PERIPH_WHY_PAIRING;
            ble_gap_terminate(ev->enc_change.conn_handle, BLE_ERR_AUTH_FAIL);
            return 0;
        }
        if (!s_secure) {
            secured(&desc);
        }
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING:
        /* The peer forgot us but we remember it: forget the old keys and pair
         * again, with a passkey, rather than refuse someone who re-paired. */
        if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &desc) == 0) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (ev->subscribe.attr_handle == s_tx_handle) {
            ESP_LOGI(TAG, "notifications %s", ev->subscribe.cur_notify ? "on" : "off");
            s_subscribed = ev->subscribe.cur_notify;
            drain();
        }
        return 0;

    case BLE_GAP_EVENT_MTU:
        s_mtu = ev->mtu.value;
        s_rec.mtu = ev->mtu.value;
        ESP_LOGI(TAG, "MTU %u", s_mtu);
        if (s_secure) {
            report(RID_LINK_PERIPH_SECURE, RID_LINK_PERIPH_WHY_NONE);
        }
        return 0;

    case BLE_GAP_EVENT_PHY_UPDATE_COMPLETE:
        ESP_LOGI(TAG, "PHY tx %u rx %u (status %d)", ev->phy_updated.tx_phy, ev->phy_updated.rx_phy,
            ev->phy_updated.status);
        return 0;

    case BLE_GAP_EVENT_DATA_LEN_CHG:
        ESP_LOGI(TAG, "link-layer packets: tx %u B, rx %u B", ev->data_len_chg.max_tx_octets,
            ev->data_len_chg.max_rx_octets);
        return 0;

    case BLE_GAP_EVENT_CONN_UPDATE:
        if (ble_gap_conn_find(ev->conn_update.conn_handle, &desc) == 0) {
            ESP_LOGI(TAG, "interval %u.%02u ms, latency %u", desc.conn_itvl * 125 / 100, desc.conn_itvl * 125 % 100,
                desc.conn_latency);
        }
        return 0;

    case BLE_GAP_EVENT_NOTIFY_TX:
        drain();
        return 0;

    case BLE_GAP_EVENT_DISCONNECT: {
        const bool failed = s_rec.why == RID_LINK_PERIPH_WHY_PAIRING || !s_secure;
        stopped(failed ? RID_LINK_PERIPH_WHY_PAIRING : RID_LINK_PERIPH_WHY_GONE);
        return 0;
    }

    default:
        return 0;
    }
}

/* ------------------------------------------------------------ the API */

void periph_register(void)
{
    if (s_registered) {
        return;
    }
    s_lock = xSemaphoreCreateRecursiveMutex();
    s_ring = malloc(TX_RING);
    s_rx_lock = xSemaphoreCreateMutex();
    s_rx = malloc(RX_RING);
    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(SVCS);
    if (rc == 0) {
        rc = ble_gatts_add_svcs(SVCS);
    }
    if (rc != 0 || !s_lock || !s_ring || !s_rx_lock || !s_rx) {
        ESP_LOGE(TAG, "not registered (%d)", rc);
        return;
    }
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_store_config_init();
    security(false);
    s_registered = true;
}

bool periph_start(const char *name, uint16_t timeout_s)
{
    if (!s_registered || !ble_hs_synced() || gatt_busy()) {
        report(RID_LINK_PERIPH_OFF, RID_LINK_PERIPH_WHY_RADIO);
        return false;
    }
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
        return true; /* already connected: the P4's screen came back */
    }
    if (s_advertising) {
        ble_gap_ext_adv_stop(INSTANCE);
    }
    memset(&s_rec, 0, sizeof s_rec);
    strncpy(s_rec.name, name, RID_LINK_PERIPH_NAME_MAX);
    ble_svc_gap_device_name_set(s_rec.name);
    security(true);

    const struct ble_gap_ext_adv_params params = {
        .connectable = 1,
        .scannable = 1,
        .legacy_pdu = 1, /* every phone and computer hears a legacy advertisement */
        .itvl_min = ADV_ITVL,
        .itvl_max = ADV_ITVL,
        .own_addr_type = BLE_OWN_ADDR_PUBLIC,
        .primary_phy = BLE_HCI_LE_PHY_1M,
        .secondary_phy = BLE_HCI_LE_PHY_1M,
        .tx_power = 127, /* the controller's default */
    };
    int rc = ble_gap_ext_adv_configure(INSTANCE, &params, NULL, gap_event, NULL);

    /* The service in the advertisement, so a page can ask the browser for
     * exactly these devices; the name in the scan response, for the list. */
    struct ble_hs_adv_fields adv = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .uuids128 = &SVC_UUID,
        .num_uuids128 = 1,
        .uuids128_is_complete = 1,
    };
    struct ble_hs_adv_fields rsp = {
        .name = (const uint8_t *)s_rec.name,
        .name_len = (uint8_t)strlen(s_rec.name),
        .name_is_complete = 1,
    };
    struct os_mbuf *a = os_msys_get_pkthdr(31, 0);
    struct os_mbuf *r = os_msys_get_pkthdr(31, 0);
    if (rc == 0 && a && r && ble_hs_adv_set_fields_mbuf(&adv, a) == 0 && ble_hs_adv_set_fields_mbuf(&rsp, r) == 0) {
        rc = ble_gap_ext_adv_set_data(INSTANCE, a);
        a = NULL;
        if (rc == 0) {
            rc = ble_gap_ext_adv_rsp_set_data(INSTANCE, r);
            r = NULL;
        }
        if (rc == 0) {
            rc = ble_gap_ext_adv_start(INSTANCE, timeout_s * 100, 0); /* 10 ms units */
        }
    } else if (rc == 0) {
        rc = BLE_HS_ENOMEM;
    }
    os_mbuf_free_chain(a);
    os_mbuf_free_chain(r);
    if (rc != 0) {
        ESP_LOGE(TAG, "advertising failed: %d", rc);
        security(false);
        report(RID_LINK_PERIPH_OFF, RID_LINK_PERIPH_WHY_RADIO);
        return false;
    }
    s_advertising = true;
    ESP_LOGI(TAG, "advertising as \"%s\" for %u s", s_rec.name, timeout_s);
    report(RID_LINK_PERIPH_ADVERTISING, RID_LINK_PERIPH_WHY_NONE);
    return true;
}

void periph_stop(void)
{
    if (s_advertising) {
        ble_gap_ext_adv_stop(INSTANCE);
    }
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        return; /* DISCONNECT reports OFF */
    }
    if (s_advertising || s_rec.state != RID_LINK_PERIPH_OFF) {
        stopped(RID_LINK_PERIPH_WHY_NONE);
    }
}

bool periph_busy(void)
{
    return s_advertising || s_conn != BLE_HS_CONN_HANDLE_NONE;
}

size_t periph_bonds(uint8_t *out, size_t cap)
{
    ble_addr_t peers[RID_LINK_BOND_MAX];
    int n = 0;
    if (!s_registered || ble_store_util_bonded_peers(peers, &n, RID_LINK_BOND_MAX) != 0) {
        n = 0;
    }
    rid_link_bond_t b[RID_LINK_BOND_MAX];
    for (int i = 0; i < n; i++) {
        b[i].type = peers[i].type;
        addr_msb(&peers[i], b[i].addr);
    }
    return rid_link_bonds_encode(b, (size_t)n, out, cap);
}

bool periph_forget(const uint8_t *type_addr)
{
    if (!s_registered) {
        return false;
    }
    if (!type_addr) {
        if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
            ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        }
        return ble_store_clear() == 0;
    }
    ble_addr_t a = {.type = type_addr[0]};
    for (int i = 0; i < 6; i++) {
        a.val[i] = type_addr[6 - i];
    }
    /* Also drops the connection, when it is this peer's. */
    const int rc = ble_gap_unpair(&a);
    return rc == 0 || rc == BLE_HS_ENOENT;
}

void periph_tick(uint32_t now_ms)
{
    (void)now_ms;
    if (s_rx_len) {
        rx_flush();
    }
    if (s_len) {
        drain();
    }
}
