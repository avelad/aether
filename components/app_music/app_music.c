/*
 * Music — plays WAV and MP3 files off the microSD through the ES8311.
 *
 * A FreeRTOS task owns the file and streams PCM to board_audio_play_write();
 * the UI never touches it, it just polls shared state from an LVGL timer, so
 * playback keeps going while you browse other apps. MP3 is decoded with the
 * Helix fixed-point decoder; ID3v2/ID3v1 tags are parsed in-tree (output is
 * UTF-8, which is what LVGL wants).
 */
#include "app_music.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "image_decode.h"
#include "lvgl_private.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#ifdef ESP_PLATFORM
#include "freertos/idf_additions.h"
#endif
#include "mp3dec.h"
#include "os_dirwalk.h"
#include "os_text.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_list.h"
#include "os_nowplaying.h"
#include "os_ui.h"
#include "esp_attr.h"

#define MUSIC_DIR "/sdcard/Music"
#define ROOT_DIR  "/sdcard"
/* A FAT long name, not a guess. 64 truncated a real album folder and
 * left this app browsing a directory that does not exist. */
#define NAME_LEN OS_DIR_NAME_MAX
#define TAG_LEN  64
#define PATHBUF  OS_DIR_PATH_MAX
#define CHUNK    4096
/* 8 KB, matching LILYGO's own reader. 2 KB meant an SD read every couple of
 * frames, and each of those is a chance for the decode task to arrive after
 * the DMA has already run out -- which is the moment a write gets truncated.
 * Reading further ahead costs 6 KB and removes most of those chances. */
#define MP3_IN  8192
#define MP3_PCM 2304   /* MAX_NGRAN*MAX_NCHAN*MAX_NSAMP */

#include "app_music_i18n_M.inc"

static const char *T(int id)
{
    const char *s = M_STR[os_i18n_lang()][id];
    return s ? s : M_STR[OS_LANG_EN][id];
}
static const char *music_name(void)
{
    return T(M_NAME);
}

typedef struct {
    char file[NAME_LEN];
    char title[TAG_LEN];
    char artist[TAG_LEN];
    char album[TAG_LEN];
    bool is_mp3;
    uint32_t id3_skip;   /* bytes of ID3v2 to skip before the first frame */
    uint32_t art_off;    /* file offset of embedded APIC image data (0 = none) */
    uint32_t art_len;
    long file_size;
    time_t mtime;
    uint8_t art_type;   /* APIC picture type; 3 = front cover */
} track_t;

typedef struct {
    char name[NAME_LEN];
    bool isdir;
    int track;          /* index into s_tracks, -1 for folders */
} entry_t;

static char s_dir[PATHBUF] = ROOT_DIR;  /* folder being browsed */
static bool s_fresh_open = true;        /* opening the app, not returning to it */
static entry_t *s_entries;                  /* grown on demand, no ceiling */
static int s_ecount;
static track_t *s_tracks;                   /* audio in the browsed folder */
static int s_count;

/* The player owns a snapshot so browsing away can't move the ground under it.
 * The audio task and the UI both read it, so it is mutex-guarded: the browser
 * reallocs this buffer and we must never free it under a reader. */
static char s_pl_dir[PATHBUF];
static track_t *s_pl;
static int s_pl_count;
static unsigned s_pl_generation;
static SemaphoreHandle_t s_pl_lock;

static void pl_lock(void)
{
    if (s_pl_lock) {
        xSemaphoreTake(s_pl_lock, portMAX_DELAY);
    }
}
static void pl_unlock(void)
{
    if (s_pl_lock) {
        xSemaphoreGive(s_pl_lock);
    }
}

static const char *disp_title(const track_t *t)
{
    return t->title[0] ? t->title : t->file;
}

/* ================= ID3 =================
 * Text frames carry an encoding byte; everything is converted to UTF-8. */

static void put_utf8(char **p, char *end, uint32_t cp)
{
    if (cp < 0x80) {
        if (*p + 1 < end) {
            *(*p)++ = (char)cp;
        }
    } else if (cp < 0x800) {
        if (*p + 2 < end) {
            *(*p)++ = (char)(0xC0 | (cp >> 6));
            *(*p)++ = (char)(0x80 | (cp & 0x3F));
        }
    } else {
        if (*p + 3 < end) {
            *(*p)++ = (char)(0xE0 | (cp >> 12));
            *(*p)++ = (char)(0x80 | ((cp >> 6) & 0x3F));
            *(*p)++ = (char)(0x80 | (cp & 0x3F));
        }
    }
}

static void decode_text(const uint8_t *b, uint32_t n, char *out, size_t cap)
{
    out[0] = '\0';
    if (n < 1 || cap < 2) {
        return;
    }
    uint8_t enc = b[0];
    const uint8_t *d = b + 1;
    uint32_t dn = n - 1;
    char *p = out;
    char *end = out + cap - 1;

    if (enc == 0) {                       /* ISO-8859-1 → UTF-8 */
        for (uint32_t i = 0; i < dn && p < end; i++) {
            if (!d[i]) {
                break;
            }
            put_utf8(&p, end, d[i]);
        }
    } else if (enc == 3) {                /* already UTF-8 */
        for (uint32_t i = 0; i < dn && p < end; i++) {
            if (!d[i]) {
                break;
            }
            *p++ = (char)d[i];
        }
    } else {                              /* 1 = UTF-16+BOM, 2 = UTF-16BE */
        bool le = false;
        uint32_t i = 0;
        if (enc == 1 && dn >= 2) {
            if (d[0] == 0xFF && d[1] == 0xFE) {
                le = true;
                i = 2;
            } else if (d[0] == 0xFE && d[1] == 0xFF) {
                le = false;
                i = 2;
            }
        }
        for (; i + 1 < dn && p < end; i += 2) {
            uint32_t cp = le ? (uint32_t)(d[i] | (d[i + 1] << 8)) : (uint32_t)((d[i] << 8) | d[i + 1]);
            if (!cp) {
                break;
            }
            put_utf8(&p, end, cp);
        }
    }
    *p = '\0';
}

static uint32_t syncsafe(const uint8_t *p)
{
    return ((uint32_t)(p[0] & 0x7F) << 21) | ((uint32_t)(p[1] & 0x7F) << 14) |
           ((uint32_t)(p[2] & 0x7F) << 7) | (uint32_t)(p[3] & 0x7F);
}
static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* Latin-1 field of fixed width, right-trimmed (ID3v1). */
static void v1_field(const uint8_t *src, int len, char *out, size_t cap)
{
    int end = len;
    while (end > 0 && (src[end - 1] == ' ' || src[end - 1] == '\0')) {
        end--;
    }
    char *p = out;
    char *lim = out + cap - 1;
    for (int i = 0; i < end && p < lim; i++) {
        put_utf8(&p, lim, src[i]);
    }
    *p = '\0';
}

/* APIC = attached picture. Layout: encoding, MIME (NUL-term), picture type,
 * description (NUL-term in that encoding), then the image bytes. A MIME of
 * "-->" means the frame holds a URL instead of an image — we skip those. */
static void apic_frame(FILE *f, track_t *t, uint32_t fsize)
{
    long start = ftell(f);
    uint8_t hb[320];
    uint32_t n = fsize < sizeof(hb) ? fsize : (uint32_t)sizeof(hb);
    if (fread(hb, 1, n, f) != n) {
        fseek(f, start + (long)fsize, SEEK_SET);
        return;
    }

    uint32_t i = 0;
    uint8_t enc = hb[i++];

    uint32_t mime0 = i;
    while (i < n && hb[i]) {
        i++;
    }
    bool link = (i - mime0 == 3) && memcmp(&hb[mime0], "-->", 3) == 0;
    if (i >= n) {
        fseek(f, start + (long)fsize, SEEK_SET);
        return;
    }
    i++;                                    /* NUL after MIME */
    if (i >= n) {
        fseek(f, start + (long)fsize, SEEK_SET);
        return;
    }
    uint8_t pic_type = hb[i++];

    if (enc == 1 || enc == 2) {             /* UTF-16 description: 2-byte NUL */
        while (i + 1 < n && (hb[i] || hb[i + 1])) {
            i += 2;
        }
        i += 2;
    } else {
        while (i < n && hb[i]) {
            i++;
        }
        i++;
    }

    if (!link && i < n && fsize > i) {
        /* keep the first picture, but upgrade to the front cover if we see it */
        bool better = (t->art_len == 0) || (pic_type == 3 && t->art_type != 3);
        if (better) {
            t->art_off = (uint32_t)start + i;
            t->art_len = fsize - i;
            t->art_type = pic_type;
        }
    }
    fseek(f, start + (long)fsize, SEEK_SET);
}

/* THE EXTENDED HEADER IS NOT A FRAME. When bit 6 of the flags is set, what
 * follows the header is padding-and-CRC bookkeeping, and reading it as a
 * frame id gives four bytes of nothing -- which ended the loop on the first
 * iteration and left the track untitled. Its own length is the first four
 * bytes, so skipping it needs no version knowledge beyond how that length is
 * encoded. Returns the tag bytes consumed. */
static uint32_t id3_ext_skip(FILE *f, int ver, uint32_t size)
{
    uint8_t eh[4];
    if (fread(eh, 1, 4, f) != 4) {
        return 0;
    }
    const uint32_t ext = (ver >= 4) ? syncsafe(eh) : be32(eh);
    /* v2.4 counts itself in the length; v2.3 does not. */
    uint32_t skip = ext;
    if (ver >= 4) {
        skip = ext > 4 ? ext - 4 : 0;
    }
    if (skip >= size) {
        return 0;
    }
    fseek(f, (long)skip, SEEK_CUR);
    return 4 + skip;
}

/* A title, artist or album frame's text into the track. False on a short read. */
static bool id3_text_frame(FILE *f, char *dst, uint32_t fsize)
{
    uint8_t buf[160];
    uint32_t n = fsize > sizeof(buf) ? (uint32_t)sizeof(buf) : fsize;
    if (fread(buf, 1, n, f) != n) {
        return false;
    }
    if (fsize > n) {
        fseek(f, (long)(fsize - n), SEEK_CUR);
    }
    char txt[TAG_LEN];
    decode_text(buf, n, txt, sizeof(txt));
    strlcpy(dst, txt, TAG_LEN);
    return true;
}

/* One frame of an ID3v2 tag, at *pos. False when the frames end. */
static bool id3_frame(FILE *f, track_t *t, int ver, uint32_t size, uint32_t *pos)
{
    /* THREE FRAME LAYOUTS, NOT ONE.
     *
     * v2.2 is six bytes of header with a three-character id and a
     * three-byte size; v2.3 and v2.4 are ten with four of each, and only
     * v2.4's size is syncsafe. Reading a v2.2 tag with the v2.3 layout
     * walks straight off the end of the first frame. */
    const bool v22 = (ver == 2);
    const uint32_t fhlen = v22 ? 6 : 10;
    uint8_t fh[10];
    if (fread(fh, 1, fhlen, f) != fhlen) {
        return false;
    }
    *pos += fhlen;
    if (fh[0] == 0) {
        return false;    /* padding */
    }

    uint32_t fsize;
    if (v22) {
        fsize = ((uint32_t)fh[3] << 16) | ((uint32_t)fh[4] << 8) | fh[5];
    } else if (ver >= 4) {
        fsize = syncsafe(fh + 4);
    } else {
        fsize = be32(fh + 4);
    }
    if (fsize == 0 || fsize > size - *pos) {
        return false;
    }

    char id[5] = {0};
    memcpy(id, fh, v22 ? 3 : 4);

    char *dst = NULL;
    if (!strcmp(id, v22 ? "TT2" : "TIT2")) {
        dst = t->title;
    } else if (!strcmp(id, v22 ? "TP1" : "TPE1")) {
        dst = t->artist;
    } else if (!strcmp(id, v22 ? "TAL" : "TALB")) {
        dst = t->album;
    }

    /* v2.2's PIC carries a three-byte format code where APIC carries a
     * MIME string, so the same reader cannot serve both. Skipped rather
     * than guessed at: a wrong offset here would hand the decoder
     * arbitrary bytes as an image. The tags are what the list needs;
     * a v2.2 file simply shows no cover. */
    if (!v22 && !strcmp(id, "APIC")) {
        apic_frame(f, t, fsize);
    } else if (dst) {
        if (!id3_text_frame(f, dst, fsize)) {
            return false;
        }
    } else {
        fseek(f, (long)fsize, SEEK_CUR);
    }
    *pos += fsize;
    return true;
}

/* ID3v1 fallback: the last 128 bytes, for whatever v2 did not name. */
static void id3v1_read(FILE *f, track_t *t)
{
    if (fseek(f, -128, SEEK_END) != 0) {
        return;
    }
    uint8_t v1[128];
    if (fread(v1, 1, 128, f) != 128 || memcmp(v1, "TAG", 3) != 0) {
        return;
    }
    if (!t->title[0]) {
        v1_field(v1 + 3, 30, t->title, TAG_LEN);
    }
    if (!t->artist[0]) {
        v1_field(v1 + 33, 30, t->artist, TAG_LEN);
    }
    if (!t->album[0]) {
        v1_field(v1 + 63, 30, t->album, TAG_LEN);
    }
}

static void id3_read(FILE *f, track_t *t)
{
    uint8_t h[10];
    if (fseek(f, 0L, SEEK_SET) != 0) {
        return;
    }
    if (fread(h, 1, 10, f) == 10 && memcmp(h, "ID3", 3) == 0) {
        const int ver = h[3];
        const uint8_t flags = h[5];
        uint32_t size = syncsafe(h + 6);

        /* The footer, when v2.4 says there is one, sits after the tag and the
         * audio does not start until past it. Missing it fed ten bytes of
         * "3DI..." to the decoder as if they were a frame. */
        t->id3_skip = size + 10 + ((ver >= 4 && (flags & 0x10)) ? 10 : 0);

        uint32_t pos = 0;
        if (flags & 0x40) {
            pos = id3_ext_skip(f, ver, size);
        }
        const uint32_t fhlen = ver == 2 ? 6 : 10;
        while (pos + fhlen <= size) {
            if (!id3_frame(f, t, ver, size, &pos)) {
                break;
            }
        }
    }

    if (t->title[0] && t->artist[0]) {
        return;
    }
    id3v1_read(f, t);
}

/* ================= library ================= */

/* TAGS ARE READ ONCE PER FILE, NOT ONCE PER VISIT.
 *
 * Every listing opened every MP3 in the folder and walked its ID3 frames --
 * on entering the folder, on Back into it, and on every return to the app.
 * That is the LVGL task holding the UI lock on a card read: 0.9 s for the
 * eighteen tracks of one album, measured on V1, with the screen
 * frozen for all of it.
 *
 * The files do not change while we look at them, so the answer is kept in
 * PSRAM until reboot, keyed by the path with the size and modification time
 * that the walker's own stat() already found. A tag editor that rewrites the
 * tag inside its padding keeps the size but not the mtime, so the pair is what
 * says "same file". Keys live in their own array so a lookup walks 8-byte
 * hashes, not 400-byte records. */
#define MEMO_MAX 4096                       /* ~2 MB of PSRAM at most */

typedef struct {
    long size;
    time_t mtime;
    track_t t;
} memo_t;

static uint64_t *s_memo_key;
static memo_t *s_memo;
static int s_memo_n, s_memo_cap, s_memo_next;

static uint64_t memo_hash(const char *path)
{
    uint64_t h = 1469598103934665603ULL;    /* FNV-1a */
    for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
        h ^= *p;
        h *= 1099511628211ULL;
    }
    return h;
}

static bool memo_get(const os_dir_entry_t *de, track_t *out)
{
    const uint64_t k = memo_hash(de->path);
    for (int i = 0; i < s_memo_n; i++) {
        if (s_memo_key[i] != k) {
            continue;
        }
        const memo_t *m = &s_memo[i];
        if (m->size != de->size || m->mtime != de->mtime) {
            return false;
        }
        *out = m->t;
        return true;
    }
    return false;
}

static void memo_put(const os_dir_entry_t *de, const track_t *t)
{
    const uint64_t k = memo_hash(de->path);
    int slot = -1;
    for (int i = 0; i < s_memo_n; i++) {
        if (s_memo_key[i] == k) {
            slot = i;
            break;
        }
    }
    if (slot < 0 && s_memo_n < s_memo_cap) {
        slot = s_memo_n++;
    }
    if (slot < 0 && s_memo_cap < MEMO_MAX) {
        const int cap = s_memo_cap ? s_memo_cap * 2 : 256;
        uint64_t *nk = heap_caps_realloc(s_memo_key, (size_t)cap * sizeof *nk, MALLOC_CAP_SPIRAM);
        if (nk) {
            s_memo_key = nk;
        }
        memo_t *nm = nk ? heap_caps_realloc(s_memo, (size_t)cap * sizeof *nm, MALLOC_CAP_SPIRAM) : NULL;
        if (nm) {
            s_memo = nm;
            s_memo_cap = cap;
            slot = s_memo_n++;
        }
    }
    /* Full: overwrite in turn. A library past four thousand tracks re-reads
     * some tags now and then. */
    if (slot < 0 && s_memo_n > 0) {
        slot = s_memo_next;
        s_memo_next = (s_memo_next + 1) % s_memo_n;
    }
    if (slot < 0) {
        return;
    }
    s_memo_key[slot] = k;
    s_memo[slot].size = de->size;
    s_memo[slot].mtime = de->mtime;
    s_memo[slot].t = *t;
}

typedef struct {
    entry_t *entries;
    track_t *tracks;
    int count, capacity, tracks_n, tracks_cap;
    char path[PATHBUF];
    const char *start;
    unsigned epoch;
    bool failed;
} catalog_t;

static SemaphoreHandle_t s_scan_lock, s_scan_wake;
static TaskHandle_t s_scan_task;
static catalog_t *s_scan_result;
static char s_scan_path[PATHBUF];
static unsigned s_scan_epoch, s_scan_error;
static bool s_scan_fresh;

static void catalog_free(catalog_t *c)
{
    if (!c) {
        return;
    }
    free(c->entries);
    free(c->tracks);
    free(c);
}

static void take_entry(const os_dir_entry_t *de, void *user)
{
    catalog_t *c = user;
    xSemaphoreTake(s_scan_lock, portMAX_DELAY);
    bool stale = c->epoch != s_scan_epoch;
    xSemaphoreGive(s_scan_lock);
    if (stale || c->failed) {
        return;
    }
    bool mp3 = os_dirwalk_ext_is(de->name, ".mp3");
    if (!de->isdir && !mp3 && !os_dirwalk_ext_is(de->name, ".wav")) {
        return;
    }
    if (c->count == c->capacity) {
        int cap = c->capacity ? c->capacity * 2 : 64;
        entry_t *p = heap_caps_realloc(c->entries, (size_t)cap * sizeof *p, MALLOC_CAP_SPIRAM);
        if (!p) {
            c->failed = true;
            return;
        }
        c->entries = p;
        c->capacity = cap;
    }
    int ti = -1;
    if (!de->isdir) {
        if (c->tracks_n == c->tracks_cap) {
            int cap = c->tracks_cap ? c->tracks_cap * 2 : 32;
            track_t *p = heap_caps_realloc(c->tracks, (size_t)cap * sizeof *p, MALLOC_CAP_SPIRAM);
            if (!p) {
                c->failed = true;
                return;
            }
            c->tracks = p;
            c->tracks_cap = cap;
        }
        ti = c->tracks_n++;
        track_t *t = &c->tracks[ti];
        if (!memo_get(de, t)) {
            memset(t, 0, sizeof *t);
            strlcpy(t->file, de->name, sizeof t->file);
            t->is_mp3 = mp3;
            t->file_size = de->size;
            t->mtime = de->mtime;
            if (mp3) {
                FILE *f = fopen(de->path, "rb");
                if (f) {
                    id3_read(f, t);
                    fclose(f);
                }
            }
            memo_put(de, t);
        }
    }
    entry_t *e = &c->entries[c->count++];
    strlcpy(e->name, de->name, sizeof e->name);
    e->isdir = de->isdir;
    e->track = ti;
}

/* One owner does all directory/stat/tag I/O. Only complete snapshots cross
 * into LVGL; closing or changing folders invalidates an outstanding epoch. */
static void catalog_worker(void *arg)
{
    (void)arg;
    unsigned processed_epoch = 0;
    for (;;) {
        xSemaphoreTake(s_scan_wake, portMAX_DELAY);
        catalog_t *c = calloc(1, sizeof *c);
        if (!c) {
            xSemaphoreTake(s_scan_lock, portMAX_DELAY);
            s_scan_error = s_scan_epoch;
            xSemaphoreGive(s_scan_lock);
            continue;
        }
        xSemaphoreTake(s_scan_lock, portMAX_DELAY);
        c->epoch = s_scan_epoch;
        /* A request can arrive between taking the wake and copying the job.
         * Do not publish that same snapshot again from its remaining wake:
         * a duplicate completion would reset a viewport already being used. */
        if (c->epoch == processed_epoch) {
            xSemaphoreGive(s_scan_lock);
            catalog_free(c);
            continue;
        }
        processed_epoch = c->epoch;
        strlcpy(c->path, s_scan_path, sizeof c->path);
        bool fresh = s_scan_fresh;
        xSemaphoreGive(s_scan_lock);
        if (fresh) {
            struct stat st;
            c->start = stat(MUSIC_DIR, &st) == 0 && S_ISDIR(st.st_mode) ? MUSIC_DIR : ROOT_DIR;
            strlcpy(c->path, c->start, sizeof c->path);
        }
        /* The card and nothing else: this task's stack is in PSRAM, where a
         * read of /store (littlefs on the flash) would trip ESP-IDF's assert. */
        const bool on_card = !strncmp(c->path, ROOT_DIR, sizeof ROOT_DIR - 1) &&
                             (c->path[sizeof ROOT_DIR - 1] == '\0' || c->path[sizeof ROOT_DIR - 1] == '/');
        if (!on_card || !board_sd_mounted() || os_dirwalk(c->path, take_entry, c) < 0) {
            c->failed = true;
        }
        xSemaphoreTake(s_scan_lock, portMAX_DELAY);
        if (c->epoch == s_scan_epoch) {
            catalog_free(s_scan_result);
            s_scan_result = c;
            c = NULL;
        }
        xSemaphoreGive(s_scan_lock);
        catalog_free(c);
    }
}

static void scan_dir(void)
{
    xSemaphoreTake(s_scan_lock, portMAX_DELAY);
    ++s_scan_epoch;
    strlcpy(s_scan_path, s_dir, sizeof s_scan_path);
    s_scan_fresh = s_fresh_open;
    catalog_free(s_scan_result);
    s_scan_result = NULL;
    xSemaphoreGive(s_scan_lock);
    xSemaphoreGive(s_scan_wake);
}

/* ================= WAV ================= */

typedef struct {
    uint32_t sample_rate;
    uint16_t channels;
    uint16_t bits;
    uint32_t data_len;
    long data_off;   /* where the samples start, so a seek can be absolute */
} wav_t;

static uint32_t rd32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static bool wav_open(const char *path, FILE **f, wav_t *w)
{
    *f = fopen(path, "rb");
    if (!*f) {
        return false;
    }

    uint8_t hdr[12];
    if (fread(hdr, 1, 12, *f) != 12 || memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
        fclose(*f);
        *f = NULL;
        return false;
    }

    bool have_fmt = false;
    uint8_t ch[8];
    while (fread(ch, 1, 8, *f) == 8) {
        uint32_t sz = rd32(ch + 4);
        if (memcmp(ch, "fmt ", 4) == 0) {
            uint8_t fmt[16];
            if (sz < 16 || fread(fmt, 1, 16, *f) != 16) {
                break;
            }
            w->channels = rd16(fmt + 2);
            w->sample_rate = rd32(fmt + 4);
            w->bits = rd16(fmt + 14);
            if (sz > 16) {
                fseek(*f, (long)(sz - 16), SEEK_CUR);
            }
            have_fmt = true;
        } else if (memcmp(ch, "data", 4) == 0) {
            w->data_len = sz;
            w->data_off = ftell(*f);   /* not a fixed 44: chunks before it vary */
            if (!have_fmt || w->bits != 16 || w->channels < 1 || w->channels > 2) {
                break;
            }
            return true;
        } else {
            fseek(*f, (long)((sz + 1) & ~1u), SEEK_CUR);
        }
    }
    fclose(*f);
    *f = NULL;
    return false;
}

/* ================= player ================= */

typedef enum {
    PL_STOPPED,
    PL_PLAYING,
    PL_PAUSED
} play_state_t;
typedef enum {
    REP_OFF,
    REP_ALL,
    REP_ONE
} repeat_t;

/* The order tracks are played in, which is NOT the order they sit in on the
 * card once shuffle is on. s_order[position] is an index into s_pl, and
 * s_index is a POSITION in that array rather than a track -- so every rule
 * about what comes next, what is disabled and what the queue shows is one
 * question about position, asked once. */
static int *s_order;
static int s_order_n;
static bool s_shuffle;
static repeat_t s_repeat = REP_OFF;

/* Seconds the user asked for, or -1. The decoders own their file handles, so
 * the UI cannot move them itself; it leaves the request here and the playback
 * task acts on it between frames. */
static volatile int s_seek_req = -1;

static volatile play_state_t s_state;
static volatile int s_index;
static volatile bool s_stop_req;
static volatile bool s_changed;
static volatile uint32_t s_pos_sec, s_dur_sec;
static TaskHandle_t s_task;
/* Set by play_task on its way out, cleared by whoever starts the next one.
 * Never cleared by the task itself -- that is the race it exists to close. */
static volatile bool s_task_done;

EXT_RAM_BSS_ATTR static uint8_t s_buf[CHUNK];
EXT_RAM_BSS_ATTR static uint8_t s_stereo[CHUNK * 2];
EXT_RAM_BSS_ATTR static uint8_t s_mp3in[MP3_IN];
EXT_RAM_BSS_ATTR static short s_pcm[MP3_PCM];

/* Write `samples` 16-bit samples, upmixing mono to the codec's stereo channel. */
/* DECODE AHEAD, AND LET A SMALL TASK POUR IT OUT.
 *
 * The decoder keeps ahead of the music comfortably -- 73% of real time, worst
 * frame 35 ms against a 24 ms budget -- and the I2S ring holds 80 ms, so
 * decode jitter alone is covered. What is not covered is the card: one fread
 * in a track took 286727 us. A 287 ms stall cannot be absorbed by any DMA
 * ring worth the internal memory it would cost (240 ms of it is 46 KB), and
 * it comes out as a hole in the sound.
 *
 * So the decoder writes into a ring in PSRAM instead of into the hardware,
 * and a writer task drains that ring to I2S. The writer blocks on the codec,
 * which is what paces everything; the decoder runs as far ahead as the ring
 * allows and a card that stalls for a third of a second costs nothing that
 * can be heard. 256 KB is about 1.4 seconds at 48 kHz stereo -- five times
 * the worst stall measured.
 *
 * Single producer, single consumer, so head and tail need no lock: each is
 * written by one task and read by the other. */
#define PCM_RING_BYTES (256 * 1024)

static uint8_t *s_ring;
static volatile size_t s_ring_head;      /* decoder writes here */
static volatile size_t s_ring_tail;      /* writer reads here */
static volatile bool s_ring_stop;
static volatile bool s_writer_parked;  /* not inside a write; see writer_task */
static TaskHandle_t s_writer;

static size_t ring_used(void)
{
    const size_t h = s_ring_head;
    const size_t t = s_ring_tail;
    return h >= t ? h - t : PCM_RING_BYTES - t + h;
}

/* Returns what it took. Short only when the ring is full and nobody will drain
 * it -- paused (the writer has parked), or asked to stop -- so the caller can
 * deal with the pause instead of waiting here for ever. */
static size_t ring_put(const uint8_t *p, size_t n)
{
    const size_t asked = n;
    /* NO RING, STILL AUDIO. If the PSRAM allocation failed there is nothing to
     * buffer into, and the answer is the one this had before the ring existed:
     * write straight to the codec. It stutters when the card stalls -- which is
     * exactly what the ring was added to absorb -- and that is a great deal
     * better than not playing, and better still than dereferencing null. */
    if (!s_ring) {
        while (n && !s_ring_stop) {
            const size_t wrote = board_audio_play_write(p, n);
            if (wrote == 0) {
                vTaskDelay(pdMS_TO_TICKS(2));
                continue;
            }
            p += wrote;
            n -= wrote;
        }
        return asked - n;
    }

    while (n && !s_ring_stop) {
        const size_t free_bytes = PCM_RING_BYTES - 1 - ring_used();
        if (free_bytes == 0) {
            if (s_state != PL_PLAYING || s_stop_req || s_changed) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        size_t chunk = n < free_bytes ? n : free_bytes;
        const size_t to_end = PCM_RING_BYTES - s_ring_head;
        if (chunk > to_end) {
            chunk = to_end;
        }
        memcpy(s_ring + s_ring_head, p, chunk);
        s_ring_head = (s_ring_head + chunk) % PCM_RING_BYTES;
        p += chunk;
        n -= chunk;
    }
    return asked - n;
}

static void writer_task(void *arg)
{
    (void)arg;
    while (!s_ring_stop) {
        /* ONLY WHILE PLAYING. A pause closes the codec (pause_gate) and a stop
         * hands it to whoever asked -- an alarm, usually. This kept draining the
         * ring into the closed channel regardless: measured on V1,
         * every write then failed after ~1 s, for as long as the pause lasted,
         * and the first write after an alarm had retuned the codec put stale
         * 44.1 kHz music into its tone. What is in the ring stays there for the
         * resume. Cleared BEFORE the look, so pause_gate never reads a stale
         * "parked" while a write is about to start. And only once the codec is
         * open: a resume flips the state before pause_gate has reopened it, and
         * a write landing in that window blocked for 0.7 s inside the retune. */
        s_writer_parked = false;
        if (s_state != PL_PLAYING || !board_audio_play_open()) {
            s_writer_parked = true;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        const size_t used = ring_used();
        if (used == 0) {
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }
        size_t chunk = used;
        const size_t to_end = PCM_RING_BYTES - s_ring_tail;
        if (chunk > to_end) {
            chunk = to_end;
        }
        if (chunk > 4096) {
            chunk = 4096;          /* their kSpeakerPlaybackChunkBytes */
        }
        const size_t wrote = board_audio_play_write(s_ring + s_ring_tail, chunk);
        if (wrote == 0) {
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }
        s_ring_tail = (s_ring_tail + wrote) % PCM_RING_BYTES;
    }
    s_writer = NULL;
    vTaskDelete(NULL);
}

/* The ring belongs to playback, not to one decoder.
 *
 * Allocated and torn down inside play_mp3_file(), it would leave a WAV pushing
 * samples into a ring nobody had made: memcpy through a null pointer, and the
 * first .wav played after boot takes the device with it. The writer has to be
 * running too, or the track fills the buffer and goes silent. */
static void ring_start(void)
{
    /* PSRAM, because a quarter of a megabyte of internal memory would be
     * absurd for a buffer nothing but memcpy touches. */
    if (!s_ring) {
        s_ring = heap_caps_malloc(PCM_RING_BYTES, MALLOC_CAP_SPIRAM);
    }
    s_ring_head = s_ring_tail = 0;
    s_ring_stop = false;
    if (s_ring && !s_writer) {
        xTaskCreatePinnedToCore(
            writer_task, "musicw", 3072, NULL, OS_AUDIO_TASK_PRIO, &s_writer, OS_AUDIO_TASK_CORE);
    }
}

static void ring_finish(void)
{
    s_ring_stop = true;
    for (int i = 0; i < 100 && s_writer; i++) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

static bool pause_gate(uint32_t rate, bool *open);

/* `rate` and `open` are the decoder's own, for the one case ring_put() hands
 * back: a full ring under a pause. The decoder is nearly always waiting here
 * (it runs ahead of real time), so this is where a pause is noticed -- the
 * codec closes, and what did not fit goes in after the resume, not lost. */
static void write_pcm(const short *pcm, int samples, int channels, uint32_t rate, bool *open)
{
    const void *src = pcm;
    size_t want = (size_t)samples * 2;
    if (channels == 1) {
        short *out = (short *)s_stereo;
        for (int i = 0; i < samples; i++) {
            out[2 * i] = pcm[i];
            out[2 * i + 1] = pcm[i];
        }
        src = s_stereo;
        want = (size_t)samples * 4;
    }
    const uint8_t *p = (const uint8_t *)src;
    while (want && !s_ring_stop && !s_stop_req && !s_changed) {
        const size_t put = ring_put(p, want);
        p += put;
        want -= put;
        if (want) {
            while (pause_gate(rate, open) && !s_stop_req && !s_changed) {
            }
        }
    }
}

/* What is actually being decoded, for the line under the title.
 *
 * Written by the playback task and read by the LVGL timer, so it is a fixed
 * buffer with no pointer handed across: a torn string is a cosmetic glitch for
 * half a second, a dangling one is a crash. Empty until a decoder has seen a
 * frame -- better a missing line than a guess from the file extension. */
static char s_fmt[48];

static void set_fmt(const char *codec, uint32_t rate, uint32_t kbps, uint32_t bits)
{
    char r[16];
    /* 44100 -> "44,1 kHz", 16000 -> "16 kHz". The comma is the decimal mark in
     * every language this ships in. */
    if (rate % 1000 == 0) {
        snprintf(r, sizeof r, "%u kHz", (unsigned)(rate / 1000));
    } else {
        snprintf(r, sizeof r, "%u,%u kHz", (unsigned)(rate / 1000), (unsigned)((rate % 1000) / 100));
    }

    if (kbps) {
        snprintf(s_fmt, sizeof s_fmt, "%s  ·  %u kbps  ·  %s", codec, (unsigned)kbps, r);
    } else if (bits) {
        snprintf(s_fmt, sizeof s_fmt, "%s  ·  %u bits  ·  %s", codec, (unsigned)bits, r);
    } else {
        snprintf(s_fmt, sizeof s_fmt, "%s  ·  %s", codec, r);
    }
}

/* Pause hands the codec back.
 *
 * Only stopping the writes would leave the I2S channel open on a track nobody
 * is listening to -- and that channel is shared, so a paused song would keep
 * the Recorder from recording. Closing the device and reopening it on resume
 * is what makes "paused" mean the hardware is free -- which matters beyond the
 * Recorder: os_audio asks board_audio_play_open() before it plays a
 * notification tone, so a paused player is a player that lets the device beep
 * and a playing one is not. */
static bool pause_gate(uint32_t rate, bool *open)
{
    if (s_state != PL_PAUSED) {
        if (!*open) {
            board_audio_play_start(rate);
            *open = true;
        }
        return false;
    }
    if (*open) {
        /* Not under a write that is still in flight: the writer parks within
         * one 4 KB chunk (~25 ms) of seeing the pause. Bounded all the same. */
        for (int i = 0; i < 50 && s_writer && !s_writer_parked; i++) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        board_audio_play_stop();
        *open = false;
    }
    vTaskDelay(pdMS_TO_TICKS(60));
    return true;
}

static void play_wav_file(const char *path)
{
    FILE *f = NULL;
    wav_t w = {0};
    if (!wav_open(path, &f, &w)) {
        return;
    }

    uint32_t bps = w.sample_rate * w.channels * 2;
    s_dur_sec = bps ? w.data_len / bps : 0;
    s_pos_sec = 0;
    set_fmt("WAV", w.sample_rate, 0, 16);
    ring_start();
    bool open = false;

    uint32_t done = 0;
    while (!s_stop_req && !s_changed) {
        if (pause_gate(w.sample_rate, &open)) {
            continue;
        }

        /* PCM is a flat array of samples, so a second IS a byte offset and the
         * seek lands exactly where it says. */
        int want = s_seek_req;
        if (want >= 0) {
            s_seek_req = -1;
            uint32_t at = (uint32_t)want * bps;
            if (at > w.data_len) {
                at = w.data_len;
            }
            if (fseek(f, (long)(w.data_off + at), SEEK_SET) == 0) {
                done = at;
                s_pos_sec = bps ? done / bps : 0;
            }
        }
        size_t n = fread(s_buf, 1, sizeof(s_buf), f);
        if (n == 0) {
            break;
        }
        write_pcm((const short *)s_buf, (int)(n / 2), w.channels, w.sample_rate, &open);
        done += n;
        if (bps) {
            s_pos_sec = done / bps;
        }
    }
    fclose(f);
    ring_finish();
    /* Only if this track still holds the codec. Stopped while paused, it is
     * already closed -- and by now an alarm may own it, and closing it would
     * cut the ringing tone. */
    if (open) {
        board_audio_play_stop();
    }
}

/* Takes the pending seek: the byte offset for that second at the first
 * frame's bitrate. True when the file moved there (`consumed` is the new
 * offset); the read buffer is then stale. */
static bool mp3_seek(
    FILE *f, uint32_t id3_skip, uint32_t audio_bytes, uint32_t bitrate, int want, uint32_t *consumed)
{
    s_seek_req = -1;
    uint32_t at = (uint32_t)(((uint64_t)want * bitrate) / 8);
    if (at > audio_bytes) {
        at = audio_bytes;
    }
    if (fseek(f, (long)id3_skip + (long)at, SEEK_SET) != 0) {
        return false;
    }
    *consumed = at;
    s_pos_sec = (uint32_t)want;
    return true;
}

/* The first decoded frame opens the codec and fixes the format shown. */
static void mp3_first_frame(const MP3FrameInfo *fi, uint32_t audio_bytes, uint32_t *rate, uint32_t *bitrate)
{
    *rate = (uint32_t)fi->samprate;
    board_audio_play_start(*rate);
    ring_start();
    *bitrate = (uint32_t)fi->bitrate;
    /* The FIRST frame's bitrate. On a VBR file the later ones differ,
     * and a number that flickers while you look at it is worse than one
     * that is right about how the file starts. */
    set_fmt("MP3", (uint32_t)fi->samprate, *bitrate / 1000, 0);
    s_dur_sec = *bitrate ? (uint32_t)(((uint64_t)audio_bytes * 8) / *bitrate) : 0;
}

static void play_mp3_file(const char *path, uint32_t id3_skip)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return;
    }
    HMP3Decoder dec = MP3InitDecoder();
    if (!dec) {
        fclose(f);
        return;
    }

    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, (long)id3_skip, SEEK_SET);
    uint32_t audio_bytes = (fsize > (long)id3_skip) ? (uint32_t)(fsize - id3_skip) : 0;

    uint8_t *rp = s_mp3in;
    int left = 0;
    bool started = false;
    uint32_t bitrate = 0;
    uint32_t consumed = 0;
    uint32_t rate = 0;
    s_pos_sec = 0;
    s_dur_sec = 0;

    while (!s_stop_req && !s_changed) {
        /* Rate is only known after the first frame, so the gate cannot reopen
         * the device until then -- which is fine: `started` is false until the
         * same moment, and nothing has been written yet either. */
        if (started && pause_gate((uint32_t)rate, &started)) {
            continue;
        }
        if (!started && s_state == PL_PAUSED) {
            vTaskDelay(pdMS_TO_TICKS(60));
            continue;
        }

        /* Seek by byte offset, which needs the bitrate -- so nothing can be
         * asked for until the first frame has been decoded.
         *
         * Exact on a constant-bitrate file. On a variable one it is an
         * estimate, and the clock will disagree with the music by however much
         * the file's average differs from its first frame. That is the honest
         * cost of not building a seek table, which would mean reading the whole
         * file before playing a note of it. MP3FindSyncWord below re-aligns to
         * a frame boundary either way, so the landing is always clean audio. */
        const int want = s_seek_req;
        if (want >= 0 && started && bitrate && mp3_seek(f, id3_skip, audio_bytes, bitrate, want, &consumed)) {
            left = 0;
            rp = s_mp3in;
        }

        if (left < MP3_IN / 2) {                    /* top the buffer up */
            memmove(s_mp3in, rp, (size_t)left);
            rp = s_mp3in;
            size_t got = fread(s_mp3in + left, 1, (size_t)(MP3_IN - left), f);
            left += (int)got;
            if (got == 0 && left == 0) {
                break;       /* end of file */
            }
        }

        int off = MP3FindSyncWord(rp, left);
        if (off < 0) {
            consumed += (uint32_t)left;
            left = 0;
            rp = s_mp3in;
            continue;
        }
        rp += off;
        left -= off;
        consumed += (uint32_t)off;

        int before = left;
        int err = MP3Decode(dec, &rp, &left, s_pcm, 0);
        consumed += (uint32_t)(before - left);

        if (err) {
            if (err == ERR_MP3_INDATA_UNDERFLOW || err == ERR_MP3_MAINDATA_UNDERFLOW) {
                continue;
            }
            if (left > 0) {
                rp++;
                left--;
            }         /* corrupt frame: resync */
            continue;
        }

        MP3FrameInfo fi;
        MP3GetLastFrameInfo(dec, &fi);
        if (!started) {
            mp3_first_frame(&fi, audio_bytes, &rate, &bitrate);
            started = true;
        }
        write_pcm(s_pcm, fi.outputSamps, fi.nChans, rate, &started);
        if (bitrate) {
            s_pos_sec = (uint32_t)(((uint64_t)consumed * 8) / bitrate);
        }
    }

    MP3FreeDecoder(dec);
    fclose(f);

    /* Let what is already decoded finish playing before the codec goes down,
     * or the end of every track is clipped by up to a ring's worth. Bounded,
     * because a writer that has stopped making progress must not hold the
     * track open for ever. Not on a stop: that asked for silence, and the one
     * who usually asks -- an alarm -- is waiting for the codec meanwhile
     * (the writer has parked anyway, so the ring would not drain). Nor with
     * the codec closed by a pause: there is nothing to drain it into. */
    for (int i = 0; i < 400 && ring_used() > 0 && !s_stop_req && started; i++) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    ring_finish();

    if (started) {
        board_audio_play_stop();
    }
}

/* The track at a position in the play order, or -1. */
static int track_at(int pos)
{
    if (!s_order || pos < 0 || pos >= s_order_n) {
        return -1;
    }
    int t = s_order[pos];
    return (t >= 0 && t < s_pl_count) ? t : -1;
}

static int cur_track(void)
{
    return track_at(s_index);
}

/* Rebuild the play order. Straight through when shuffle is off; a shuffled
 * deck when it is on, with whatever is playing moved to the position it is
 * already at -- turning shuffle on should change what comes NEXT, not
 * interrupt what you are listening to. */
static void rebuild_order(int keep_track)
{
    int *n = realloc(s_order, (size_t)(s_pl_count > 0 ? s_pl_count : 1) * sizeof(int));
    if (!n) {
        return;
    }
    s_order = n;
    s_order_n = s_pl_count;
    for (int i = 0; i < s_order_n; i++) {
        s_order[i] = i;
    }

    if (s_shuffle && s_order_n > 1) {
        for (int i = s_order_n - 1; i > 0; i--) {   /* Fisher-Yates */
            /* rand() is plenty: this decides a listening order, not a key. It
             * is also what the Calculator's Rand key already uses, so there is
             * one source of randomness in the tree rather than two. */
            int j = rand() % (i + 1);
            int t = s_order[i];
            s_order[i] = s_order[j];
            s_order[j] = t;
        }
    }
    if (keep_track >= 0) {
        for (int i = 0; i < s_order_n; i++) {
            if (s_order[i] != keep_track) {
                continue;
            }
            int at = (s_index >= 0 && s_index < s_order_n) ? s_index : 0;
            int t = s_order[at];
            s_order[at] = s_order[i];
            s_order[i] = t;
            s_index = at;
            break;
        }
    }
}

/* Is there anywhere to step from here? With repeat off the ends are ends, and
 * the buttons that would walk past them are switched off rather than left to
 * be pressed for nothing. Repeating one track does not pin you to it: you can
 * still step out either way. */
static bool can_step(int dir)
{
    if (s_order_n <= 0) {
        return false;
    }
    if (s_repeat == REP_ALL) {
        return s_order_n > 1;
    }
    int to = s_index + dir;
    return to >= 0 && to < s_order_n;
}

/* THE TRACK CAN CHANGE WITH NOBODY WATCHING.
 *
 * publish_np() was called from every transition a person starts, and from none
 * that the player makes on its own: when a track ended, play_task advanced the
 * index and said nothing. It cannot say anything -- it is not the LVGL task and
 * os_nowplaying draws. So the shade, the control centre and the lock screen
 * kept naming the previous song until something was tapped, which is most
 * visible coming back from sleep because that is when the change is least
 * likely to have been seen.
 *
 * The task raises a flag; a timer that lives as long as playback, rather than
 * as long as the now-playing view, lowers it on the right thread. */
static volatile bool s_np_dirty;
static lv_timer_t *s_np_timer;
static void publish_np(void);

static void np_tick(lv_timer_t *t)
{
    (void)t;
    if (s_np_dirty) {
        s_np_dirty = false;
        publish_np();
    }
    int pending = s_seek_req;
    os_nowplaying_set_progress(pending >= 0 ? (uint32_t)pending : s_pos_sec, s_dur_sec);
}

static void play_task(void *arg)
{
    (void)arg;
    while (!s_stop_req) {
        pl_lock();
        int ti = cur_track();
        if (ti < 0) {
            pl_unlock();
            break;
        }
        track_t t = s_pl[ti];                   /* copy: the browser may realloc */
        char path[PATHBUF * 2];
        snprintf(path, sizeof(path), "%s/%s", s_pl_dir, t.file);
        pl_unlock();

        if (t.is_mp3) {
            play_mp3_file(path, t.id3_skip);
        } else {
            play_wav_file(path);
        }

        if (s_stop_req) {
            break;
        }
        if (s_changed) {
            s_changed = false;
            continue;
        }
        if (s_repeat == REP_ONE) {
            continue;          /* same position again */
        }
        /* UNDER THE LOCK, because this is a read-modify-write and the UI can
         * assign s_index at any moment. `volatile` stops the compiler caching
         * it and does nothing at all about two writers: a track ending at the
         * same instant somebody taps another one could step from the value
         * they had just set, landing on neither. The lock already guards the
         * queue this walks through; the position belongs with it.
         *
         * s_order_n, not s_count: browsing to another folder while a track
         * plays changes what is on screen, never what is in the queue. */
        pl_lock();
        if (s_index + 1 < s_order_n) {
            s_index++;
        } else if (s_repeat == REP_ALL) {
            s_index = 0;
        } else {
            pl_unlock();
            break;
        }
        pl_unlock();
        s_np_dirty = true;
    }
    s_state = PL_STOPPED;
    s_pos_sec = 0;
    s_stop_req = false;
    s_np_dirty = true;      /* the queue ran out; the bar must stop naming it */
    /* THE TASK MUST NOT DECLARE ITSELF GONE, because it is still running when
     * it says so.
     *
     * This cleared s_task and THEN called vTaskDelete(NULL). Between those two
     * lines the task is alive and still owns the codec -- and a tap on another
     * track in that window found s_task == NULL, took the "no player running"
     * branch, and started a SECOND decode task. Two of them interleaving PCM
     * into one I2S channel is garbled audio, occasionally, and only ever when
     * somebody touched the screen at the wrong moment. Which is exactly how
     * the distortion was described.
     *
     * So the handle is left set and the exit is announced separately. The UI
     * side clears the handle when it sees the announcement, by which time this
     * task is really gone. */
    s_task_done = true;
    vTaskDelete(NULL);
}

/* Copy the browsed folder into the playlist, then play `index` from it. */
static void player_adopt_folder(void)
{
    pl_lock();
    track_t *n =
        heap_caps_realloc(s_pl, (size_t)(s_count > 0 ? s_count : 1) * sizeof(track_t), MALLOC_CAP_SPIRAM);
    if (n) {
        s_pl = n;
        for (int i = 0; i < s_count; i++) {
            s_pl[i] = s_tracks[i];
        }
        s_pl_count = s_count;
        ++s_pl_generation;
        strlcpy(s_pl_dir, s_dir, sizeof(s_pl_dir));
        s_index = 0;
        rebuild_order(-1);
    }
    pl_unlock();
}

static void np_seek_cb(uint32_t elapsed)
{
    if (!s_task || s_task_done || s_state == PL_STOPPED || !s_dur_sec) {
        return;
    }
    s_seek_req = (int)(elapsed > s_dur_sec ? s_dur_sec : elapsed);
}

/* Play the track at a POSITION in the order. */
static void player_start_pos(int pos)
{
    if (pos < 0 || pos >= s_order_n) {
        return;
    }
    s_index = pos;
    s_seek_req = -1;
    os_nowplaying_set_seek(np_seek_cb);
    /* A task that has announced its exit is not a task that can take work. It
     * may still be executing its last instructions, so its handle is dropped
     * here -- on the UI side, after the announcement -- and a fresh one is
     * started below. Reaping it here rather than in the task is the whole
     * point: see the note at the end of play_task(). */
    if (s_task != NULL && s_task_done) {
        s_task = NULL;
    }

    if (!s_np_timer) {
        s_np_timer = lv_timer_create(np_tick, 250, NULL);
    }
    if (s_task != NULL) {
        s_changed = true;
        s_state = PL_PLAYING;
        publish_np();
        return;
    }
    s_task_done = false;
    s_stop_req = false;
    s_changed = false;
    s_state = PL_PLAYING;
    /* Decode and drain the PCM ring on LVGL's core, above the UI priority.
     * Both tasks block while waiting for data or the codec, leaving time for
     * drawing without letting a screen frame interrupt the audio stream. */
    xTaskCreatePinnedToCore(play_task, "music", 8192, NULL, OS_AUDIO_TASK_PRIO, &s_task, OS_AUDIO_TASK_CORE);
    publish_np();
}

/* Play a track by its place in the folder, which is what a library row knows.
 * With shuffle on, that track sits somewhere in the deck and this finds it
 * rather than reshuffling around it. */
static void player_start(int track)
{
    for (int i = 0; i < s_order_n; i++) {
        if (s_order[i] == track) {
            player_start_pos(i);
            return;
        }
    }
}

#include "music_ui.inc"
#include "music_open.inc"
