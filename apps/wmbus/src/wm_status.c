/* A meter's status in words: wm_status.h. */
#include "wm_status.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void wm_word(wm_words_t *w, const char *s)
{
    if (!s[0] || strcmp(s, "OK") == 0) {
        return;
    }
    for (int i = 0; i < w->n; i++) {
        if (strcmp(w->w[i], s) == 0) {
            return;
        }
    }
    if (w->n < (int)(sizeof w->w / sizeof *w->w)) {
        snprintf(w->w[w->n++], sizeof w->w[0], "%s", s);
    }
}

static void leftover(wm_words_t *w, const char *rule, const char *fmt, uint64_t v)
{
    char num[24];
    char s[48];
    snprintf(num, sizeof num, fmt, (unsigned long long)v);
    snprintf(s, sizeof s, "%s_%s", rule, num);
    wm_word(w, s);
}

void wm_bits(wm_words_t *w, uint64_t v, uint64_t mask, const wm_flag_t *map, size_t n, const char *rule)
{
    v &= mask;
    for (size_t i = 0; i < n; i++) {
        const bool set = (v & map[i].bit & mask) != 0;
        if (map[i].name[0] == '!') {
            if (!set) {
                wm_word(w, map[i].name + 1);
            }
        } else if (set) {
            wm_word(w, map[i].name);
        }
        v &= ~map[i].bit;
    }
    if (v) {
        leftover(w, rule, "%llX", v);
    }
}

void wm_index(wm_words_t *w, uint64_t v, uint64_t mask, const wm_flag_t *map, size_t n, const char *rule)
{
    v &= mask;
    for (size_t i = 0; i < n; i++) {
        if (v == map[i].bit) {
            wm_word(w, map[i].name);
            return;
        }
    }
    leftover(w, rule, "%llX", v);
}

void wm_decimals(wm_words_t *w, uint64_t v, uint64_t mod, const wm_flag_t *map, size_t n, const char *rule)
{
    v = mod ? v % mod : v;
    for (size_t i = 0; i < n && v; i++) {
        if (v >= map[i].bit) {
            wm_word(w, map[i].name);
            v -= map[i].bit;
        }
    }
    if (v) {
        leftover(w, rule, "%llu", v);
    }
}

void wm_tpl_words(wm_words_t *w, uint8_t sts, const wm_flag_t *vendor, size_t nv, uint8_t vmask)
{
    static const struct {
        uint8_t mask, value;
        const char *name;
    } STD[] = {
        {0x03, 0x01, "BUSY"},          {0x03, 0x02, "ERROR"},           {0x03, 0x03, "ALARM"},
        {0x04, 0x04, "POWER_LOW"},     {0x08, 0x08, "PERMANENT_ERROR"}, {0x10, 0x10, "TEMPORARY_ERROR"},
    };
    if (vendor && (vmask & 0x1F)) {
        wm_bits(w, sts, vmask, vendor, nv, "TPL_STS");
        return;
    }
    for (size_t i = 0; i < sizeof STD / sizeof *STD; i++) {
        if ((sts & STD[i].mask) == STD[i].value) {
            wm_word(w, STD[i].name);
        }
    }
    if (sts & 0xE0) {
        if (vendor) {
            wm_bits(w, sts & 0xE0u, vmask, vendor, nv, "TPL_STS");
        } else {
            leftover(w, "TPL_STS", "%llu", sts & 0xE0u);
        }
    }
}

static int word_cmp(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

void wm_status_set(wm_frame_t *f, wm_words_t *w)
{
    qsort(w->w, (size_t)w->n, sizeof w->w[0], word_cmp);
    size_t o = 0;
    f->status[0] = '\0';
    for (int i = 0; i < w->n && o < sizeof f->status; i++) {
        o += (size_t)snprintf(f->status + o, sizeof f->status - o, "%s%s", o ? " " : "", w->w[i]);
    }
    if (!f->status[0]) {
        snprintf(f->status, sizeof f->status, "OK");
    }
}
