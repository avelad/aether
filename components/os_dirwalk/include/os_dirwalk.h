/*
 * os_dirwalk — one directory listing, for the apps that browse the card.
 *
 * Folders come first, dotfiles are skipped, and each entry reaches the callback
 * with its full path, already checked. Gallery, Music and Files differ in what
 * they do with an entry, so the callback decides that; this is not a file
 * browser.
 *
 * A path that does not fit is left out: cut short, it would name another file.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The longest path this walker will assemble. Long enough for /sdcard plus
 * several nested folders and a 255-byte name, which is what FAT allows. */
#define OS_DIR_PATH_MAX 512

/* The longest single entry name, which is what FAT's long-file-name support
 * allows plus the terminator.
 *
 * IT IS HERE BECAUSE THREE APPS EACH PICKED THEIR OWN AND TWO PICKED WRONG.
 * Music and Gallery used 64, Files used 128. A folder called "Michael Jackson -
 * Michael_ Songs From The Motion Picture 2026 Mp3" is 65 characters, so Music
 * copied 63 of them, built a path to a directory that does not exist, and
 * showed an empty list -- while Files, three apps over, listed the same folder
 * perfectly. It was reported as "Music does not show my music". */
#define OS_DIR_NAME_MAX 256

typedef struct {
    const char *name;   /* the entry alone, as the filesystem holds it */
    /* The same name, with decomposed accents joined into single characters.
     *
     * USE THIS FOR ANYTHING A PERSON READS, AND `name` FOR ANYTHING THAT OPENS
     * A FILE. macOS writes filenames decomposed -- "Pócimas" is stored as o
     * followed by a combining acute -- and no font has a glyph for an accent
     * on its own, so the card's folders listed as "Po□cimas". Composing the
     * path instead of the label would name a file that does not exist. */
    const char *label;
    const char *path;   /* dir + "/" + name, already joined and bounded */
    bool isdir;
    long size;   /* bytes; 0 for a directory */
    /* Last modification, from the same stat(). With `size`, what tells a
     * caller that a file it has seen before is still the same file. */
    time_t mtime;
} os_dir_entry_t;

/* Called once per entry. DIRECTORIES FIRST, THEN FILES, EACH ALPHABETICALLY —
 * case-insensitively, so "abba" and "ABBA" land together rather than in two
 * blocks either side of the lowercase letters.
 *
 * "Whatever order the filesystem gives" is, on FAT, creation order: an album
 * copied to the card would list as 04, 05, 02, 12, 07 in all three browsers.
 * Sorting has to happen here rather than in each app, because it is
 * the only place that sees every entry. */
typedef void (*os_dir_cb)(const os_dir_entry_t *e, void *user);

/* Walk `dir`, calling `cb` for each entry that is not a dotfile.
 *
 * Returns how many entries were visited, or -1 if the directory could not be
 * opened — which callers need to tell apart from "it is empty", because those
 * two want different screens. */
int os_dirwalk(const char *dir, os_dir_cb cb, void *user);

/* Case-insensitive extension test: os_dirwalk_ext_is("a.JPG", ".jpg") is true.
 * `ext` includes the dot. */
bool os_dirwalk_ext_is(const char *name, const char *ext);

#ifdef __cplusplus
}
#endif
