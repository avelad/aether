#include "os_storage.h"
#include "os_notes_import.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "board.h"

/* Same directory and the same one-file-per-note shape app_notes uses: the
 * filename is the epoch second it was made, and the app picks it up next time
 * it scans. Duplicated here rather than shared because it is two lines and a
 * shared header for them would be the larger dependency. */
#define NOTES_DIR "/sdcard/notes"

bool os_notes_import(const char *text)
{
    if (!text || !board_sd_mounted()) {
        return false;
    }

    os_storage_ensure(NOTES_DIR);

    char path[128];
    snprintf(path, sizeof path, "%s/%lld.txt", NOTES_DIR, (long long)time(NULL));
    FILE *f = fopen(path, "wb");
    if (!f) {
        return false;
    }
    size_t n = strlen(text);
    bool ok = fwrite(text, 1, n, f) == n;
    fclose(f);
    if (!ok) {
        remove(path);
    }
    return ok;
}
