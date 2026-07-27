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

#define SIM_PATH_IMPL 1
#include "sdpath.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SD_ON_DEVICE "/sdcard"
#define STORE_ON_DEVICE "/store"      /* the internal LittleFS partition */
#define RING 8

/* A small ring of buffers: these paths are short-lived (handed straight to
 * fopen and forgotten) and a few threads may be in here at once. */
static char s_buf[RING][512];
static int  s_next;

const char *sim_path(const char *p)
{
    if (!p) return p;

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

FILE *sim_fopen(const char *p, const char *m) { return fopen(sim_path(p), m); }
DIR  *sim_opendir(const char *p) { return opendir(sim_path(p)); }
int   sim_stat(const char *p, struct stat *st) { return stat(sim_path(p), st); }
int   sim_mkdir(const char *p, mode_t m) { return mkdir(sim_path(p), m); }
int   sim_remove(const char *p) { return remove(sim_path(p)); }
int   sim_rmdir(const char *p) { return rmdir(sim_path(p)); }

int sim_rename(const char *a, const char *b)
{
    /* Both need rewriting, and sim_path's ring makes that safe to nest. */
    char from[512];
    snprintf(from, sizeof from, "%s", sim_path(a));
    return rename(from, sim_path(b));
}
