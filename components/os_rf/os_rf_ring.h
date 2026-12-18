/*
 * A byte ring of variable-length entries, private to os_rf. Plain C with no
 * locking (the caller holds its lock), tested on the host
 * (test/host/test_os_rf.c). An entry is its length, a fixed-size head and
 * a payload, and may wrap past the end of the buffer.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t *buf;
    uint32_t cap;
    uint32_t head; /* where the next entry is written */
    uint32_t tail; /* where the oldest entry starts */
    uint32_t used;
    uint32_t peak;
} os_rf_ring_t;

void os_rf_ring_init(os_rf_ring_t *r, uint8_t *buf, uint32_t cap);
/* Appends head[0..hlen) + payload[0..plen) as one entry; false, and nothing
 * written, when it does not fit. */
bool os_rf_ring_put(os_rf_ring_t *r, const void *head, uint32_t hlen, const void *payload, uint32_t plen);
/* Takes the oldest entry: its first hlen bytes into head, then up to pcap of
 * the rest into payload; *plen is how much rest it had. False when empty. */
bool os_rf_ring_get(os_rf_ring_t *r, void *head, uint32_t hlen, void *payload, uint32_t pcap, uint32_t *plen);
