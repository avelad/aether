/*
 * os_storage — the microSD layout, in one place, and the two things every app
 * was doing to it by hand.
 *
 * NOT os_store. That one is the internal LittleFS partition: small, always
 * there, holds what must survive a missing card — settings, alarms, the mesh
 * configuration. This is the CARD: big, absent half the time, and where the
 * data goes.
 *
 * WHY IT EXISTS. The layout was twelve string literals spread across as many
 * components, and six of them then reimplemented `mkdir` with subtly different
 * rules — one stat-ed first, one did not, one had a recursive version nobody
 * else could reach. Every one of those is a place for the card's layout to
 * drift, and it had already drifted from the documentation: ARCHITECTURE §7.4
 * described `captures/` and `mesh/` while the code had been writing `DCIM/` and
 * `Meshtastic/` for months.
 *
 * The names below are what is ACTUALLY on the card, not what a document once
 * hoped. DCIM and Music are capitalised because that is what cameras and music
 * players expect to find when the card is put in something else — the card is a
 * shared object, and it is not ours to rename.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OS_SD_ROOT        "/sdcard"
#define OS_SD_DCIM        OS_SD_ROOT "/DCIM"          /* photos and screenshots */
#define OS_SD_RECORDINGS  OS_SD_ROOT "/recordings"    /* voice memos, WAV       */
#define OS_SD_NOTES       OS_SD_ROOT "/notes"
#define OS_SD_MUSIC       OS_SD_ROOT "/Music"
#define OS_SD_MAPS        OS_SD_ROOT "/maps"          /* {z}/{x}/{y}.jpg tiles  */
#define OS_SD_MESH        OS_SD_ROOT "/Meshtastic"    /* messages, node list    */
#define OS_SD_GNSS        OS_SD_ROOT "/gnss"           /* raw NMEA recordings    */

/* Make sure a directory exists, creating every missing level.
 *
 * Returns true when the directory exists afterwards — including when it already
 * did, which is the common case and is not worth distinguishing at any call
 * site. False means no card, or a file sitting where the directory should be.
 *
 * Recursive because the tile cache needs `maps/14/8192` and creating one level
 * at a time is how svc_tiles ended up with its own private copy of this. */
bool os_storage_ensure(const char *dir);

/* The same, for the directory a FILE lives in: everything up to the last '/'.
 * Saves every caller from building the parent path by hand, which is the step
 * people get wrong when the path has one component. */
bool os_storage_ensure_parent(const char *file_path);

/* How many bytes a directory holds, walking into subdirectories, and how many
 * files that is. Either output may be NULL.
 *
 * This is what makes a storage screen honest: "3.1 GB used" tells somebody
 * nothing they can act on, and "maps 2.8 GB, photos 240 MB" tells them exactly
 * what to delete. Returns 0 with no card, which reads correctly as "nothing
 * here" rather than needing its own error path.
 *
 * It WALKS, so it costs real time on a tile cache with thousands of files. Call
 * it when a screen opens, not on a tick. */
size_t os_storage_dir_bytes(const char *dir, int *files_out);

/* Format a byte count the way the storage screens do — "2,8 GB", "240 MB",
 * "18 kB". Here rather than in app_settings because two screens now show sizes
 * and a second implementation would round differently. */
void os_storage_format_bytes(size_t bytes, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
