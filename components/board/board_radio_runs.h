/*
 * A ring of level runs between a radio's own task, which pushes, and
 * board_radio's poll, which takes -- private to the board component. One
 * writer and one reader, on any cores: the indices are published with
 * release/acquire, so a run is whole before the reader sees it. A push never
 * blocks; a full ring drops the run and counts it.
 */
#pragma once

#include <stdint.h>

typedef struct {
    int32_t *buf;
    uint32_t cap; /* a power of two */
    uint32_t head, tail;
    uint32_t dropped;
} board_radio_runs_t;

static inline void board_radio_runs_reset(board_radio_runs_t *r)
{
    __atomic_store_n(&r->head, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&r->tail, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&r->dropped, 0u, __ATOMIC_RELEASE);
}

static inline void board_radio_runs_push(board_radio_runs_t *r, int32_t run)
{
    const uint32_t h = __atomic_load_n(&r->head, __ATOMIC_RELAXED);
    if (h - __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE) >= r->cap) {
        __atomic_fetch_add(&r->dropped, 1u, __ATOMIC_RELAXED);
        return;
    }
    r->buf[h & (r->cap - 1u)] = run;
    __atomic_store_n(&r->head, h + 1u, __ATOMIC_RELEASE);
}

static inline uint32_t board_radio_runs_take(board_radio_runs_t *r, int32_t *out, uint32_t max)
{
    const uint32_t t = __atomic_load_n(&r->tail, __ATOMIC_RELAXED);
    const uint32_t h = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
    uint32_t n = h - t;
    if (n > max) {
        n = max;
    }
    for (uint32_t i = 0; i < n; i++) {
        out[i] = r->buf[(t + i) & (r->cap - 1u)];
    }
    __atomic_store_n(&r->tail, t + n, __ATOMIC_RELEASE);
    return n;
}
