/*
 * The management peripheral, from the P4's side (COPROCESSOR §7.4,
 * FILE-SERVICE.md §2).
 *
 * The co-processor advertises and holds the BLE connection; this keeps what
 * it last said, posts the screen's requests to whichever task owns the link
 * (svc_scan_link_send_pending(), like the GATT walk), and carries the file
 * service's bytes both ways through two stream buffers. The file service
 * reads and writes those as one more port.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "rid_link.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Once, before the link starts. */
void svc_periph_init(void);

/* The connection screen opened or closed. Opening advertises for
 * SVC_PERIPH_VISIBLE_S under svc_periph_name(); closing stops advertising
 * and drops a connection. Opening does nothing while Bluetooth is switched
 * off; the screen closes and opens again as the switch moves. */
#define SVC_PERIPH_VISIBLE_S 300
void svc_periph_open(void);
void svc_periph_close(void);
const char *svc_periph_name(void);

/* What the co-processor last said, and a counter that moves when it changes.
 * `unsupported` is set when it did not answer START: a co-processor older
 * than the peripheral, or none at all. */
typedef struct {
    rid_link_periph_t p;
    bool unsupported;
    uint32_t started_ms; /* when advertising began */
    uint32_t left_s;     /* how long it stays visible, for the countdown */
} svc_periph_state_t;
uint32_t svc_periph_get(svc_periph_state_t *out);
bool svc_periph_secure(void);

/* The remembered peers, as the co-processor lists them, with the device name
 * each one gave when it connected (kept here, in NVS; empty when it gave
 * none): -1 until it has answered. Refresh asks again; forget takes one, or
 * NULL for all. */
typedef struct {
    rid_link_bond_t b;
    char name[RID_LINK_PERIPH_NAME_MAX + 1];
} svc_periph_bond_t;
void svc_periph_bonds_refresh(void);
int svc_periph_bonds(svc_periph_bond_t *out, int cap);
void svc_periph_forget(const rid_link_bond_t *b);

/* The tunnel, for the file service: bytes the peer wrote, and bytes for it. */
size_t svc_periph_read(uint8_t *buf, size_t cap, int timeout_ms);
void svc_periph_write(const uint8_t *buf, size_t n);

/* For the link's owner: send what is pending; and whether to poll quickly
 * because a session is moving bytes. */
void svc_periph_link_pending(void);
bool svc_periph_hurry(void);

#ifdef __cplusplus
}
#endif
