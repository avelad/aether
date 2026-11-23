/* Bounded FAT-compatible operations. Call from a worker, never from LVGL.
 * Return 0 or an errno value. Existing destinations are never replaced. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define FILE_OPS_PATH_MAX  512
#define FILE_OPS_DEPTH_MAX 32

typedef struct {
    bool (*cancelled)(void *user);
    void (*progress)(size_t bytes, void *user);
    void *user;
} file_ops_context_t;

bool file_ops_valid_name(const char *name);
bool file_ops_card_path(const char *path);
int file_ops_join(const char *directory, const char *name, char *out, size_t cap);
int file_ops_copy(const char *source, const char *destination, const file_ops_context_t *ctx);
int file_ops_move(const char *source, const char *destination);
int file_ops_delete(const char *path, const file_ops_context_t *ctx);
int file_ops_mkdir(const char *path);
