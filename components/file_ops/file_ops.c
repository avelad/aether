#include "file_ops.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifndef FILE_OPS_OPEN
#define FILE_OPS_OPEN open
#endif
#ifndef FILE_OPS_FSTAT
#define FILE_OPS_FSTAT fstat
#endif
#if defined(__APPLE__)
#include <sys/stdio.h>
#elif defined(__linux__)
#include <sys/syscall.h>
#endif

static int error(void)
{
    return errno ? errno : EIO;
}
static bool cancelled(const file_ops_context_t *ctx)
{
    return ctx && ctx->cancelled && ctx->cancelled(ctx->user);
}
static void progress(const file_ops_context_t *ctx, size_t bytes)
{
    if (ctx && ctx->progress) {
        ctx->progress(bytes, ctx->user);
    }
}

bool file_ops_valid_name(const char *name)
{
    if (!name || !*name || !strcmp(name, ".") || !strcmp(name, "..")) {
        return false;
    }
    size_t len = strlen(name);
    if (len > 255 || name[len - 1] == '.' || name[len - 1] == ' ') {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p) {
        if (*p < 32 || *p == 127 || strchr("/\\:*?\"<>|", *p)) {
            return false;
        }
    }
    return true;
}

bool file_ops_card_path(const char *path)
{
    if (!path || strncmp(path, "/sdcard/", 8) != 0 || strlen(path) >= FILE_OPS_PATH_MAX) {
        return false;
    }
    const char *p = path + 8;
    if (!*p) {
        return false;
    }
    while (*p) {
        const char *end = strchr(p, '/');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        if (!n || (n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.')) {
            return false;
        }
        if (!end) {
            return true;
        }
        p = end + 1;
        if (!*p) {
            return false;
        }
    }
    return false;
}

int file_ops_join(const char *directory, const char *name, char *out, size_t cap)
{
    if (!directory || !name || !out || !cap || !*name || strchr(name, '/') || !strcmp(name, ".") ||
        !strcmp(name, "..")) {
        return EINVAL;
    }
    int n = snprintf(out, cap, "%s/%s", directory, name);
    if (n < 0 || (size_t)n >= cap) {
        out[0] = 0;
        return ENAMETOOLONG;
    }
    return 0;
}

static int status(const char *path, struct stat *st)
{
#ifdef FILE_OPS_LSTAT
    return FILE_OPS_LSTAT(path, st);
#elif defined(ESP_PLATFORM)
    return stat(path, st); /* FAT has no symlinks. */
#else
    return lstat(path, st); /* Host fixtures must not escape through a symlink. */
#endif
}
static bool inside(const char *source, const char *destination)
{
    size_t n = strlen(source);
    return !strncmp(source, destination, n) && (destination[n] == '/' || destination[n] == 0);
}
static int remove_tree(const char *path, const file_ops_context_t *ctx, int depth)
{
    if (depth > FILE_OPS_DEPTH_MAX) {
        return ELOOP;
    }
    if (cancelled(ctx)) {
        return ECANCELED;
    }
    struct stat st;
    if (status(path, &st)) {
        return error();
    }
    if (!S_ISDIR(st.st_mode)) {
        return remove(path) == 0 ? 0 : error();
    }
    DIR *directory = opendir(path);
    if (!directory) {
        return error();
    }
    char *child = malloc(FILE_OPS_PATH_MAX);
    int result = child ? 0 : ENOMEM;
    struct dirent *entry;
    while (!result) {
        errno = 0;
        entry = readdir(directory);
        if (!entry) {
            if (errno) {
                result = error();
            }
            break;
        }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
            continue;
        }
        result = file_ops_join(path, entry->d_name, child, FILE_OPS_PATH_MAX);
        if (!result) {
            result = remove_tree(child, ctx, depth + 1);
        }
        progress(ctx, 0);
    }
    free(child);
    if (closedir(directory) && !result) {
        result = error();
    }
    if (!result && rmdir(path)) {
        result = error();
    }
    return result;
}

/* Writes the whole buffer, retrying interrupted writes; 0 or the error. */
static int write_all(int output, const unsigned char *buffer, ssize_t got)
{
    ssize_t written = 0;
    while (written < got) {
        ssize_t n = write(output, buffer + written, (size_t)(got - written));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return error();
        }
        written += n;
    }
    return 0;
}

static int copy_tree(const char *source, const char *destination, const file_ops_context_t *ctx, int depth);

/* Creates the directory and copies its entries into it; on failure removes only what it created. */
static int copy_dir(const char *source, const char *destination, const file_ops_context_t *ctx, int depth)
{
    if (mkdir(destination, 0775)) {
        return error();
    }
    DIR *dir = opendir(source);
    char *paths = malloc(2 * FILE_OPS_PATH_MAX);
    int result;
    if (!dir) {
        result = error();
    } else if (!paths) {
        result = ENOMEM;
    } else {
        result = 0;
    }
    while (!result) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno) {
                result = error();
            }
            break;
        }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
            continue;
        }
        result = file_ops_join(source, entry->d_name, paths, FILE_OPS_PATH_MAX);
        if (!result) {
            result = file_ops_join(destination, entry->d_name, paths + FILE_OPS_PATH_MAX, FILE_OPS_PATH_MAX);
        }
        if (!result) {
            result = copy_tree(paths, paths + FILE_OPS_PATH_MAX, ctx, depth + 1);
        }
        progress(ctx, 0);
    }
    free(paths);
    if (dir && closedir(dir) && !result) {
        result = error();
    }
    if (result) {
        remove_tree(destination, NULL, 0); /* Only the newly created tree. */
    }
    return result;
}

/* Copies one file, then checks the source did not change underneath the copy. */
static int copy_file(
    const char *source, const char *destination, const file_ops_context_t *ctx, const struct stat *st)
{
    int input = FILE_OPS_OPEN(source, O_RDONLY);
    if (input < 0) {
        return error();
    }
    int output = FILE_OPS_OPEN(destination, O_WRONLY | O_CREAT | O_EXCL, 0664);
    if (output < 0) {
        int result = error();
        close(input);
        return result;
    }
    unsigned char *buffer = malloc(32768);
    int result = buffer ? 0 : ENOMEM;
    while (!result) {
        if (cancelled(ctx)) {
            result = ECANCELED;
            break;
        }
        ssize_t got = read(input, buffer, 32768);
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            result = error();
            break;
        }
        if (!got) {
            break;
        }
        result = write_all(output, buffer, got);
        if (!result) {
            progress(ctx, (size_t)got);
        }
    }
    struct stat after;
    /* IDF's FAT fstat reports size but zero timestamps. Compare the descriptor's
     * size and the named entry's size/mtime, not unlike timestamp sources. */
    if (!result && (FILE_OPS_FSTAT(input, &after) || after.st_size != st->st_size || status(source, &after) ||
                       after.st_size != st->st_size || after.st_mtime != st->st_mtime)) {
        result = EIO;
    }
    if (!result && fsync(output)) {
        result = error();
    }
    free(buffer);
    if (close(output) && !result) {
        result = error();
    }
    close(input);
    if (result) {
        remove(destination);
    }
    return result;
}

static int copy_tree(const char *source, const char *destination, const file_ops_context_t *ctx, int depth)
{
    if (depth > FILE_OPS_DEPTH_MAX) {
        return ELOOP;
    }
    if (cancelled(ctx)) {
        return ECANCELED;
    }
    struct stat st;
    if (status(source, &st)) {
        return error();
    }
    if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)) {
        return ENOTSUP;
    }
    if (S_ISDIR(st.st_mode)) {
        return copy_dir(source, destination, ctx, depth);
    }
    return copy_file(source, destination, ctx, &st);
}

int file_ops_copy(const char *source, const char *destination, const file_ops_context_t *ctx)
{
    if (!source || !destination || inside(source, destination)) {
        return EINVAL;
    }
    if (strlen(source) >= FILE_OPS_PATH_MAX || strlen(destination) >= FILE_OPS_PATH_MAX) {
        return ENAMETOOLONG;
    }
    return copy_tree(source, destination, ctx, 0);
}
int file_ops_move(const char *source, const char *destination)
{
    if (!source || !destination || inside(source, destination)) {
        return EINVAL;
    }
    if (strlen(source) >= FILE_OPS_PATH_MAX || strlen(destination) >= FILE_OPS_PATH_MAX) {
        return ENAMETOOLONG;
    }
    struct stat st;
    if (status(source, &st)) {
        return error();
    }
    if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) {
        return ENOTSUP;
    }
#ifdef FILE_OPS_RENAME_NOREPLACE
    return FILE_OPS_RENAME_NOREPLACE(source, destination) == 0 ? 0 : error();
#elif defined(ESP_PLATFORM)
    /* ESP-IDF 5.5.5 vfs_fat_rename calls f_rename under its volume lock.
     * f_rename returns FR_EXIST for a different existing destination. */
    return rename(source, destination) == 0 ? 0 : error();
#elif defined(__APPLE__)
    return renamex_np(source, destination, RENAME_EXCL) == 0 ? 0 : error();
#elif defined(__linux__) && defined(SYS_renameat2)
    return syscall(SYS_renameat2, AT_FDCWD, source, AT_FDCWD, destination, 1) == 0 ? 0 : error();
#else
    return ENOTSUP;
#endif
}
int file_ops_delete(const char *path, const file_ops_context_t *ctx)
{
    if (!path || !*path || !strcmp(path, "/") || !strcmp(path, "/sdcard") || !strcmp(path, "/sdcard/")) {
        return EINVAL;
    }
    return remove_tree(path, ctx, 0);
}
int file_ops_mkdir(const char *path)
{
    return mkdir(path, 0775) == 0 ? 0 : error();
}
