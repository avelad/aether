/*
 * A meter's status in words, built the way wmbusmeters builds its "status"
 * field: the flags of each lookup (translatebits.cc), the TPL status byte
 * (wmbus.cc, decodeTPLStatusByteWithMfct), sorted, without duplicates and
 * without "OK"; "OK" when nothing is left. Private to wm_*.c.
 */
#pragma once

#include "wm_frame.h"

typedef struct {
    uint64_t bit;
    const char *name; /* a leading '!': told when the bits are clear */
} wm_flag_t;

typedef struct {
    int n;
    char w[24][48];
} wm_words_t;

/* Adds a word, unless it is "OK", empty or already there. */
void wm_word(wm_words_t *w, const char *s);

/* BitToString: each listed bit that is set, in the map's order, clears the
 * bits it names; what is left shows as <rule>_<hex>. */
void wm_bits(wm_words_t *w, uint64_t v, uint64_t mask, const wm_flag_t *map, size_t n, const char *rule);

/* IndexToString: the entry equal to the masked value, or <rule>_<hex>. */
void wm_index(wm_words_t *w, uint64_t v, uint64_t mask, const wm_flag_t *map, size_t n, const char *rule);

/* DecimalsToString: the decimal value taken apart into the listed ones. */
void wm_decimals(wm_words_t *w, uint64_t v, uint64_t mod, const wm_flag_t *map, size_t n, const char *rule);

/* The TPL status byte: bits 0-4 are EN 13757-7's, 5-7 the manufacturer's,
 * named by vendor (NULL: by number). A vendor mask that takes in any of bits
 * 0-4 names the whole byte instead. */
void wm_tpl_words(wm_words_t *w, uint8_t sts, const wm_flag_t *vendor, size_t nv, uint8_t vmask);

/* The words into f->status. */
void wm_status_set(wm_frame_t *f, wm_words_t *w);
