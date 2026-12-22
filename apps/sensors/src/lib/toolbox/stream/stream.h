/* A FlipperFormat here is not a stream (lib/flipper_format/flipper_format.h). */
#pragma once

typedef struct Stream Stream;

void stream_clean(Stream *stream);
