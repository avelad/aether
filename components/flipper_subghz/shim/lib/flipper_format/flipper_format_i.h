/* <lib/flipper_format/flipper_format_i.h>: the internal half of the format
 * shim. blocks/generic.c reaches for the raw stream to clear a file before
 * writing it -- on the stub that call goes nowhere. See flipper_format.h. */
#pragma once

#include "flipper_format.h"
#include <lib/toolbox/stream/stream.h>

#ifdef __cplusplus
extern "C" {
#endif

Stream* flipper_format_get_raw_stream(FlipperFormat* flipper_format);

#ifdef __cplusplus
}
#endif
