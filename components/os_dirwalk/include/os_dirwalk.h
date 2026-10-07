/*
 * os_dirwalk — one directory listing, for the three apps that browse the card.
 *
 * Gallery, Music and Files each walk the microSD from a different starting
 * point — /sdcard/DCIM, /sdcard/Music and /sdcard — and each had written the
 * same walk out longhand: open, two passes so folders come first, skip
 * dotfiles, build the full path with an overflow guard, stat it, classify it.
 * Three copies, and the differences between them were not decisions.
 *
 * WHAT THIS IS NOT. It is not a file browser widget. The three apps genuinely
 * differ in what they do with an entry — Gallery keeps images and counts them,
 * Music reads ID3 tags into a parallel table, Files keeps everything and shows
 * sizes — so the callback is the seam, and the walk is all that moves here.
 * A component that tried to own the rows as well would need an escape hatch for
 * each of the three, which is UI-DESIGN §14's rule about widening.
 *
 * THE OVERFLOW GUARD IS THE POINT, not the loop. All three built
 * `dir + "/" + name` into a fixed buffer, and the check that the join fitted
 * was one `snprintf` return value that is easy to write and easier to forget:
 * a truncated path stats the WRONG FILE, silently. Here it is written once and
 * tested against a name long enough to trigger it.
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
#define OS_DIR_PATH_MAX  512

/* The longest single entry name, which is what FAT's long-file-name support
 * allows plus the terminator.
 *
 * IT IS HERE BECAUSE THREE APPS EACH PICKED THEIR OWN AND TWO PICKED WRONG.
 * Music and Gallery used 64, Files used 128. A folder called "Michael Jackson -
 * Michael_ Songs From The Motion Picture 2026 Mp3" is 65 characters, so Music
 * copied 63 of them, built a path to a directory that does not exist, and
 * showed an empty list -- while Files, three apps over, listed the same folder
 * perfectly. It was reported as "Music does not show my music". */
#define OS_DIR_NAME_MAX  256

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
    bool        isdir;
    long        size;   /* bytes; 0 for a directory */
    /* Last modification, from the same stat(). With `size`, what tells a
     * caller that a file it has seen before is still the same file. */
    time_t      mtime;
} os_dir_entry_t;

/* Called once per entry. DIRECTORIES FIRST, THEN FILES, EACH ALPHABETICALLY —
 * case-insensitively, so "abba" and "ABBA" land together rather than in two
 * blocks either side of the lowercase letters.
 *
 * It used to be "whatever order the filesystem gives", which on FAT is creation
 * order: an album copied to the card listed as 04, 05, 02, 12, 07 in all three
 * browsers. Sorting has to happen here rather than in each app, because it is
 * the only place that sees every entry. */
typedef void (*os_dir_cb)(const os_dir_entry_t *e, void *user);

/* Walk `dir`, calling `cb` for each entry that is not a dotfile.
 *
 * Returns how many entries were visited, or -1 if the directory could not be
 * opened — which callers need to tell apart from "it is empty", because those
 * two want different screens (UI-DESIGN §13). */
int os_dirwalk(const char *dir, os_dir_cb cb, void *user);

/* Case-insensitive extension test: os_dirwalk_ext_is("a.JPG", ".jpg") is true.
 * `ext` includes the dot. All three apps had their own copy of this. */
bool os_dirwalk_ext_is(const char *name, const char *ext);

/* "673 B", "25.9 KB", "1.4 MB". Files and Gallery had identical copies.
 * Writes at most `max` bytes including the terminator. */
void os_dirwalk_size_text(long bytes, char *out, size_t max);

#ifdef __cplusplus
}
#endif
