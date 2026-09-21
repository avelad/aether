/* <lib/toolbox/stream/stream.h>: stub. Reached only through flipper_format_i.h,
 * which our port never runs -- see flipper_format.h. flipper_nfc's shim declares
 * the same Stream under its own spelling (stream/stream.h); the type is opaque
 * in both and the stubs are shared, so the two agree by construction. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Stream Stream;

bool stream_clean(Stream* stream);

#ifdef __cplusplus
}
#endif
