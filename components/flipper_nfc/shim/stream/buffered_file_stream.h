/* <stream/buffered_file_stream.h>: minimal shim (see storage/storage.h). */
#pragma once

#include <stdbool.h>

#include "stream.h"
#include "../storage/storage.h"

#ifdef __cplusplus
extern "C" {
#endif

Stream* buffered_file_stream_alloc(Storage* storage);
bool buffered_file_stream_open(
    Stream* stream,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode);
bool buffered_file_stream_close(Stream* stream);

#ifdef __cplusplus
}
#endif
