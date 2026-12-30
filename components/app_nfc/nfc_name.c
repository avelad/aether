#include "nfc_name.h"
#include <stdio.h>
#include <string.h>

#include "os_save.h"

static bool name_path(const char *card, char out[192])
{
    if (!card || strlen(card) > 160) {
        return false;
    }
    snprintf(out, 192, "%s.name", card);
    return true;
}
bool nfc_name_load(const char *card, char *out, size_t cap)
{
    char name[192];
    if (!out || !cap) {
        return false;
    }
    out[0] = 0;
    if (!name_path(card, name)) {
        return false;
    }
    FILE *f = os_save_recover(name) ? fopen(name, "rb") : NULL;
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
    if (!name_path(card, name)) {
        return false;
    }
    return os_save_remove(name);
}
bool nfc_name_save(const char *card, const char *text)
{
    char name[192];
    if (!text || strlen(text) >= NFC_NAME_CAP || strchr(text, '\n') || strchr(text, '\r') ||
        !name_path(card, name)) {
        return false;
    }
    /* Publishing an empty file also removes an alias atomically. */
    return os_save_file(name, text, strlen(text));
}
