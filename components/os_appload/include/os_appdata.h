/*
 * os_appdata — an external app's own files on the microSD.
 *
 * Every app from the card gets one directory, OS_APPDATA_DIR "/<id>/", apart
 * from its code (OS_APPLOAD_DIR) so that replacing or removing the package
 * leaves the data alone. The loader fills in the id of the app that is
 * running, so an app reaches its own directory and no other one.
 *
 * Names are relative to that directory: 1 to 63 characters of [a-z0-9._-],
 * with at most one '/' for a subdirectory. A name may not start with '.',
 * hold "..", or end in ".tmp" or ".bak" (those are the atomic write's own).
 * Lower case only, because FAT does not tell "Save" from "save".
 *
 * os_appdata_write() replaces a whole file atomically: a power cut or a card
 * pulled at any moment leaves the previous contents or the new ones, never a
 * mix, and os_appdata_read() returns whichever survived. FAT's rename refuses
 * an existing destination, so this cannot be done with a plain write and
 * rename; use these functions for anything that must not be lost, and
 * os_appdata_path() with fopen() for streams and large files.
 *
 * Every call does card I/O on the calling task. A small file costs a few
 * milliseconds; write on a meaningful change (a game over, leaving the app),
 * not on every frame. All of them fail without a card, and when no app from
 * the card is running.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OS_APPDATA_DIR      "/sdcard/appdata" /* OS_SD_APPDATA, os_storage.h */
#define OS_APPDATA_NAME_MAX 64 /* including the terminating NUL */

/* Replaces file `name` with `len` bytes of `data`, atomically. Creates the
 * directories it needs. False when nothing was written. */
bool os_appdata_write(const char *name, const void *data, size_t len);

/* Reads the whole of file `name` into `out`. Returns its length, or -1 when it
 * does not exist, cannot be read or is longer than `max`. */
int os_appdata_read(const char *name, void *out, size_t max);

/* Deletes file `name`. True when it is gone afterwards, including when it was
 * never there. */
bool os_appdata_remove(const char *name);

/* Puts the full path of `name` in `out` and creates its directory, for an app
 * that streams with fopen(). Returns the path's length, or -1 for a bad name,
 * a path longer than `cap`, no card or no app running. */
int os_appdata_path(const char *name, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
