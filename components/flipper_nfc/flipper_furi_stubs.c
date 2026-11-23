/* Shared Storage record used by the native NFC file and recovery paths. */
#include "furi.h"

#include <stdlib.h>

#include <string.h>

#include "storage/storage.h"
#include "toolbox/keys_dict.h"

/* --- record --------------------------------------------------------------- */

/* "storage" is the only record either port opens, and it has an answer:
 * flipper_core's Storage shim over stdio. */
void *furi_record_open(const char *name)
{
    if (name && strcmp(name, "storage") == 0) {
        return flipper_storage_record();
    }
    furi_crash_impl("furi_record_open: unknown record");
    return NULL;
}

void furi_record_close(const char *name)
{
    UNUSED(name);
}
