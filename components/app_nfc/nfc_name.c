#include "nfc_name.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static bool paths(const char *card, char *name, char *tmp, char *backup)
{
    if (!card || strlen(card) > 160) {
        return false;
    }
    snprintf(name, 192, "%s.name", card);
    snprintf(tmp, 192, "%s.name.tmp", card);
    snprintf(backup, 192, "%s.name.bak", card);
    return true;
}
bool nfc_name_load(const char *card, char *out, size_t cap)
{
    char name[192];
    char tmp[192];
    char backup[192];
    if (!out || !cap) {
        return false;
    }
    out[0] = 0;
    if (!paths(card, name, tmp, backup)) {
        return false;
    }
    FILE *f = fopen(name, "rb");
    if (!f && errno == ENOENT && !rename(backup, name)) {
        f = fopen(name, "rb");
    }
    if (!f) {
        return false;
    }
    char buf[NFC_NAME_CAP];
    size_t n = fread(buf, 1, sizeof buf, f);
    bool ok = n < sizeof buf && n < cap && !ferror(f) && feof(f);
    if (memchr(buf, '\0', n) || memchr(buf, '\n', n) || memchr(buf, '\r', n)) {
        ok = false;
    }
    if (fclose(f)) {
        ok = false;
    }
    if (ok) {
        memcpy(out, buf, n);
        out[n] = 0;
    }
    return ok;
}
bool nfc_name_remove(const char *card)
{
    char name[192];
    char tmp[192];
    char backup[192];
    if (!paths(card, name, tmp, backup)) {
        return false;
    }
    bool ok = !remove(name) || errno == ENOENT;
    if (remove(backup) && errno != ENOENT) {
        ok = false;
    }
    if (remove(tmp) && errno != ENOENT) {
        ok = false;
    }
    return ok;
}
bool nfc_name_save(const char *card, const char *text)
{
    char name[192];
    char tmp[192];
    char backup[192];
    if (!text || strlen(text) >= NFC_NAME_CAP || strchr(text, '\n') || strchr(text, '\r') ||
        !paths(card, name, tmp, backup)) {
        return false;
    }
    struct stat target;
    if (!stat(name, &target) && !S_ISREG(target.st_mode)) {
        return false;
    }
    /* Publishing an empty file also removes an alias atomically. */
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        return false;
    }
    size_t len = strlen(text);
    bool ok = fwrite(text, 1, len, f) == len;
    if (fflush(f)) {
        ok = false;
    }
    if (fsync(fileno(f))) {
        ok = false;
    }
    if (fclose(f)) {
        ok = false;
    }
    bool moved = false;
    if (ok && access(name, F_OK) == 0) {
        if (remove(backup) && errno != ENOENT) {
            ok = false;
        }
        if (ok) {
            moved = rename(name, backup) == 0;
            ok = moved;
        }
    }
    if (ok && rename(tmp, name)) {
        ok = false;
        if (moved) {
            rename(backup, name);
        }
    }
    if (ok && moved) {
        remove(backup);
    }
    if (!ok) {
        remove(tmp);
    }
    return ok;
}
