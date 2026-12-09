/*
 * os_store — the internal LittleFS filesystem.
 *
 * `partitions.csv` reserves 832 KiB for OS state that must survive a missing
 * microSD, a reboot and an application reflash: alarms, contacts, calendar and
 * Meshtastic configuration. Large optional data lives on the card.
 *
 * LittleFS provides power-fail-safe writes and real directories. Files are
 * replaced atomically through a temporary file and rename.
 *
 * Everything here is plain POSIX underneath, so the simulator gets the same API
 * by pointing the same path at a host directory.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Where it is mounted. Absolute on purpose: callers hardcode paths under it,
 * the same way they hardcode /sdcard. */
#define OS_STORE_ROOT "/store"

/* Mount it, formatting on first boot or if the image is unreadable. Call once
 * at startup, before any service that reads from it. Safe to call twice. */
void os_store_init(void);

/* False when the mount failed. Callers must degrade rather than assume: a
 * device whose flash has given up should still run, just without the things
 * that need to persist. */
bool os_store_ready(void);

/* Bytes total and free, for Settings. Both 0 when not mounted. */
void os_store_usage(size_t *total, size_t *used);

/* Write a whole file atomically: to `<path>.tmp`, then rename over `path`.
 * Rename is atomic on LittleFS, so a power cut leaves either the old file or
 * the new one, never a half-written record set. This is the only supported way
 * to write here, and the reason the store is worth having. */
bool os_store_write(const char *path, const void *data, size_t len);

/* Read a whole file. Returns the byte count, or -1 if it is missing or larger
 * than `max`. */
int os_store_read(const char *path, void *out, size_t max);

/* Free bytes, or 0 when the store is not mounted. */
size_t os_store_free(void);

/* True when the internal partition is nearly full — under a tenth free — or
 * when the last write failed for lack of space, which a large file can hit
 * with plenty left. Callers must report failed writes even when record limits
 * have not been hit. */
bool os_store_low(void);

/* Delete a file. True if it is gone afterwards, which includes it never having
 * been there — a caller clearing something it may never have written should not
 * have to care which. */
bool os_store_remove(const char *path);

#ifdef __cplusplus
}
#endif
