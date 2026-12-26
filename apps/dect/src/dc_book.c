#include "dc_book.h"

#include <stdio.h>
#include <string.h>

#include "os_appdata.h"

#define BOOK  "bases"
#define MAGIC 0x31424344u /* "DCB1" */

static struct {
    uint32_t magic, count;
    dc_known_t base[DC_KNOWN];
} s_book;
static bool s_changed;

void dc_book_open(void)
{
    const int n = os_appdata_read(BOOK, &s_book, sizeof s_book);
    s_changed = false;
    if (n < 8 || s_book.magic != MAGIC || s_book.count > DC_KNOWN ||
        (size_t)n < 8 + s_book.count * sizeof(dc_known_t)) {
        memset(&s_book, 0, sizeof s_book);
        s_book.magic = MAGIC;
        return;
    }
    for (uint32_t i = 0; i < s_book.count; i++) {
        s_book.base[i].name[DC_NAME - 1] = '\0';
        s_book.base[i].old = 1;
    }
}
dc_known_t *dc_book_find(uint64_t rfpi)
{
    for (uint32_t i = 0; i < s_book.count; i++) {
        if (s_book.base[i].rfpi == rfpi) {
            return &s_book.base[i];
        }
    }
    return NULL;
}
dc_known_t *dc_book_meet(uint64_t rfpi, int64_t now)
{
    dc_known_t *k = dc_book_find(rfpi);
    if (k) {
        return k;
    }
    if (s_book.count == DC_KNOWN) { /* they are in the order they came in */
        uint32_t i = 0;
        while (i < DC_KNOWN && s_book.base[i].name[0]) {
            i++;
        }
        if (i == DC_KNOWN) {
            return NULL;
        }
        s_book.count--;
        memmove(&s_book.base[i], &s_book.base[i + 1], (s_book.count - i) * sizeof *k);
    }
    k = &s_book.base[s_book.count++];
    *k = (dc_known_t){.rfpi = rfpi, .first = now};
    s_changed = true;
    return k;
}
void dc_book_name(uint64_t rfpi, const char *name)
{
    dc_known_t *k = dc_book_find(rfpi);
    if (k && strcmp(k->name, name) != 0) {
        snprintf(k->name, sizeof k->name, "%s", name);
        s_changed = true;
    }
}
void dc_book_save(void)
{
    if (s_changed && os_appdata_write(BOOK, &s_book, 8 + s_book.count * sizeof(dc_known_t))) {
        s_changed = false;
    }
}
