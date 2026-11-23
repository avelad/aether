/* Small metadata index; signal files remain unmodified Flipper .sub files. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define SG_REMOTES_MAX 32
#define SG_BUTTONS_MAX 128
#define SG_REMOTE_NAME 64
#define SG_BUTTON_NAME 32
#define SG_FILE_NAME   40
typedef struct {
    uint32_t id;
    bool favorite;
    char name[SG_REMOTE_NAME];
} sg_remote_t;
typedef struct {
    uint32_t remote;
    char name[SG_BUTTON_NAME];
    char file[SG_FILE_NAME];
} sg_button_t;
typedef struct {
    sg_remote_t remotes[SG_REMOTES_MAX];
    sg_button_t buttons[SG_BUTTONS_MAX];
    size_t remote_count, button_count;
} sg_library_t;
/* Missing index is an empty library. Invalid indexes fail without loading a
 * partial library or overwriting the existing file. Callers surface the error. */
bool sg_library_load(sg_library_t *out, const char *path);
bool sg_library_save(const sg_library_t *library, const char *path);
uint32_t sg_library_add_remote(sg_library_t *library, const char *name);
bool sg_library_rename(sg_library_t *library, uint32_t id, const char *name);
bool sg_library_add_button(sg_library_t *library, uint32_t id, const char *name, const char *file);
bool sg_library_rename_button(sg_library_t *library, size_t index, const char *name);
/* Remove associations only, preserving the original signal files. */
void sg_library_remove_remote(sg_library_t *library, uint32_t id);
void sg_library_remove_button(sg_library_t *library, size_t index);
size_t sg_library_button_count(const sg_library_t *library, uint32_t id);
bool sg_library_file_name_valid(const char *file);
