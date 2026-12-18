/* os_rf_ring.h: see there. */
#include "os_rf_ring.h"

#include <string.h>

void os_rf_ring_init(os_rf_ring_t *r, uint8_t *buf, uint32_t cap)
{
    memset(r, 0, sizeof *r);
    r->buf = buf;
    r->cap = cap;
}

static void ring_write(os_rf_ring_t *r, const void *src, uint32_t n)
{
    const uint8_t *s = (const uint8_t *)src;
    const uint32_t first = r->cap - r->head < n ? r->cap - r->head : n;
    memcpy(r->buf + r->head, s, first);
    memcpy(r->buf, s + first, n - first);
    r->head = (r->head + n) % r->cap;
}

/* Copies up to `keep` of the next n bytes out (dst may be NULL) and drops all n. */
static void ring_read(os_rf_ring_t *r, void *dst, uint32_t n, uint32_t keep)
{
    uint8_t *d = (uint8_t *)dst;
    for (uint32_t done = 0; done < n;) {
        const uint32_t run = r->cap - r->tail < n - done ? r->cap - r->tail : n - done;
        if (d && done < keep) {
            const uint32_t k = keep - done < run ? keep - done : run;
            memcpy(d + done, r->buf + r->tail, k);
        }
        r->tail = (r->tail + run) % r->cap;
        done += run;
    }
}

bool os_rf_ring_put(os_rf_ring_t *r, const void *head, uint32_t hlen, const void *payload, uint32_t plen)
{
    const uint32_t len = hlen + plen;
    const uint32_t need = (uint32_t)sizeof len + len;
    if (len < hlen || need > r->cap - r->used) {
        return false;
    }
    ring_write(r, &len, sizeof len);
    ring_write(r, head, hlen);
    if (plen) {
        ring_write(r, payload, plen);
    }
    r->used += need;
    if (r->used > r->peak) {
        r->peak = r->used;
    }
    return true;
}

bool os_rf_ring_get(os_rf_ring_t *r, void *head, uint32_t hlen, void *payload, uint32_t pcap, uint32_t *plen)
{
    if (r->used == 0) {
        return false;
    }
    uint32_t len = 0;
    ring_read(r, &len, sizeof len, sizeof len);
    const uint32_t h = len < hlen ? len : hlen;
    ring_read(r, head, h, h);
    const uint32_t rest = len - h;
    ring_read(r, payload, rest, pcap);
    *plen = rest;
    r->used -= (uint32_t)sizeof len + len;
    return true;
}
