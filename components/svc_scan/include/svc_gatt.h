/*
 * svc_gatt — ask a device what it is, one device at a time.
 *
 * This is the request/response half of the radio link, and it exists as its own
 * thing because SCANNERS §11.7 reserves exactly this: everything else flows
 * C6 -> P4 as telemetry, and retrofitting a request channel after the protocol
 * is fixed is the expensive path.
 *
 * WHAT A REQUEST COSTS. A connection TRANSMITS. On the board the C6 leaves the
 * Remote ID sniffer's channel-hopping schedule for as long as the link is up,
 * so nothing here is ever automatic, ever a sweep, and ever on a timer. One
 * device, chosen by a person, is the whole contract (§11.9).
 *
 * WHERE IT RUNS. On the simulator, the bridge in sim/bridge — the same process
 * that scans, because two CBCentralManagers in separate processes do not
 * coexist, and the C6 has that same one-radio shape (§11.11). On the board, the
 * co-processor link.
 *
 * WHAT COMES BACK. The Device Information Service and Battery, which is what
 * the brief asked for, plus the whole discovered tree for the developer view.
 * Values are immutable for the life of the device — model, serial, hardware
 * revision never change — which is why §11.9 uses a cache, not polling.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A modest device has a handful of services and a few dozen characteristics.
 * Fixed sizes because a scanner must not let a stranger's device decide how
 * much memory it allocates — the same rule the advertisement parser follows. */
#define GATT_MAX_SVC  14
#define GATT_MAX_CHR  56
#define GATT_UUID_LEN 37     /* "0000180A-0000-1000-8000-00805F9B34FB" + NUL */
#define GATT_VAL_LEN  48
#define GATT_TEXT_LEN 64
#define GATT_LIVE_LEN 32     /* bytes of a live packet that are kept */

typedef enum {
    GATT_IDLE = 0,
    GATT_CONNECTING,
    GATT_DISCOVERING,
    GATT_READING,
    GATT_DONE,
    GATT_LIVE,        /* holding the link open for a notify characteristic */
    GATT_FAILED,
    GATT_CANCELLED,
} gatt_state_t;

/* Why a walk ended badly. The distinction matters on screen: a device that
 * demands a bond is a different thing from one that has left the room, and
 * §11.5 found the first is the common case. */
typedef enum {
    GATT_ERR_NONE = 0,
    GATT_ERR_GONE,        /* aged out between the tap and the request */
    GATT_ERR_CONNECT,     /* refused or unreachable */
    GATT_ERR_TIMEOUT,
    GATT_ERR_DISCOVER,
    GATT_ERR_DROPPED,     /* link lost mid-walk */
    GATT_ERR_AUTH,        /* insufficient authentication — it wants pairing */
    GATT_ERR_OTHER,
} gatt_err_t;

#define GATT_PROP_READ   (1u << 0)
#define GATT_PROP_WRITE  (1u << 1)
#define GATT_PROP_NOTIFY (1u << 2)

typedef struct {
    char uuid[GATT_UUID_LEN];
    uint8_t first_chr;      /* index into gatt_result_t.chr */
    uint8_t chr_count;
} gatt_svc_t;

typedef struct {
    char uuid[GATT_UUID_LEN];
    uint8_t svc;            /* index into gatt_result_t.svc */
    uint8_t props;          /* GATT_PROP_* */
    bool has_value;
    bool read_failed;    /* it advertised readable and then refused */
    char value[GATT_VAL_LEN];   /* decoded for text, hex otherwise */
} gatt_chr_t;

typedef struct {
    gatt_state_t state;
    gatt_err_t err;
    char err_text[GATT_TEXT_LEN];

    uint8_t addr[6];         /* the device this is about */
    uint8_t read_done, read_total;

    /* Device Information Service, the fields the brief named. Empty string
     * means the device did not offer it — which is different from offering it
     * and refusing to say, and `auth_refused` is how that shows. */
    char manufacturer[GATT_VAL_LEN];
    char model[GATT_VAL_LEN];
    char serial[GATT_VAL_LEN];
    char firmware[GATT_VAL_LEN];
    char hardware[GATT_VAL_LEN];
    char software[GATT_VAL_LEN];
    bool has_battery;
    uint8_t battery;              /* 0-100 */
    bool auth_refused;            /* at least one read wanted a bond */

    gatt_svc_t svc[GATT_MAX_SVC];
    uint8_t svc_count;
    gatt_chr_t chr[GATT_MAX_CHR];
    uint8_t chr_count;

    /* The live value. `live_uuid` is set from svc_gatt_live() to
     * svc_gatt_live_stop(), through a lost connection too, and the state and the
     * error are then the live link's. The packet is as it came: ble_value.h says
     * what it measures. */
    char live_uuid[GATT_UUID_LEN];
    uint8_t live_data[GATT_LIVE_LEN];
    uint8_t live_len;
    uint32_t live_updates;
} gatt_result_t;

/* Start a walk. Replaces any walk in progress — there is only ever one, because
 * there is only ever one radio.
 *
 * `addr_type` is the scan_addr_type_t the device was heard with, and it is not
 * decoration: the same six bytes address a different device depending on it,
 * so a connection made with the wrong one goes nowhere and times out. The
 * simulator's bridge ignores it — CoreBluetooth never discloses an address at
 * all, let alone its type — and the board needs it. */
void svc_gatt_request(const uint8_t addr[6], uint8_t addr_type);

/* Connect again and subscribe to one characteristic of the tree a finished walk
 * read. Nothing else is heard while it lasts. Calling it again after the
 * connection was lost tries again, with the last packet kept meanwhile. */
void svc_gatt_live(const char *chr_uuid);
/* Drop that link. What the walk read stays, and the state is GATT_DONE again. */
void svc_gatt_live_stop(void);

/* Drop the link and stop. Safe at any point, including when idle. */
void svc_gatt_cancel(void);
/* Close the session and erase its transient result. */
void svc_gatt_discard(void);

/* Fold in whatever the source has produced since the last call. Same shape as
 * svc_scan_poll: the caller owns the clock. */
void svc_gatt_poll(uint32_t now_ms);

const gatt_result_t *svc_gatt_result(void);

/* The sequence number of the current request. Every answer carries it, and
 * anything stamped with an older one is ignored — without that, a second walk
 * silently inherits the first device's model number. A link implementation
 * needs the same correlation, which is why it is exposed rather than hidden. */
uint32_t svc_gatt_seq(void);

/* True while a request is outstanding — the UI uses it to keep a second tap
 * from starting a second walk. */
bool svc_gatt_busy(void);

/* Whether this build can do GATT at all. The UI hides the button rather than
 * offering something that cannot happen — which is what it did on the board
 * until the link carried the request class. */
bool svc_gatt_available(void);

#ifdef ESP_PLATFORM
/* One piece of a walk, arrived from the co-processor. Called by svc_scan as it
 * drains the observation ring, on the thread the result is read from — never
 * from an interrupt and never from the link task. Records for an older
 * sequence number are dropped here rather than by the caller. */
struct rid_link_gatt_s;
void svc_gatt_ingest(const struct rid_link_gatt_s *g);
#endif

#ifdef __cplusplus
}
#endif
