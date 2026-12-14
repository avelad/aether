/*
 * 2048's rules, without a screen: a 4 x 4 board, slides, merges, the score
 * and the save format. Pure C, so test/host/test_2048.c checks it against
 * known positions.
 *
 * A cell holds an exponent: 0 is empty, 1 is the tile 2, 11 is 2048. A slide
 * moves every tile as far as it goes toward one edge; two equal tiles that
 * meet merge into one of twice the value, and a tile made by a merge does not
 * merge again in the same slide. The merged value is added to the score.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define G2048_N        4
#define G2048_CELLS    (G2048_N * G2048_N)
#define G2048_WIN_EXP  11 /* 2048 */
#define G2048_MAX_EXP  17 /* 131072, the largest tile a 4 x 4 board can hold */
#define G2048_SAVE_LEN 26

typedef enum {
    G2048_LEFT,
    G2048_RIGHT,
    G2048_UP,
    G2048_DOWN,
} g2048_dir_t;

typedef struct {
    uint8_t cell[G2048_CELLS]; /* row by row, top left first */
    uint32_t score;
    uint32_t best;
    bool won;        /* a 2048 tile has been made in this game */
    bool keep_going; /* the player chose to play on after winning */
} g2048_t;

/* An empty board with the score at 0; `best` is kept. */
void g2048_clear(g2048_t *g);

/* Slides toward `dir`. Returns false, and changes nothing, when no tile
 * would move. Otherwise adds the merges to `score` (and `best`), sets `won`
 * when a 2048 tile appears, and puts the points of this slide in `*gained`
 * and a bit per cell that holds a merged tile in `*merged` (either may be
 * NULL). Does not add a tile: call g2048_spawn() after. */
bool g2048_move(g2048_t *g, g2048_dir_t dir, uint32_t *gained, uint16_t *merged);

/* Puts a new tile in an empty cell, chosen with `r`, a random 32-bit value:
 * the (r % empty)-th empty cell in reading order, a 4 when (r >> 16) % 10 is
 * 0 and a 2 otherwise. Returns the cell's index, or -1 when the board is full. */
int g2048_spawn(g2048_t *g, uint32_t r);

/* True when some slide would change the board. */
bool g2048_can_move(const g2048_t *g);

/* The tile value of exponent `e` (0 for an empty cell). */
uint32_t g2048_value(uint8_t e);

/* The save file: a version byte, the 16 cells, score and best (little-endian),
 * and a flags byte. g2048_load() refuses anything else, leaving `g` as it was. */
size_t g2048_save(const g2048_t *g, uint8_t *out, size_t cap);
bool g2048_load(g2048_t *g, const uint8_t *in, size_t len);

#ifdef __cplusplus
}
#endif
