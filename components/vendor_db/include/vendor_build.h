/*
 * vendor_build — turn IEEE's CSV and the Bluetooth SIG's YAML into the two
 * files vendor_db reads, on the device, from bytes arriving over a socket.
 *
 * WHY THIS EXISTS AT ALL. The tables were built by tools/fetch-vendor-db.py on
 * a laptop and then pushed into the flash partition by reading the whole thing
 * back with esptool, adding two files with littlefs-python, and writing it
 * again. That works, it is documented, and nobody is ever going to do it: it
 * needs a cable, a Python environment and the nerve to rewrite the partition
 * that also holds the alarms and the contacts. A table that can only be updated
 * that way is a table that is updated once.
 *
 * PURE, AND SEPARATE FROM THE DOWNLOAD, because this is the half that can be
 * got wrong quietly. A misparsed CSV field does not fail -- it files somebody
 * else's name against your OUI, and the only symptom is a scanner that
 * confidently says the wrong thing. So the parsing and the file layout live
 * here with no network, no filesystem and no FreeRTOS, and the host tests feed
 * them the awkward rows: quoted commas, doubled quotes, a name with a newline
 * inside it, a truncated last line.
 *
 * FED IN PIECES. The OUI registry is about four megabytes and is never held
 * whole: bytes go in as they arrive off the socket, lines come out, and what is
 * kept is one record per organisation. What that costs is stated in
 * vendor_build_reserve() rather than discovered on a device that then reboots.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Which table is being built. The same numbers the file header carries. */
typedef enum {
    VENDOR_BUILD_OUI     = 0,   /* IEEE's oui.csv */
    VENDOR_BUILD_COMPANY = 1,   /* the SIG's company_identifiers.yaml */
} vendor_build_kind_t;

/* Names longer than this are cut. 63 is what the host tool has always used and
 * what vendor_db's own cache holds; a vendor whose legal name runs past it is
 * still recognisable from the front. */
#define VENDOR_BUILD_NAME_MAX 63

typedef struct vendor_build_s vendor_build_t;

/* Start one. `max_entries` and `blob_bytes` bound what it will allocate, once,
 * up front -- a builder that grew as it read would be a builder that runs out
 * of memory two thirds of the way through a four-megabyte download.
 *
 * `alloc`/`free` are the caller's, so the device can put these in PSRAM and the
 * host test can use malloc. NULL for both means malloc/free. */
vendor_build_t *vendor_build_begin(vendor_build_kind_t kind,
                                   uint32_t max_entries, size_t blob_bytes,
                                   void *(*alloc)(size_t), void (*release)(void *));

/* Feed bytes in the order they arrived. Returns false only when the builder is
 * full or was passed something impossible -- a malformed line is skipped, not
 * fatal, because one bad row in thirty-five thousand is not a reason to have no
 * vendor names at all. */
bool vendor_build_feed(vendor_build_t *b, const void *data, size_t len);

/* No more bytes are coming: flush a last line that had no terminator. */
void vendor_build_end(vendor_build_t *b);

/* How many organisations went in, and how many rows were refused. `skipped`
 * being large is how a caller notices the upstream format has moved -- which is
 * the failure the host tool guards with an explicit check, and which otherwise
 * produces an empty file and no complaint. */
uint32_t vendor_build_count(const vendor_build_t *b);
uint32_t vendor_build_skipped(const vendor_build_t *b);

/* The size of the finished file, so the caller can check the store has room
 * for it before it builds the image. Valid from the first entry onwards. */
size_t vendor_build_size(const vendor_build_t *b);

/* Sort by key and lay the file out into `out`, which must be at least
 * vendor_build_size() bytes. Returns the bytes written, or 0. Calling it twice
 * is allowed and gives the same answer. */
size_t vendor_build_finish(vendor_build_t *b, void *out, size_t cap);

void vendor_build_free(vendor_build_t *b);

/* What a build of this many entries will ask for, before asking for it. Both
 * out params may be NULL. */
void vendor_build_reserve(uint32_t max_entries, size_t blob_bytes,
                          size_t *working_bytes, size_t *file_bytes);

#ifdef __cplusplus
}
#endif
