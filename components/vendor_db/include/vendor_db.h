/*
 * vendor_db — who made this, from a file rather than an array.
 *
 * Two lookups the scanners want and neither can hold in flash
 * (SCANNERS §10.4):
 *
 *   IEEE OUI        A4:CA:A0:… -> the company that owns that address block.
 *                   ~35,000 entries. As a C array it is about a megabyte —
 *                   a quarter of the app partition, for a table that changes
 *                   every month.
 *   Bluetooth SIG   0x004C -> "Apple, Inc.". ~3,600 entries, ~80 KB.
 *
 * So they are FILES on the microSD -- large, optional and refreshable, which
 * is what the card is for; the internal `storage` partition keeps only what
 * must survive without one -- and this is a binary search over them: the index is seeked, never loaded. 35,000 entries is too many to
 * hold in RAM on a device that is also holding decoded map tiles.
 *
 * THE REPOSITORY DOES NOT SHIP THE DATA. IEEE's registry and the Bluetooth
 * SIG's assigned numbers are published, but published is not the same as
 * redistributable under GPL-3.0, and a megabyte of somebody else's table is not
 * something to vendor on an assumption. The device downloads and builds the
 * files from upstream (svc_vendor, Settings › Manufacturers) when the user
 * asks; `tools/build-vendor-db.sh` does the same for the simulator.
 *
 * A missing file is not an error. Every lookup returns NULL and the scanners
 * show the raw address — which is what they show for an unknown vendor anyway,
 * so the degraded state is one the UI already handles.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Where the files live: a directory of their own on the microSD. */
#define VENDOR_DB_DIR          "/sdcard/vendors"
#define VENDOR_DB_OUI_PATH     VENDOR_DB_DIR "/oui.vdb"
#define VENDOR_DB_COMPANY_PATH VENDOR_DB_DIR "/company.vdb"

/* Note which files exist. Safe to call again; safe with no filesystem. */
void vendor_db_init(void);

/* True when at least one table is present — for a Settings line that says
 * whether the device can name a vendor at all. */
bool vendor_db_available(void);

/* The company that owns this address block, or NULL.
 *
 * Takes the whole address and uses its top three bytes, because every caller
 * has an address and none of them has an OUI: making them shift it themselves
 * is three chances to shift it wrong. */
const char *vendor_db_oui(const uint8_t addr[6], char *out, size_t cap);

/* The Bluetooth SIG company for this identifier, or NULL. */
const char *vendor_db_company(uint16_t id, char *out, size_t cap);

/* Testing seam. NULL restores the defaults. */
void vendor_db_set_paths(const char *oui, const char *company);

#ifdef __cplusplus
}
#endif
