/* Host test for 2048's rules (apps/2048/src/g2048.c).
 *
 * The expected boards are the game's published rules worked by hand, written
 * as tile values rather than the code's exponents: a slide moves tiles to the
 * edge, equal neighbours merge once per slide (so 2 2 2 2 is 4 4, not 8), the
 * pair nearest the edge merges first (2 2 2 -> 4 2), and the score grows by
 * each merged tile's value.
 */
#include <stdio.h>
#include <string.h>

#include "g2048.h"

static int fails;

static uint8_t expo(uint32_t v)
{
    uint8_t e = 0;
    while (v > 1) {
        v >>= 1;
        e++;
    }
    return e;
}

static void set(g2048_t *g, const uint32_t v[G2048_CELLS])
{
    for (int i = 0; i < G2048_CELLS; i++) {
        g->cell[i] = expo(v[i]);
    }
}

static void board_is(const g2048_t *g, const uint32_t v[G2048_CELLS], const char *msg)
{
    for (int i = 0; i < G2048_CELLS; i++) {
        if (g2048_value(g->cell[i]) != v[i]) {
            printf("  FAIL: %s: cell %d is %u, want %u\n", msg, i, g2048_value(g->cell[i]), v[i]);
            fails++;
            return;
        }
    }
}

static void check(bool ok, const char *msg)
{
    if (!ok) {
        printf("  FAIL: %s\n", msg);
        fails++;
    }
}

/* One slide from `from`, expecting `to`, `points` and whether it moved. */
static void slide(const char *msg, g2048_dir_t d, const uint32_t from[16], const uint32_t to[16], uint32_t points,
    bool moves)
{
    g2048_t g = {0};
    set(&g, from);
    uint32_t got = 12345;
    const bool m = g2048_move(&g, d, &got, NULL);
    if (m != moves) {
        printf("  FAIL: %s: moved %d, want %d\n", msg, m, moves);
        fails++;
    }
    board_is(&g, to, msg);
    if (moves && got != points) {
        printf("  FAIL: %s: %u points, want %u\n", msg, got, points);
        fails++;
    }
    if (g.score != points) {
        printf("  FAIL: %s: score %u, want %u\n", msg, g.score, points);
        fails++;
    }
}

static void test_rows(void)
{
    slide("2 2 2 2 left", G2048_LEFT, (const uint32_t[16]){2, 2, 2, 2},
        (const uint32_t[16]){4, 4, 0, 0}, 8, true);
    slide("2 2 4 _ left: a new 4 does not merge again", G2048_LEFT, (const uint32_t[16]){2, 2, 4, 0},
        (const uint32_t[16]){4, 4, 0, 0}, 4, true);
    slide("4 4 8 _ left", G2048_LEFT, (const uint32_t[16]){4, 4, 8, 0},
        (const uint32_t[16]){8, 8, 0, 0}, 8, true);
    slide("2 _ _ 2 left", G2048_LEFT, (const uint32_t[16]){2, 0, 0, 2},
        (const uint32_t[16]){4, 0, 0, 0}, 4, true);
    slide("2 2 2 _ left: the edge pair merges", G2048_LEFT, (const uint32_t[16]){2, 2, 2, 0},
        (const uint32_t[16]){4, 2, 0, 0}, 4, true);
    slide("2 2 2 _ right: the edge pair merges", G2048_RIGHT, (const uint32_t[16]){2, 2, 2, 0},
        (const uint32_t[16]){0, 0, 2, 4}, 4, true);
    slide("8 4 2 2 right", G2048_RIGHT, (const uint32_t[16]){8, 4, 2, 2},
        (const uint32_t[16]){0, 8, 4, 4}, 4, true);
    slide("2 4 8 16 left: nothing moves", G2048_LEFT, (const uint32_t[16]){2, 4, 8, 16},
        (const uint32_t[16]){2, 4, 8, 16}, 0, false);
    slide("_ _ _ 2 right: nothing moves", G2048_RIGHT, (const uint32_t[16]){0, 0, 0, 2},
        (const uint32_t[16]){0, 0, 0, 2}, 0, false);
    slide("1024 1024 left makes 2048", G2048_LEFT, (const uint32_t[16]){1024, 1024},
        (const uint32_t[16]){2048}, 2048, true);
}

static void test_columns(void)
{
    /* Column 0 holds 2, 2, 4, 4 from the top; column 3 holds 8, _, _, 8. */
    const uint32_t from[16] = {
        2, 0, 0, 8,
        2, 0, 0, 0,
        4, 0, 0, 0,
        4, 0, 0, 8,
    };
    slide("columns up", G2048_UP, from,
        (const uint32_t[16]){
            4, 0, 0, 16,
            8, 0, 0, 0,
            0, 0, 0, 0,
            0, 0, 0, 0,
        },
        4 + 8 + 16, true);
    slide("columns down", G2048_DOWN, from,
        (const uint32_t[16]){
            0, 0, 0, 0,
            0, 0, 0, 0,
            4, 0, 0, 0,
            8, 0, 0, 16,
        },
        4 + 8 + 16, true);
}

static void test_state(void)
{
    g2048_t g = {0};
    g.best = 100;
    set(&g, (const uint32_t[16]){1024, 1024, 0, 0, 64, 64});
    uint16_t merged = 0;
    check(g2048_move(&g, G2048_LEFT, NULL, &merged), "win slide moves");
    check(g.won, "2048 sets won");
    check(merged == ((1u << 0) | (1u << 4)), "merged cells are 0 and 4");
    check(g.score == 2048 + 128 && g.best == 2048 + 128, "best follows score past it");

    g2048_clear(&g);
    check(g.score == 0 && !g.won && g.best == 2048 + 128, "clear keeps best only");
    for (int i = 0; i < G2048_CELLS; i++) {
        check(g.cell[i] == 0, "clear empties the board");
    }

    /* A full board where no neighbours match cannot move; one pair can. */
    set(&g, (const uint32_t[16]){
        2, 4, 2, 4,
        4, 2, 4, 2,
        2, 4, 2, 4,
        4, 2, 4, 2,
    });
    check(!g2048_can_move(&g), "checkerboard is stuck");
    check(g2048_spawn(&g, 7) == -1, "no room to spawn");
    g.cell[15] = expo(4); /* bottom right becomes 4, beside a 4 above it */
    check(g2048_can_move(&g), "a vertical pair can move");
    g.cell[15] = 0;
    check(g2048_can_move(&g), "an empty cell can move");
}

static void test_spawn(void)
{
    g2048_t g = {0};
    /* Empty cells in reading order: 1, 2, 3, 5 (0 and 4 are taken). */
    set(&g, (const uint32_t[16]){2, 0, 0, 0, 2, 0, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2});
    g2048_t h = g;
    check(g2048_spawn(&h, (1u << 16) | 3) == 5, "r%4=3 takes the fourth empty cell");
    check(g2048_value(h.cell[5]) == 2, "(r>>16)%10 != 0 gives a 2");
    h = g;
    check(g2048_spawn(&h, (10u << 16) | 1) == 2, "r%4=1 takes the second empty cell");
    check(g2048_value(h.cell[2]) == 4, "(r>>16)%10 == 0 gives a 4");
}

static void test_save(void)
{
    g2048_t g = {0};
    set(&g, (const uint32_t[16]){2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 0, 0, 0, 131072});
    g.score = 0x01020304;
    g.best = 0x0a0b0c0d;
    g.won = true;
    uint8_t buf[G2048_SAVE_LEN];
    check(g2048_save(&g, buf, sizeof buf) == G2048_SAVE_LEN, "save length");
    /* The layout, byte for byte, as the header documents it. */
    const uint8_t want[G2048_SAVE_LEN] = {1, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0, 0, 0, 17, 0x04, 0x03, 0x02,
        0x01, 0x0d, 0x0c, 0x0b, 0x0a, 0x01};
    check(memcmp(buf, want, sizeof want) == 0, "save layout");

    g2048_t back = {0};
    check(g2048_load(&back, want, sizeof want), "load");
    check(memcmp(back.cell, g.cell, sizeof g.cell) == 0 && back.score == g.score && back.best == g.best &&
              back.won && !back.keep_going,
        "load reads it back");

    g2048_t keep = back;
    uint8_t bad[G2048_SAVE_LEN];
    memcpy(bad, want, sizeof bad);
    bad[0] = 2;
    check(!g2048_load(&keep, bad, sizeof bad), "another version is refused");
    memcpy(bad, want, sizeof bad);
    bad[5] = 18;
    check(!g2048_load(&keep, bad, sizeof bad), "a tile past 131072 is refused");
    memcpy(bad, want, sizeof bad);
    bad[25] = 0x80;
    check(!g2048_load(&keep, bad, sizeof bad), "unknown flags are refused");
    memcpy(bad, want, sizeof bad);
    bad[24] = 0; /* best below score */
    check(!g2048_load(&keep, bad, sizeof bad), "best below score is refused");
    check(!g2048_load(&keep, want, sizeof want - 1), "a short file is refused");
    check(memcmp(&keep, &back, sizeof keep) == 0, "a refused load leaves the game alone");
}

int main(void)
{
    test_rows();
    test_columns();
    test_state();
    test_spawn();
    test_save();
    printf("2048: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
