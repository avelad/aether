#define _DARWIN_C_SOURCE 1
#define _POSIX_C_SOURCE  200809L
#include "nfc_name.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
static void raw(const char *p, const char *text)
{
    FILE *f = fopen(p, "wb");
    assert(f);
    assert(fwrite(text, 1, strlen(text), f) == strlen(text));
    assert(!fclose(f));
}
int main(void)
{
    char dir[] = "/tmp/aether-nfc-name-XXXXXX";
    assert(mkdtemp(dir));
    char card[160], name[192], backup[192], out[NFC_NAME_CAP];
    snprintf(card, sizeof card, "%s/04AB.nfc", dir);
    snprintf(name, sizeof name, "%s.name", card);
    snprintf(backup, sizeof backup, "%s.name.bak", card);
    raw(card, "NFC fixture remains unchanged ");
    raw(name, "Llave caf\xc3\xa9");
    assert(nfc_name_load(card, out, sizeof out) && !strcmp(out, "Llave caf\xc3\xa9"));
    assert(nfc_name_save(card, "  Exact case  "));
    FILE *f = fopen(name, "rb");
    assert(f);
    char bytes[32] = {0};
    assert(fread(bytes, 1, 32, f) == 14);
    fclose(f);
    assert(!memcmp(bytes, "  Exact case  ", 14));
    assert(!nfc_name_save(card, "invalid\nname"));
    char large[130];
    memset(large, 'A', 129);
    large[129] = 0;
    assert(!nfc_name_save(card, large));
    assert(nfc_name_load(card, out, sizeof out) && !strcmp(out, "  Exact case  "));
    assert(!nfc_name_load(card, out, 4) && out[0] == 0);
    assert(nfc_name_save(card, ""));
    assert(nfc_name_load(card, out, sizeof out) && !out[0]);
    assert(!remove(name));
    raw(backup, "Recovered name");
    assert(nfc_name_load(card, out, sizeof out) && !strcmp(out, "Recovered name"));
    raw(name, "bad\nmetadata");
    assert(!nfc_name_load(card, out, sizeof out) && !out[0]);
    assert(nfc_name_remove(card));
    assert(nfc_name_remove(card));
    assert(!mkdir(name, 0700));
    assert(!nfc_name_save(card, "Keep directory"));
    assert(!rmdir(name));
    f = fopen(card, "rb");
    assert(f);
    memset(bytes, 0, sizeof bytes);
    assert(fread(bytes, 1, 32, f) == 30);
    fclose(f);
    assert(!memcmp(bytes, "NFC fixture remains unchanged ", 30));
    unlink(card);
    rmdir(dir);
    puts("nfc names: passed");
}
