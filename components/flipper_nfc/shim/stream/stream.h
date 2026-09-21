/* <stream/stream.h>: minimal shim (see storage/storage.h for why link-only). */
#pragma once

#include <stdbool.h>

#include <furi_string.h>  /* flipper_core */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Stream Stream;

void stream_free(Stream* stream);
bool stream_write_string(Stream* stream, FuriString* string);

#ifdef __cplusplus
}
#endif
