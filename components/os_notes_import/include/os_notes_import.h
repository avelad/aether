/* Put text into Notes from somewhere else in the OS.
 *
 * Its own tiny component rather than a function on app_notes, so that anything
 * wanting to save text does not have to depend on the whole editor -- and so
 * Notes does not have to know who is asking. */
#ifndef OS_NOTES_IMPORT_H
#define OS_NOTES_IMPORT_H

#include <stdbool.h>

/* Writes a new note holding `text`. False when there is no card to write to,
 * which is the only way this fails. */
bool os_notes_import(const char *text);

#endif
