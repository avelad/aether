/*
 * The bases ever heard, on the card: their names, and since when they are
 * known. They leave the card with nothing: no other part of the system reads
 * them, and nothing sends them.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define DC_NAME  25  /* with its end */
#define DC_KNOWN 256

typedef struct {
    uint64_t rfpi;
    int64_t first;       /* the time of day it was first heard; 0: the clock was not set */
    char name[DC_NAME];
    uint8_t old;         /* it was known when the app opened */
} dc_known_t;

void dc_book_open(void);
/* The base's place, made if it had none. When there is no room, the oldest
 * without a name goes; NULL if all have one. */
dc_known_t *dc_book_meet(uint64_t rfpi, int64_t now);
dc_known_t *dc_book_find(uint64_t rfpi);
void dc_book_name(uint64_t rfpi, const char *name);
/* Writes it if it changed. */
void dc_book_save(void);
