#include "os_save.h"

#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool beside(const char *path, const char *suffix, char out[OS_SAVE_PATH_MAX])
{
    const int n = path && path[0] ? snprintf(out, OS_SAVE_PATH_MAX, "%s%s", path, suffix) : -1;
    return n > 0 && n < OS_SAVE_PATH_MAX;
}

static bool there(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

bool os_save_replace(const char *part, const char *path)
{
    char bak[OS_SAVE_PATH_MAX];
    struct stat st;
    if (!part) {
        return false;
    }
    bool ok = beside(path, ".bak", bak);
    if (ok && stat(path, &st) == 0) {
        /* Without <f>, a .bak is the last good copy: it goes only when there
         * is a file to take its place. */
        if (S_ISREG(st.st_mode)) {
            remove(bak);
            ok = rename(path, bak) == 0;
        } else {
            ok = false;
        }
    }
    if (ok && rename(part, path) == 0) {
        remove(bak);
        return true;
    }
    if (ok && !there(path)) {
        rename(bak, path);
    }
    remove(part);
    return false;
}

FILE *os_save_begin(const char *path)
{
    char tmp[OS_SAVE_PATH_MAX];
    return beside(path, ".tmp", tmp) ? fopen(tmp, "wb") : NULL;
}

bool os_save_end(FILE *f, const char *path, bool ok)
{
    if (!f) {
        return false;
    }
    ok = fflush(f) == 0 && ok;
    ok = fsync(fileno(f)) == 0 && ok;
    ok = fclose(f) == 0 && ok;
    char tmp[OS_SAVE_PATH_MAX];
    if (!beside(path, ".tmp", tmp)) {
        return false;
    }
    if (!ok) {
        remove(tmp);
        return false;
    }
    return os_save_replace(tmp, path);
}

bool os_save_file(const char *path, const void *data, size_t len)
{
    if (!data && len) {
        return false;
    }
    FILE *f = os_save_begin(path);
    return f && os_save_end(f, path, len == 0 || fwrite(data, 1, len, f) == len);
}

bool os_save_recover(const char *path)
{
    char bak[OS_SAVE_PATH_MAX];
    if (!beside(path, ".bak", bak)) {
        return false;
    }
    return there(path) || rename(bak, path) == 0;
}

bool os_save_remove(const char *path)
{
    char side[OS_SAVE_PATH_MAX];
    if (!beside(path, ".tmp", side)) {
        return false;
    }
    remove(side);
    if (beside(path, ".bak", side)) {
        remove(side);
    }
    remove(path);
    return !there(path);
}
