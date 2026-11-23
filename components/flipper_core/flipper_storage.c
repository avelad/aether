/* Flipper's Storage service over stdio. See shim/storage/storage.h for why this
 * is only fourteen functions.
 *
 * TRUNCATE IS THE ONLY ONE THAT IS NOT A ONE-LINER, and it is worth saying why:
 * FAT through newlib has no ftruncate, so "cut the file here" is done the way
 * it has to be -- copy the head to a scratch file, swap, reopen at the same
 * offset. flipper_format uses it when a key is rewritten shorter than it was,
 * which is the `.sub` update path, so it is not dead code. */
#include "storage/storage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "furi.h"

/* Upstream code passes this around and never looks inside it. */
struct Storage {
    int unused;
};

static Storage s_storage;

Storage *flipper_storage_record(void)
{
    return &s_storage;
}

struct File {
    FILE *fp;
    char path[256];
    FS_Error error;
};

File *storage_file_alloc(Storage *storage)
{
    UNUSED(storage);
    File *f = calloc(1, sizeof(File));
    if (f) {
        f->error = FSE_OK;
    }
    return f;
}

void storage_file_free(File *file)
{
    if (!file) {
        return;
    }
    if (file->fp) {
        fclose(file->fp);
    }
    free(file);
}

/* Flipper's access/open pair maps onto fopen's modes; the combinations upstream
 * actually uses are read-existing, write-always and read-write-always. */
static const char *mode_for(FS_AccessMode access, FS_OpenMode open_mode)
{
    const bool wants_write = (access & FSAM_WRITE) != 0;
    const bool wants_read = (access & FSAM_READ) != 0;

    if (open_mode == FSOM_OPEN_APPEND) {
        return wants_read ? "a+" : "a";
    }
    if (open_mode == FSOM_CREATE_ALWAYS || open_mode == FSOM_CREATE_NEW) {
        return wants_read ? "w+" : "w";
    }
    if (open_mode == FSOM_OPEN_EXISTING) {
        return wants_write ? "r+" : "r";
    }
    /* FSOM_OPEN_ALWAYS: open, creating when missing, without truncating. */
    if (!wants_write) {
        return "r";
    }
    return "r+";
}

bool storage_file_open(File *file, const char *path, FS_AccessMode access_mode, FS_OpenMode open_mode)
{
    if (!file || !path) {
        return false;
    }
    if (file->fp) {
        file->error = FSE_ALREADY_OPEN;
        return false;
    }

    if (open_mode == FSOM_CREATE_NEW) {
        FILE *probe = fopen(path, "r");
        if (probe) {
            fclose(probe);
            file->error = FSE_EXIST;
            return false;
        }
    }

    const char *mode = mode_for(access_mode, open_mode);
    file->fp = fopen(path, mode);
    /* "r+" on a file that does not exist fails, but FSOM_OPEN_ALWAYS promises
     * to create it -- so make it, then reopen for update. */
    if (!file->fp && open_mode == FSOM_OPEN_ALWAYS && (access_mode & FSAM_WRITE)) {
        FILE *create = fopen(path, "w");
        if (create) {
            fclose(create);
            file->fp = fopen(path, "r+");
        }
    }
    if (!file->fp) {
        file->error = FSE_NOT_EXIST;
        return false;
    }

    snprintf(file->path, sizeof(file->path), "%s", path);
    file->error = FSE_OK;
    return true;
}

bool storage_file_close(File *file)
{
    if (!file || !file->fp) {
        return false;
    }
    const bool ok = fclose(file->fp) == 0;
    file->fp = NULL;
    return ok;
}

bool storage_file_is_open(File *file)
{
    return file && file->fp;
}

size_t storage_file_read(File *file, void *buff, size_t bytes_to_read)
{
    if (!file || !file->fp || !buff) {
        return 0;
    }
    return fread(buff, 1, bytes_to_read, file->fp);
}

size_t storage_file_write(File *file, const void *buff, size_t bytes_to_write)
{
    if (!file || !file->fp || !buff) {
        return 0;
    }
    return fwrite(buff, 1, bytes_to_write, file->fp);
}

bool storage_file_seek(File *file, uint32_t offset, bool from_start)
{
    if (!file || !file->fp) {
        return false;
    }
    return fseek(file->fp, (long)offset, from_start ? SEEK_SET : SEEK_CUR) == 0;
}

uint64_t storage_file_tell(File *file)
{
    if (!file || !file->fp) {
        return 0;
    }
    const long pos = ftell(file->fp);
    return pos < 0 ? 0 : (uint64_t)pos;
}

uint64_t storage_file_size(File *file)
{
    if (!file || !file->fp) {
        return 0;
    }
    const long here = ftell(file->fp);
    if (here < 0 || fseek(file->fp, 0, SEEK_END) != 0) {
        return 0;
    }
    const long end = ftell(file->fp);
    fseek(file->fp, here, SEEK_SET);
    return end < 0 ? 0 : (uint64_t)end;
}

bool storage_file_sync(File *file)
{
    if (!file || !file->fp) {
        return false;
    }
    return fflush(file->fp) == 0;
}

bool storage_file_eof(File *file)
{
    if (!file || !file->fp) {
        return true;
    }
    /* feof() only reports true AFTER a read has hit the end, which is not what
     * the stream layer asks: it wants "is the cursor at the end". */
    const long here = ftell(file->fp);
    if (here < 0) {
        return true;
    }
    if (fseek(file->fp, 0, SEEK_END) != 0) {
        return true;
    }
    const long end = ftell(file->fp);
    fseek(file->fp, here, SEEK_SET);
    return here >= end;
}

FS_Error storage_file_get_error(File *file)
{
    return file ? file->error : FSE_INVALID_PARAMETER;
}

/* No ftruncate on this FAT: copy the head out, swap the files, come back to
 * where the cursor was. */
bool storage_file_truncate(File *file)
{
    if (!file || !file->fp || !file->path[0]) {
        return false;
    }

    const long cut = ftell(file->fp);
    if (cut < 0) {
        return false;
    }
    fflush(file->fp);

    char tmp[sizeof(file->path) + 8];
    snprintf(tmp, sizeof(tmp), "%s.trunc", file->path);

    FILE *dst = fopen(tmp, "w");
    if (!dst) {
        return false;
    }

    if (fseek(file->fp, 0, SEEK_SET) != 0) {
        fclose(dst);
        remove(tmp);
        return false;
    }

    bool ok = true;
    long left = cut;
    char buf[512];
    while (left > 0) {
        const size_t want = (size_t)(left < (long)sizeof(buf) ? left : (long)sizeof(buf));
        const size_t got = fread(buf, 1, want, file->fp);
        if (got == 0) {
            break;
        }
        if (fwrite(buf, 1, got, dst) != got) {
            ok = false;
            break;
        }
        left -= (long)got;
    }
    fclose(dst);
    fclose(file->fp);
    file->fp = NULL;

    if (!ok || remove(file->path) != 0 || rename(tmp, file->path) != 0) {
        remove(tmp);
        file->fp = fopen(file->path, "r+");
        return false;
    }

    file->fp = fopen(file->path, "r+");
    if (!file->fp) {
        return false;
    }
    return fseek(file->fp, cut, SEEK_SET) == 0;
}

FS_Error storage_common_remove(Storage *storage, const char *path)
{
    UNUSED(storage);
    if (!path) {
        return FSE_INVALID_PARAMETER;
    }
    return remove(path) == 0 ? FSE_OK : FSE_NOT_EXIST;
}

void storage_get_next_filename(Storage *storage, const char *dirname, const char *filename,
    const char *fileextension, FuriString *nextfilename, uint8_t max_len)
{
    UNUSED(storage);
    UNUSED(max_len);
    if (!nextfilename) {
        return;
    }

    char candidate[300];
    for (unsigned i = 0; i < 1000; i++) {
        if (i == 0) {
            snprintf(candidate, sizeof(candidate), "%s/%s%s", dirname, filename, fileextension);
        } else {
            snprintf(candidate, sizeof(candidate), "%s/%s%u%s", dirname, filename, i, fileextension);
        }
        FILE *probe = fopen(candidate, "r");
        if (!probe) {
            /* Upstream hands back the NAME, not the path. */
            if (i == 0) {
                furi_string_printf(nextfilename, "%s", filename);
            } else {
                furi_string_printf(nextfilename, "%s%u", filename, i);
            }
            return;
        }
        fclose(probe);
    }
    furi_string_printf(nextfilename, "%s", filename);
}
