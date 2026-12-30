/*
 * os_save — replacing a file on the microSD without ever losing it.
 *
 * FAT's rename refuses an existing destination, so "write beside it and rename
 * over it" fails on the card, and both shortcuts lose data to a power cut or a
 * pulled card: writing over the file leaves it empty or cut, and removing it
 * before the rename leaves nothing under its name. Here the old file steps
 * aside first:
 *
 *   1. write <f>.tmp, flush, fsync, close
 *   2. if <f> exists: remove <f>.bak, rename <f> -> <f>.bak
 *   3. rename <f>.tmp -> <f>
 *   4. remove <f>.bak
 *
 * A cut during 1 leaves the old <f>; between 2 and 3 it leaves <f>.bak, which
 * os_save_recover() puts back; after 3, the new <f>. So a reader calls
 * os_save_recover() before it opens the file, and "<f>.tmp" and "<f>.bak"
 * belong to this component.
 *
 * Internal storage does not need it: LittleFS replaces atomically (os_store).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OS_SAVE_PATH_MAX 384 /* with the suffix and the terminating NUL */

/* A whole file from memory. False when it was not saved, and then what was
 * there before still is. The directory must exist. */
bool os_save_file(const char *path, const void *data, size_t len);

/* The same for a file written piece by piece: os_save_begin() opens
 * "<path>.tmp", NULL when it cannot. os_save_end() always closes `f`; with `ok`
 * false, or when anything fails, it throws the new file away. */
FILE *os_save_begin(const char *path);
bool os_save_end(FILE *f, const char *path, bool ok);

/* Steps 2 to 4 for a complete, closed file under another name, a download.
 * `part` is gone afterwards either way. */
bool os_save_replace(const char *part, const char *path);

/* Puts back what a cut left aside. True when `path` is there afterwards. */
bool os_save_recover(const char *path);

/* Deletes the file with what a cut may have left beside it, so that a deleted
 * file does not come back. True when it is gone, or never was there. */
bool os_save_remove(const char *path);

#ifdef __cplusplus
}
#endif
