/* 2048's rules — see the header. */
#include "g2048.h"

#include <string.h>

#define SAVE_VERSION 1
#define FLAG_WON     0x01
#define FLAG_KEEP    0x02

void g2048_clear(g2048_t *g)
{
    const uint32_t best = g->best;
    memset(g, 0, sizeof *g);
    g->best = best;
}

uint32_t g2048_value(uint8_t e)
{
    return e ? (uint32_t)1 << e : 0;
}

/* The cell index of step `k` (0 = the edge tiles slide toward) in line `l`. */
static int at(g2048_dir_t dir, int l, int k)
{
    switch (dir) {
    case G2048_LEFT:
        return l * G2048_N + k;
    case G2048_RIGHT:
        return l * G2048_N + (G2048_N - 1 - k);
    case G2048_UP:
        return k * G2048_N + l;
    case G2048_DOWN:
    default:
        return (G2048_N - 1 - k) * G2048_N + l;
    }
}

bool g2048_move(g2048_t *g, g2048_dir_t dir, uint32_t *gained, uint16_t *merged)
{
    uint8_t next[G2048_CELLS] = {0};
    uint32_t points = 0;
    uint16_t mask = 0;
    bool won = false;

    for (int l = 0; l < G2048_N; l++) {
        int out = 0;
        bool last_merged = true; /* nothing before the first tile to merge with */
        for (int k = 0; k < G2048_N; k++) {
            const uint8_t e = g->cell[at(dir, l, k)];
            if (!e) {
                continue;
            }
            const int prev = out - 1;
            if (!last_merged && prev >= 0 && next[at(dir, l, prev)] == e && e < G2048_MAX_EXP) {
                const int i = at(dir, l, prev);
                next[i] = (uint8_t)(e + 1);
                points += g2048_value(next[i]);
                mask |= (uint16_t)(1u << i);
                won = won || next[i] == G2048_WIN_EXP;
                last_merged = true;
            } else {
                next[at(dir, l, out++)] = e;
                last_merged = false;
            }
        }
    }
    if (memcmp(next, g->cell, sizeof next) == 0) {
        return false;
    }
    memcpy(g->cell, next, sizeof next);
    g->score += points;
    if (g->score > g->best) {
        g->best = g->score;
    }
    g->won = g->won || won;
    if (gained) {
        *gained = points;
    }
    if (merged) {
        *merged = mask;
    }
    return true;
}

int g2048_spawn(g2048_t *g, uint32_t r)
{
    int empty = 0;
    for (int i = 0; i < G2048_CELLS; i++) {
        empty += g->cell[i] == 0;
    }
    if (!empty) {
        return -1;
    }
    int pick = (int)(r % (uint32_t)empty);
    for (int i = 0; i < G2048_CELLS; i++) {
        if (g->cell[i] == 0 && pick-- == 0) {
            g->cell[i] = ((r >> 16) % 10 == 0) ? 2 : 1;
            return i;
        }
    }
    return -1;
}

bool g2048_can_move(const g2048_t *g)
{
    for (int r = 0; r < G2048_N; r++) {
        for (int c = 0; c < G2048_N; c++) {
            const uint8_t e = g->cell[r * G2048_N + c];
            if (!e) {
                return true;
            }
            if (c + 1 < G2048_N && g->cell[r * G2048_N + c + 1] == e && e < G2048_MAX_EXP) {
                return true;
            }
            if (r + 1 < G2048_N && g->cell[(r + 1) * G2048_N + c] == e && e < G2048_MAX_EXP) {
                return true;
            }
        }
    }
    return false;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

size_t g2048_save(const g2048_t *g, uint8_t *out, size_t cap)
{
    if (cap < G2048_SAVE_LEN) {
        return 0;
    }
    out[0] = SAVE_VERSION;
    memcpy(out + 1, g->cell, G2048_CELLS);
    put32(out + 17, g->score);
    put32(out + 21, g->best);
    out[25] = (uint8_t)((g->won ? FLAG_WON : 0) | (g->keep_going ? FLAG_KEEP : 0));
    return G2048_SAVE_LEN;
}

bool g2048_load(g2048_t *g, const uint8_t *in, size_t len)
{
    if (len != G2048_SAVE_LEN || in[0] != SAVE_VERSION || (in[25] & ~(FLAG_WON | FLAG_KEEP))) {
        return false;
    }
    for (int i = 0; i < G2048_CELLS; i++) {
        if (in[1 + i] > G2048_MAX_EXP) {
            return false;
        }
    }
    const uint32_t score = get32(in + 17);
    const uint32_t best = get32(in + 21);
    if (score > best) {
        return false;
    }
    memcpy(g->cell, in + 1, G2048_CELLS);
    g->score = score;
    g->best = best;
    g->won = (in[25] & FLAG_WON) != 0;
    g->keep_going = (in[25] & FLAG_KEEP) != 0;
    return true;
}
