/*
 * os_store — the internal filesystem, at last.
 *
 * `partitions.csv` has carried a 5.81 MB `storage` partition since the start and
 * nothing ever mounted it: Notes and Calendar were deliberately put on the
 * microSD to avoid exactly this work. Alarms cannot be, and that is the whole
 * reason this exists — an alarm that vanishes when you pull the card is not an
 * alarm. It has to survive a missing card, a reboot, and a reflash.
 *
 * LittleFS, not the SPIFFS the partition line named for two years. SPIFFS
 * corrupts if power is lost mid-write, has no real directories, and mounts more
 * slowly as files accumulate. This is a battery device with no graceful
 * shutdown; a store that cannot survive a power cut is the wrong foundation for
 * something whose entire job is to still be there tomorrow morning.
 *
 * Not a general user filesystem. User data lives on the card, where it can be
 * copied off. This is for OS state that must not depend on removable media —
 * alarms today, the Meshtastic NodeDB the partition analysis wanted, later.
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

/* True when the internal partition is nearly full — under a tenth free.
 *
 * Worth stating plainly, because the number surprises people: 5.8 MB holds
 * tens of thousands of contacts and events, so this is a robustness path and
 * not an everyday one. It exists because a write that fails must not fail
 * silently, which is a different problem from running out of room.
 */
bool os_store_low(void);

/* Delete a file. True if it is gone afterwards, which includes it never having
 * been there — a caller clearing something it may never have written should not
 * have to care which. */
bool os_store_remove(const char *path);

#ifdef __cplusplus
}
#endif
