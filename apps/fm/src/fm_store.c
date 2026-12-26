/* fm_store.h. Three small files (os_appdata.h), each with its version first: a
 * file of another one, or cut short, is as if it were not there. */
#include "fm_store.h"

#include <stdlib.h>
#include <string.h>

#include "os_appdata.h"

#define VERSION 1u

typedef struct {
    uint32_t version;
    uint32_t hz;
    uint32_t notice_seen;
} state_file_t;

typedef struct {
    uint32_t version;
    uint32_t n;
    fm_station_t st[FM_FAVS_MAX];
} favs_file_t;

typedef struct {
    uint32_t version;
    uint32_t n;
    int64_t when;
    int8_t levels[OS_FM_STEPS + 2];
    fm_station_t st[OS_FM_FOUND_MAX];
} search_file_t;

fm_store_t g_fm;

void fm_copy(char *out, const char *in, size_t cap)
{
    size_t n = strlen(in);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((uint8_t)in[n] & 0xC0) == 0x80) {
            n--;
        }
    }
    memcpy(out, in, n);
    out[n] = '\0';
}

static bool in_band(uint32_t hz)
{
    return hz >= OS_FM_MIN_HZ && hz <= OS_FM_MAX_HZ && (hz - OS_FM_MIN_HZ) % OS_FM_STEP_HZ == 0;
}

/* Only what makes sense, and every name with its end. */
static int stations_read(fm_station_t *out, const fm_station_t *in, uint32_t n, int max)
{
    int k = 0;
    for (uint32_t i = 0; i < n && k < max; i++) {
        if (in_band(in[i].hz)) {
            out[k] = in[i];
            out[k].name[FM_NAME_BYTES - 1] = '\0';
            k++;
        }
    }
    return k;
}

static int by_hz(const void *a, const void *b)
{
    const uint32_t x = ((const fm_station_t *)a)->hz;
    const uint32_t y = ((const fm_station_t *)b)->hz;
    return (x > y) - (x < y);
}

bool fm_store_load_search(void)
{
    search_file_t *l = malloc(sizeof *l);
    const bool ok = l && os_appdata_read("search", l, sizeof *l) == (int)sizeof *l && l->version == VERSION;
    if (ok) {
        g_fm.found_n = stations_read(g_fm.found, l->st, l->n, OS_FM_FOUND_MAX);
        g_fm.when = l->when;
        memcpy(g_fm.levels, l->levels, sizeof g_fm.levels);
    }
    free(l);
    return ok;
}

void fm_store_load(void)
{
    memset(&g_fm, 0, sizeof g_fm);
    memset(g_fm.levels, -127, sizeof g_fm.levels);
    g_fm.when = -1;
    g_fm.hz = 98000000;

    state_file_t s;
    if (os_appdata_read("state", &s, sizeof s) == (int)sizeof s && s.version == VERSION) {
        g_fm.hz = in_band(s.hz) ? s.hz : g_fm.hz;
        g_fm.notice_seen = s.notice_seen != 0;
    }
    favs_file_t *f = malloc(sizeof *f);
    if (f && os_appdata_read("favourites", f, sizeof *f) == (int)sizeof *f && f->version == VERSION) {
        g_fm.favs_n = stations_read(g_fm.favs, f->st, f->n, FM_FAVS_MAX);
        qsort(g_fm.favs, (size_t)g_fm.favs_n, sizeof g_fm.favs[0], by_hz);
    }
    free(f);
    fm_store_load_search();
}

void fm_store_save_state(void)
{
    const state_file_t s = {.version = VERSION, .hz = g_fm.hz, .notice_seen = g_fm.notice_seen};
    os_appdata_write("state", &s, sizeof s);
}

void fm_store_save_favs(void)
{
    favs_file_t *f = calloc(1, sizeof *f);
    if (f) {
        f->version = VERSION;
        f->n = (uint32_t)g_fm.favs_n;
        memcpy(f->st, g_fm.favs, sizeof f->st);
        os_appdata_write("favourites", f, sizeof *f);
        free(f);
    }
}

void fm_store_save_search(void)
{
    search_file_t *l = calloc(1, sizeof *l);
    if (l) {
        l->version = VERSION;
        l->n = (uint32_t)g_fm.found_n;
        l->when = g_fm.when;
        memcpy(l->levels, g_fm.levels, sizeof g_fm.levels);
        memcpy(l->st, g_fm.found, sizeof l->st);
        os_appdata_write("search", l, sizeof *l);
        free(l);
    }
}

static fm_station_t *find(fm_station_t *st, int n, uint32_t hz)
{
    for (int i = 0; i < n; i++) {
        if (st[i].hz == hz) {
            return &st[i];
        }
    }
    return NULL;
}

fm_station_t *fm_fav(uint32_t hz)
{
    return find(g_fm.favs, g_fm.favs_n, hz);
}

fm_station_t *fm_found(uint32_t hz)
{
    return find(g_fm.found, g_fm.found_n, hz);
}

bool fm_fav_put(uint32_t hz, const char *name, int16_t pty)
{
    fm_station_t *f = fm_fav(hz);
    if (!f) {
        if (g_fm.favs_n == FM_FAVS_MAX) {
            return false;
        }
        f = &g_fm.favs[g_fm.favs_n++];
        memset(f, 0, sizeof *f);
        f->hz = hz;
    }
    f->pty = pty;
    fm_copy(f->name, name, sizeof f->name);
    qsort(g_fm.favs, (size_t)g_fm.favs_n, sizeof g_fm.favs[0], by_hz);
    fm_store_save_favs();
    return true;
}

void fm_fav_remove(uint32_t hz)
{
    fm_station_t *f = fm_fav(hz);
    if (!f) {
        return;
    }
    const size_t after = (size_t)(&g_fm.favs[g_fm.favs_n] - (f + 1));
    memmove(f, f + 1, after * sizeof *f);
    g_fm.favs_n--;
    fm_store_save_favs();
}
