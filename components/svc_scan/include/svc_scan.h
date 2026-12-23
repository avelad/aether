/*
 * svc_scan — the one consumer of the radio link, and the owner of what it saw.
 *
 * SCANNERS §9.6 and §10.6: this is deliberately born as svc_scan rather
 * than svc_rid. Three apps and Settings' network picker read from it, so a
 * Remote-ID-shaped service retrofitted later would be expensive in four places
 * at once.
 *
 * WHERE THE BYTES COME FROM. On the simulator, the Mac's own Wi-Fi and
 * Bluetooth radios, through the bridge in sim/bridge — real networks, real
 * advertisements, parsed by the firmware's own ble_adv. On the board, the C6
 * link, once it exists; until then the board has no source and the tables stay
 * empty. Nothing here ever invents a device.
 *
 * No LVGL and no ESP-IDF here on purpose: the caller passes the clock in, as
 * everything else in this subsystem does.
 */
#pragma once

#include "rid_table.h"
#include "scan_table.h"

#ifdef __cplusplus
extern "C" {
#endif

/* How long a device or network stays listed after its last sighting. Long
 * enough to survive a missed advertisement or two from a slow beacon, short
 * enough that "42 nearby" means now and not the last ten minutes. */
#define SVC_SCAN_DEV_TTL_MS 30000
#define SVC_SCAN_NET_TTL_MS 60000
/* Longer for aircraft: a transmitter rotating through four technologies is out
 * of a receiver's reach for minutes at a time without having gone anywhere. */
#define SVC_SCAN_RID_TTL_MS 600000

void svc_scan_start(void);
void svc_scan_stop(void);
bool svc_scan_running(void);

/* Where the rows are coming from. Nothing in this subsystem ever invents a
 * device, so this is a fact about the plumbing, not a disclaimer about the
 * data: with no source the tables are simply empty. */
typedef enum {
    SCAN_SOURCE_NONE = 0,        /* nothing is feeding us — bridge down, or no C6 */
    SCAN_SOURCE_BRIDGE,          /* the host Mac's own radios, via sim/bridge */
    SCAN_SOURCE_BRIDGE_LIMITED,  /* ...but macOS is withholding SSIDs/BSSIDs */
    SCAN_SOURCE_LINK,            /* the C6, once it exists */
} scan_source_t;

scan_source_t svc_scan_source(void);

/* Active scanning transmits a SCAN_REQ, which is small but is not nothing: it
 * is the difference between "the device cannot know we are here" and "it can",
 * and it is what §11.8 warns about. Passive is the default and this device's
 * receive-only promise depends on it staying that way. */
/* --- lending the co-processor link ---------------------------------------
 *
 * ONE TASK DRIVES THE LINK, AND IT IS THIS SERVICE'S. The receiver holds it
 * open for as long as any radio toggle is on, so anything else that wants to
 * talk to the co-processor -- Settings' update screen is the only one -- has to
 * be given it rather than take it.
 *
 * Taking it was what happened, and it does not work: two tasks pumping one
 * link means a reply is consumed by whichever pumps first, so a version request
 * times out and the screen says the chip is absent while it is plainly running.
 * Tearing the bus down under the other task is worse -- that is a crash, and it
 * arrived on the second visit to the screen.
 *
 * The link is left UP across the handover, so the borrower does not pay another
 * power cycle and neither does the receiver when it comes back.
 *
 * Blocks until the receiver has let go, so call it from a worker: the wait is a
 * poll interval, up to a couple of hundred milliseconds, and that is not
 * something the UI task may spend.
 */
bool svc_scan_link_borrow(uint32_t timeout_ms);
void svc_scan_link_return(void);
/* Somebody has it borrowed and has not returned it: the Wi-Fi station for as
 * long as it lives, or a job. */
bool svc_scan_link_lent(void);

/* --- WHEN THE RECEIVER IS NOT THE ONE HOLDING IT --------------------------
 *
 * The borrow above knew about exactly one owner: this file's own receiver task.
 * That was true until Wi-Fi arrived. net_hosted runs a task of its own for as
 * long as a connection is up -- it has to, because Ethernet frames arrive when
 * the network sends them and not when a screen ticks -- and it takes the link
 * the same way anybody else does.
 *
 * So a second borrower (Settings' co-processor screen) found the receiver task
 * already gone, concluded the link was free, and started pumping a bus that
 * somebody else was pumping. Both read; each consumed the other's replies; the
 * version request timed out and the screen said the chip was absent while it
 * was plainly running -- which is word for word the failure this borrow
 * mechanism was written to prevent, arriving through the one door it did not
 * cover.
 *
 * A holder registers here. Borrowing asks it to let go first and refuses if it
 * will not; returning tells it it may carry on. `yield` must stop touching the
 * bus before it answers true, and must leave whatever it was doing recoverable
 * -- it is a pause, not a teardown. */
typedef struct {
    bool (*yield)(uint32_t timeout_ms);
    void (*resume)(void);
} svc_scan_link_holder_t;

void svc_scan_link_set_holder(const svc_scan_link_holder_t *h);

/* Hands one request to the task that owns the link, to be sent on its next
 * pass. Safe from the UI task, which is the whole point -- a GATT walk is
 * started by a tap, and the tap may not write to the bus itself for the reason
 * above. The newest unsent request replaces an older one. Cancellation has
 * priority and is retried before a subsequent request. False means malformed
 * arguments; accepted requests may still fail at the radio or time out.
 *
 * Only requests that answer immediately belong here. The reply is consumed by
 * the link task and thrown away; what a walk finds comes back as
 * RID_LINK_MSG_GATT records through the same path as a sighting. */
bool svc_scan_link_request(uint8_t op, const void *arg, size_t len);

/* Send whatever svc_scan_link_request() left waiting, from the task that owns
 * the bus right now.
 *
 * The receiver's own task calls this between polls. ANY BORROWER MUST CALL IT
 * TOO: while the link is lent out that task does not exist, and a command with
 * nobody to send it is a button that does nothing -- which is exactly what
 * GATT was while the device was on a Wi-Fi network. Cheap when the slot is
 * empty, which is almost always. */
void svc_scan_link_send_pending(void);

void svc_scan_set_active(bool active);
bool svc_scan_active(void);

/* Fold in everything that has arrived since the last call and age the tables.
 * `now_ms` is a free-running millisecond clock; it is allowed to wrap. */
void svc_scan_poll(uint32_t now_ms);

/* The tables. Const because only svc_scan writes them; sort through the
 * functions below, which are the one sanctioned mutation. */
const scan_dev_table_t *svc_scan_devices(void);
const scan_net_table_t *svc_scan_networks(void);

/* Aircraft broadcasting Remote ID. They are deliberately absent from the device
 * table: a drone is not a gadget in a Bluetooth list, and the same
 * advertisement must not be counted twice. */
const rid_table_t *svc_scan_aircraft(void);

/* Take the next aircraft that appeared since the last call, or false.
 * os_core drains this on its tick and hands it to whoever registered a
 * notifier — the service itself has no business posting to a UI. */
bool svc_scan_take_new_aircraft(char *out, size_t cap);

void svc_scan_sort_devices(scan_sort_t how);
void svc_scan_sort_networks(scan_sort_t how);

#ifdef __cplusplus
}
#endif
