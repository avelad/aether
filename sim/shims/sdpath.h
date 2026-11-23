/* Redirect /sdcard to sim/sdcard.
 *
 * The apps hardcode absolute paths ("/sdcard/notes", "/sdcard/DCIM"), as they
 * should -- that is where the card really is mounted on the device. Rather than
 * put #ifdefs through production code, the file calls are wrapped here and the
 * prefix is rewritten. Drop files into sim/sdcard/ from the Finder and Files,
 * Gallery, Music and Notes see them.
 */
#pragma once

/* These come first on purpose: once the macros below are defined, any later
 * system declaration of rmdir/rename would be rewritten too -- and on macOS
 * those carry __DARWIN_ALIAS asm labels, which then clash. */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#ifdef __APPLE__
#include <sys/stdio.h>
#endif

const char *sim_path(const char *p);
FILE *sim_fopen(const char *p, const char *mode);
DIR *sim_opendir(const char *p);
int sim_stat(const char *p, struct stat *st);
int sim_mkdir(const char *p, mode_t m);
int sim_remove(const char *p);
int sim_rename(const char *a, const char *b);
int sim_rmdir(const char *p);
int sim_open(const char *p, int flags, ...);
int sim_lstat(const char *p, struct stat *st);
int sim_rename_noreplace(const char *a, const char *b);

/* Count path lookups on this calling thread only. Regression tests use this
 * to ensure input handlers do not perform tile I/O while workers load them. */
void sim_fs_watch(const char *prefix);
unsigned sim_fs_watch_count(void);

#ifndef SIM_PATH_IMPL
/* Function-like on purpose: a bare `#define stat sim_stat` would also rewrite
 * every `struct stat` in every header that follows. */
#define fopen(p, m)               sim_fopen((p), (m))
#define opendir(p)                sim_opendir((p))
#define stat(p, s)                sim_stat((p), (s))
#define mkdir(p, m)               sim_mkdir((p), (m))
#define remove(p)                 sim_remove((p))
#define rename(a, b)              sim_rename((a), (b))
#define rmdir(p)                  sim_rmdir((p))
#define FILE_OPS_OPEN             sim_open
#define FILE_OPS_LSTAT            sim_lstat
#define FILE_OPS_RENAME_NOREPLACE sim_rename_noreplace
#endif
