/* The build force-includes sdpath.h into every file, this one included -- so
 * the macros are already in place by the time we get here and would turn each
 * wrapper below into a call to itself. Undo them first. */
#undef fopen
#undef opendir
#undef stat
#undef mkdir
#undef remove
#undef rename
#undef rmdir
#undef open
#undef lstat
#undef renamex_np

#define SIM_PATH_IMPL 1
#include "sdpath.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdarg.h>
#include <errno.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif

#define SD_ON_DEVICE    "/sdcard"
#define STORE_ON_DEVICE "/store"      /* the internal LittleFS partition */
#define RING            8

/* A small ring of buffers: these paths are short-lived (handed straight to
 * fopen and forgotten) and a few threads may be in here at once. */
static char s_buf[RING][512];
static int s_next;

const char *sim_path(const char *p)
{
    if (!p) {
        return p;
    }

    size_t n = strlen(SD_ON_DEVICE);
    if (strncmp(p, SD_ON_DEVICE, n) == 0) {
        int i = __atomic_fetch_add(&s_next, 1, __ATOMIC_RELAXED) % RING;
        const char *root = getenv("AETHER_SIM_SD");
        snprintf(s_buf[i], sizeof s_buf[i], "%s%s", root ? root : "sdcard", p + n);
        return s_buf[i];
    }

    /* The internal store gets the same treatment: on the device this is a
     * LittleFS partition, here it is a directory, and os_store's atomic
     * write-then-rename works identically over both. */
    n = strlen(STORE_ON_DEVICE);
    if (strncmp(p, STORE_ON_DEVICE, n) == 0) {
        int i = __atomic_fetch_add(&s_next, 1, __ATOMIC_RELAXED) % RING;
        const char *root = getenv("AETHER_SIM_STORE");
        snprintf(s_buf[i], sizeof s_buf[i], "%s%s", root ? root : "store", p + n);
        return s_buf[i];
    }
    return p;
}

static _Thread_local const char *s_watch_prefix;
static _Thread_local unsigned s_watch_count;

void sim_fs_watch(const char *prefix)
{
    s_watch_prefix = prefix;
    s_watch_count = 0;
}
unsigned sim_fs_watch_count(void)
{
    return s_watch_count;
}
static void watch_path(const char *path)
{
    if (s_watch_prefix && path && !strncmp(path, s_watch_prefix, strlen(s_watch_prefix))) {
        s_watch_count++;
    }
}

FILE *sim_fopen(const char *p, const char *m)
{
    watch_path(p);
    return fopen(sim_path(p), m);
}
DIR *sim_opendir(const char *p)
{
    watch_path(p);
    return opendir(sim_path(p));
}
int sim_stat(const char *p, struct stat *st)
{
    watch_path(p);
    return stat(sim_path(p), st);
}
int sim_mkdir(const char *p, mode_t m)
{
    return mkdir(sim_path(p), m);
}
int sim_remove(const char *p)
{
    return remove(sim_path(p));
}
int sim_rmdir(const char *p)
{
    return rmdir(sim_path(p));
}
int sim_lstat(const char *p, struct stat *st)
{
    return lstat(sim_path(p), st);
}
int sim_open(const char *p, int flags, ...)
{
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
    }
    return open(sim_path(p), flags, mode);
}
int sim_rename_noreplace(const char *a, const char *b)
{
    char from[512];
    snprintf(from, sizeof from, "%s", sim_path(a));
#ifdef __APPLE__
    return renamex_np(from, sim_path(b), RENAME_EXCL);
#elif defined(__linux__) && defined(SYS_renameat2)
    return syscall(SYS_renameat2, AT_FDCWD, from, AT_FDCWD, sim_path(b), 1);
#else
    errno = ENOTSUP;
    return -1;
#endif
}

int sim_rename(const char *a, const char *b)
{
    /* Both need rewriting, and sim_path's ring makes that safe to nest. */
    char from[512];
    snprintf(from, sizeof from, "%s", sim_path(a));
    return rename(from, sim_path(b));
}
