/* The data directory's files, without the running app (appload_data.c).
 * os_appload.c puts the running app's id in front; host tests use a
 * temporary directory. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "os_appdata.h"

#define APPLOAD_DATA_NAME_MAX OS_APPDATA_NAME_MAX
/* OS_APPDATA_DIR, '/', an id, '/', a name and ".tmp", with room to spare. */
#define APPLOAD_DATA_PATH_MAX 192

/* True for a name os_appdata.h allows. */
bool appload_data_name_ok(const char *name);

/* "<dir>/<name>" into out, with room left for the ".tmp"/".bak" suffix.
 * Returns its length, or -1 for a bad name or too small a buffer. */
int appload_data_join(const char *dir, const char *name, char *out, size_t cap);

/* OS_APPDATA_DIR "/<id>" into out. False for an empty or odd id. */
bool appload_data_dir(const char *id, char *out, size_t cap);

/* The atomic replace, the read that resolves an interrupted one, and the
 * delete that takes the side files with it, on full paths. */
bool appload_data_write_file(const char *path, const void *data, size_t len);
int appload_data_read_file(const char *path, void *out, size_t max);
bool appload_data_remove_file(const char *path);

/* Deletes `dir` and everything under it. True when it is gone. */
bool appload_data_remove_tree(const char *dir);
