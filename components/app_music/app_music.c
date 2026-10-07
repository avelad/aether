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
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mp3dec.h"
#include "os_dirwalk.h"
#include "os_text.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_list.h"
#include "os_nowplaying.h"
#include "os_ui.h"
#include "esp_attr.h"

#define MUSIC_DIR   "/sdcard/Music"
#define ROOT_DIR    "/sdcard"
/* A FAT long name, not a guess. 64 truncated a real album folder and
 * left this app browsing a directory that does not exist. */
#define NAME_LEN    OS_DIR_NAME_MAX
/* TAG is the log tag; TAG_LEN below is an ID3 tag field, unrelated. */
static const char *TAG = "app_music";

#define TAG_LEN     64
#define PATHBUF     256
#define CHUNK       4096
/* 8 KB, matching LILYGO's own reader. 2 KB meant an SD read every couple of
 * frames, and each of those is a chance for the decode task to arrive after
 * the DMA has already run out -- which is the moment a write gets truncated.
 * Reading further ahead costs 6 KB and removes most of those chances. */
#define MP3_IN      8192
#define MP3_PCM     2304   /* MAX_NGRAN*MAX_NCHAN*MAX_NSAMP */

#include "app_music_i18n_M.inc"


static const char *T(int id)
{
    const char *s = M_STR[os_i18n_lang()][id];
    return s ? s : M_STR[OS_LANG_EN][id];
}
static const char *music_name(void) { return T(M_NAME); }

typedef struct {
    char     file[NAME_LEN];
    char     title[TAG_LEN];
    char     artist[TAG_LEN];
    char     album[TAG_LEN];
    bool     is_mp3;
    uint32_t id3_skip;   /* bytes of ID3v2 to skip before the first frame */
    uint32_t art_off;    /* file offset of embedded APIC image data (0 = none) */
    uint32_t art_len;
    uint8_t  art_type;   /* APIC picture type; 3 = front cover */
} track_t;

typedef struct {
    char name[NAME_LEN];
    bool isdir;
    int  track;          /* index into s_tracks, -1 for folders */
} entry_t;

static char     s_dir[PATHBUF] = ROOT_DIR;  /* folder being browsed */
static const char *s_start_dir = ROOT_DIR;  /* Back exits at the opening folder */
static bool     s_fresh_open = true;        /* opening the app, not returning to it */
static entry_t *s_entries;                  /* grown on demand, no ceiling */
static int      s_ecount, s_ecap;
static track_t *s_tracks;                   /* audio in the browsed folder */
static int      s_count, s_tcap;

/* The player owns a snapshot so browsing away can't move the ground under it.
 * The audio task and the UI both read it, so it is mutex-guarded: the browser
 * reallocs this buffer and we must never free it under a reader. */
static char             s_pl_dir[PATHBUF];
static track_t         *s_pl;
static int              s_pl_count;
static SemaphoreHandle_t s_pl_lock;

static void pl_lock(void)   { if (s_pl_lock) xSemaphoreTake(s_pl_lock, portMAX_DELAY); }
static void pl_unlock(void) { if (s_pl_lock) xSemaphoreGive(s_pl_lock); }

static entry_t *entry_push(void)
{
    if (s_ecount == s_ecap) {
        int cap = s_ecap ? s_ecap * 2 : 64;
        entry_t *n = realloc(s_entries, (size_t)cap * sizeof(entry_t));
        if (!n) return NULL;
        s_entries = n;
        s_ecap = cap;
    }
    return &s_entries[s_ecount++];
}

static track_t *track_push(void)
{
    if (s_count == s_tcap) {
        int cap = s_tcap ? s_tcap * 2 : 32;
        track_t *n = realloc(s_tracks, (size_t)cap * sizeof(track_t));
        if (!n) return NULL;
        s_tracks = n;
        s_tcap = cap;
    }
    return &s_tracks[s_count++];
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
        if (*p + 1 < end) *(*p)++ = (char)cp;
    } else if (cp < 0x800) {
        if (*p + 2 < end) { *(*p)++ = (char)(0xC0 | (cp >> 6));
                            *(*p)++ = (char)(0x80 | (cp & 0x3F)); }
    } else {
        if (*p + 3 < end) { *(*p)++ = (char)(0xE0 | (cp >> 12));
                            *(*p)++ = (char)(0x80 | ((cp >> 6) & 0x3F));
                            *(*p)++ = (char)(0x80 | (cp & 0x3F)); }
    }
}

static void decode_text(const uint8_t *b, uint32_t n, char *out, size_t cap)
{
    out[0] = '\0';
    if (n < 1 || cap < 2) return;
    uint8_t enc = b[0];
    const uint8_t *d = b + 1;
    uint32_t dn = n - 1;
    char *p = out, *end = out + cap - 1;

    if (enc == 0) {                       /* ISO-8859-1 → UTF-8 */
        for (uint32_t i = 0; i < dn && p < end; i++) {
            if (!d[i]) break;
            put_utf8(&p, end, d[i]);
        }
    } else if (enc == 3) {                /* already UTF-8 */
        for (uint32_t i = 0; i < dn && p < end; i++) {
            if (!d[i]) break;
            *p++ = (char)d[i];
        }
    } else {                              /* 1 = UTF-16+BOM, 2 = UTF-16BE */
        bool le = false;
        uint32_t i = 0;
        if (enc == 1 && dn >= 2) {
            if (d[0] == 0xFF && d[1] == 0xFE) { le = true;  i = 2; }
            else if (d[0] == 0xFE && d[1] == 0xFF) { le = false; i = 2; }
        }
        for (; i + 1 < dn && p < end; i += 2) {
            uint32_t cp = le ? (uint32_t)(d[i] | (d[i + 1] << 8))
                             : (uint32_t)((d[i] << 8) | d[i + 1]);
            if (!cp) break;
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
    while (end > 0 && (src[end - 1] == ' ' || src[end - 1] == '\0')) end--;
    char *p = out, *lim = out + cap - 1;
    for (int i = 0; i < end && p < lim; i++) put_utf8(&p, lim, src[i]);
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
    if (fread(hb, 1, n, f) != n) { fseek(f, start + (long)fsize, SEEK_SET); return; }

    uint32_t i = 0;
    uint8_t enc = hb[i++];

    uint32_t mime0 = i;
    while (i < n && hb[i]) i++;
    bool link = (i - mime0 == 3) && memcmp(&hb[mime0], "-->", 3) == 0;
    if (i >= n) { fseek(f, start + (long)fsize, SEEK_SET); return; }
    i++;                                    /* NUL after MIME */
    if (i >= n) { fseek(f, start + (long)fsize, SEEK_SET); return; }
    uint8_t pic_type = hb[i++];

    if (enc == 1 || enc == 2) {             /* UTF-16 description: 2-byte NUL */
        while (i + 1 < n && (hb[i] || hb[i + 1])) i += 2;
        i += 2;
    } else {
        while (i < n && hb[i]) i++;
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

static void id3_read(FILE *f, track_t *t)
{
    uint8_t h[10];
    rewind(f);
    if (fread(h, 1, 10, f) == 10 && memcmp(h, "ID3", 3) == 0) {
        const int ver = h[3];
        const uint8_t flags = h[5];
        uint32_t size = syncsafe(h + 6);

        /* The footer, when v2.4 says there is one, sits after the tag and the
         * audio does not start until past it. Missing it fed ten bytes of
         * "3DI..." to the decoder as if they were a frame. */
        t->id3_skip = size + 10 + ((ver >= 4 && (flags & 0x10)) ? 10 : 0);

        uint32_t pos = 0;

        /* THE EXTENDED HEADER IS NOT A FRAME. When bit 6 of the flags is set,
         * what follows the header is padding-and-CRC bookkeeping, and reading
         * it as a frame id gives four bytes of nothing -- which ended the loop
         * on the first iteration and left the track untitled. Its own length
         * is the first four bytes, so skipping it needs no version knowledge
         * beyond how that length is encoded. */
        if (flags & 0x40) {
            uint8_t eh[4];
            if (fread(eh, 1, 4, f) == 4) {
                const uint32_t ext = (ver >= 4) ? syncsafe(eh) : be32(eh);
                /* v2.4 counts itself in the length; v2.3 does not. */
                const uint32_t skip = (ver >= 4) ? (ext > 4 ? ext - 4 : 0) : ext;
                if (skip < size) { fseek(f, (long)skip, SEEK_CUR); pos = 4 + skip; }
            }
        }

        /* THREE FRAME LAYOUTS, NOT ONE.
         *
         * v2.2 is six bytes of header with a three-character id and a
         * three-byte size; v2.3 and v2.4 are ten with four of each, and only
         * v2.4's size is syncsafe. Reading a v2.2 tag with the v2.3 layout
         * walks straight off the end of the first frame, so this used to skip
         * v2.2 entirely -- those files simply had no tags on this device. */
        const bool v22 = (ver == 2);
        const uint32_t fhlen = v22 ? 6 : 10;

        while (pos + fhlen <= size) {
            uint8_t fh[10];
            if (fread(fh, 1, fhlen, f) != fhlen) break;
            pos += fhlen;
            if (fh[0] == 0) break;    /* padding */

            uint32_t fsize;
            if (v22)              fsize = ((uint32_t)fh[3] << 16) | ((uint32_t)fh[4] << 8) | fh[5];
            else if (ver >= 4)    fsize = syncsafe(fh + 4);
            else                  fsize = be32(fh + 4);
            if (fsize == 0 || fsize > size - pos) break;

            char id[5] = {0};
            memcpy(id, fh, v22 ? 3 : 4);

            const bool is_title  = !strcmp(id, v22 ? "TT2" : "TIT2");
            const bool is_artist = !strcmp(id, v22 ? "TP1" : "TPE1");
            const bool is_album  = !strcmp(id, v22 ? "TAL" : "TALB");

            /* v2.2's PIC carries a three-byte format code where APIC carries a
             * MIME string, so the same reader cannot serve both. Skipped rather
             * than guessed at: a wrong offset here would hand the decoder
             * arbitrary bytes as an image. The tags are what the list needs;
             * a v2.2 file simply shows no cover. */
            if (!v22 && !strcmp(id, "APIC")) {
                apic_frame(f, t, fsize);
                pos += fsize;
                continue;
            }

            if (is_title || is_artist || is_album) {
                uint8_t buf[160];
                uint32_t n = fsize > sizeof(buf) ? (uint32_t)sizeof(buf) : fsize;
                if (fread(buf, 1, n, f) != n) break;
                if (fsize > n) fseek(f, (long)(fsize - n), SEEK_CUR);
                char txt[TAG_LEN];
                decode_text(buf, n, txt, sizeof(txt));
                if (is_title)       strlcpy(t->title, txt, TAG_LEN);
                else if (is_artist) strlcpy(t->artist, txt, TAG_LEN);
                else                strlcpy(t->album, txt, TAG_LEN);
            } else {
                fseek(f, (long)fsize, SEEK_CUR);
            }
            pos += fsize;
        }
    }

    if (t->title[0] && t->artist[0]) return;

    /* ID3v1 fallback: last 128 bytes. */
    if (fseek(f, -128, SEEK_END) != 0) return;
    uint8_t v1[128];
    if (fread(v1, 1, 128, f) != 128 || memcmp(v1, "TAG", 3) != 0) return;
    if (!t->title[0])  v1_field(v1 + 3,  30, t->title,  TAG_LEN);
    if (!t->artist[0]) v1_field(v1 + 33, 30, t->artist, TAG_LEN);
    if (!t->album[0])  v1_field(v1 + 63, 30, t->album,  TAG_LEN);
}

/* ================= library ================= */

/* TAGS ARE READ ONCE PER FILE, NOT ONCE PER VISIT.
 *
 * Every listing opened every MP3 in the folder and walked its ID3 frames --
 * on entering the folder, on Back into it, and on every return to the app.
 * That is the LVGL task holding the UI lock on a card read: 0.9 s for the
 * eighteen tracks of one album, measured on V1, 2026-10-07, with the screen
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
    long    size;
    time_t  mtime;
    track_t t;
} memo_t;

static uint64_t *s_memo_key;
static memo_t   *s_memo;
static int       s_memo_n, s_memo_cap, s_memo_next;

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
        if (s_memo_key[i] != k) continue;
        const memo_t *m = &s_memo[i];
        if (m->size != de->size || m->mtime != de->mtime) return false;
        *out = m->t;
        return true;
    }
    return false;
}

static void memo_put(const os_dir_entry_t *de, const track_t *t)
{
    const uint64_t k = memo_hash(de->path);
    int slot = -1;
    for (int i = 0; i < s_memo_n; i++) if (s_memo_key[i] == k) { slot = i; break; }
    if (slot < 0 && s_memo_n < s_memo_cap) slot = s_memo_n++;
    if (slot < 0 && s_memo_cap < MEMO_MAX) {
        const int cap = s_memo_cap ? s_memo_cap * 2 : 256;
        uint64_t *nk = heap_caps_realloc(s_memo_key, (size_t)cap * sizeof *nk, MALLOC_CAP_SPIRAM);
        if (nk) s_memo_key = nk;
        memo_t *nm = nk ? heap_caps_realloc(s_memo, (size_t)cap * sizeof *nm, MALLOC_CAP_SPIRAM) : NULL;
        if (nm) { s_memo = nm; s_memo_cap = cap; slot = s_memo_n++; }
    }
    /* Full: overwrite in turn. A library past four thousand tracks re-reads
     * some tags now and then, which is what all of them used to do. */
    if (slot < 0 && s_memo_n > 0) { slot = s_memo_next; s_memo_next = (s_memo_next + 1) % s_memo_n; }
    if (slot < 0) return;
    s_memo_key[slot] = k;
    s_memo[slot].size = de->size;
    s_memo[slot].mtime = de->mtime;
    s_memo[slot].t = *t;
}

static void take_entry(const os_dir_entry_t *de, void *user)
{
    (void)user;
    if (de->isdir) {
        entry_t *en = entry_push();
        if (!en) return;
        strlcpy(en->name, de->name, NAME_LEN);
        en->isdir = true;
        en->track = -1;
        return;
    }

    /* Audio only, and a parallel track table with the ID3 tags read out of it.
     * That second table is why this app keeps its own callback rather than
     * sharing one: Gallery and Files have nothing like it. */
    bool mp3 = os_dirwalk_ext_is(de->name, ".mp3");
    if (!mp3 && !os_dirwalk_ext_is(de->name, ".wav")) return;

    track_t *t = track_push();
    if (!t) return;
    if (!memo_get(de, t)) {
        memset(t, 0, sizeof(*t));
        strlcpy(t->file, de->name, NAME_LEN);
        t->is_mp3 = mp3;
        if (mp3) {
            /* de->path is the join the walker already built and bounded. */
            FILE *f = fopen(de->path, "rb");
            if (f) { id3_read(f, t); fclose(f); }
        }
        memo_put(de, t);
    }
    entry_t *en = entry_push();
    if (!en) return;
    strlcpy(en->name, de->name, NAME_LEN);
    en->isdir = false;
    en->track = s_count - 1;
}

static void scan_dir(void)
{
    s_count = 0;
    s_ecount = 0;
    if (!board_sd_mounted()) return;
    os_dirwalk(s_dir, take_entry, NULL);
}

/* Start in /sdcard/Music when it exists. */
static void scan_start_dir(void)
{
    struct stat st;
    s_start_dir = (stat(MUSIC_DIR, &st) == 0 && S_ISDIR(st.st_mode)) ? MUSIC_DIR : ROOT_DIR;
    strlcpy(s_dir, s_start_dir, sizeof(s_dir));
    scan_dir();
}

/* ================= WAV ================= */

typedef struct {
    uint32_t sample_rate;
    uint16_t channels;
    uint16_t bits;
    uint32_t data_len;
    long     data_off;   /* where the samples start, so a seek can be absolute */
} wav_t;

static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static bool wav_open(const char *path, FILE **f, wav_t *w)
{
    *f = fopen(path, "rb");
    if (!*f) return false;

    uint8_t hdr[12];
    if (fread(hdr, 1, 12, *f) != 12 || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "WAVE", 4)) {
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
            if (sz < 16 || fread(fmt, 1, 16, *f) != 16) break;
            w->channels = rd16(fmt + 2);
            w->sample_rate = rd32(fmt + 4);
            w->bits = rd16(fmt + 14);
            if (sz > 16) fseek(*f, (long)(sz - 16), SEEK_CUR);
            have_fmt = true;
        } else if (memcmp(ch, "data", 4) == 0) {
            w->data_len = sz;
            w->data_off = ftell(*f);   /* not a fixed 44: chunks before it vary */
            if (!have_fmt || w->bits != 16 || w->channels < 1 || w->channels > 2) break;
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

typedef enum { PL_STOPPED, PL_PLAYING, PL_PAUSED } play_state_t;
typedef enum { REP_OFF, REP_ALL, REP_ONE } repeat_t;

/* The order tracks are played in, which is NOT the order they sit in on the
 * card once shuffle is on. s_order[position] is an index into s_pl, and
 * s_index is a POSITION in that array rather than a track -- so every rule
 * about what comes next, what is disabled and what the queue shows is one
 * question about position, asked once. */
static int      *s_order;
static int       s_order_n;
static bool      s_shuffle;
static repeat_t  s_repeat = REP_OFF;

/* Seconds the user asked for, or -1. The decoders own their file handles, so
 * the UI cannot move them itself; it leaves the request here and the playback
 * task acts on it between frames. */
static volatile int s_seek_req = -1;

static volatile play_state_t s_state;
static volatile int          s_index;
static volatile bool         s_stop_req;
static volatile bool         s_changed;
static volatile uint32_t     s_pos_sec, s_dur_sec;
static TaskHandle_t          s_task;
/* Set by play_task on its way out, cleared by whoever starts the next one.
 * Never cleared by the task itself -- that is the race it exists to close. */
static volatile bool         s_task_done;

EXT_RAM_BSS_ATTR static uint8_t s_buf[CHUNK];
EXT_RAM_BSS_ATTR static uint8_t s_stereo[CHUNK * 2];
EXT_RAM_BSS_ATTR static uint8_t s_mp3in[MP3_IN];
EXT_RAM_BSS_ATTR static short   s_pcm[MP3_PCM];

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
static volatile bool   s_ring_stop;
static volatile bool   s_writer_parked;  /* not inside a write; see writer_task */
static TaskHandle_t    s_writer;

static size_t ring_used(void)
{
    const size_t h = s_ring_head, t = s_ring_tail;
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
            if (wrote == 0) { vTaskDelay(pdMS_TO_TICKS(2)); continue; }
            p += wrote;
            n -= wrote;
        }
        return asked - n;
    }

    while (n && !s_ring_stop) {
        const size_t free_bytes = PCM_RING_BYTES - 1 - ring_used();
        if (free_bytes == 0) {
            if (s_state != PL_PLAYING || s_stop_req || s_changed) break;
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        size_t chunk = n < free_bytes ? n : free_bytes;
        const size_t to_end = PCM_RING_BYTES - s_ring_head;
        if (chunk > to_end) chunk = to_end;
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
         * ring into the closed channel regardless: measured on V1, 2026-10-03,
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
        if (used == 0) { vTaskDelay(pdMS_TO_TICKS(2)); continue; }
        size_t chunk = used;
        const size_t to_end = PCM_RING_BYTES - s_ring_tail;
        if (chunk > to_end) chunk = to_end;
        if (chunk > 4096) chunk = 4096;          /* their kSpeakerPlaybackChunkBytes */
        const size_t wrote = board_audio_play_write(s_ring + s_ring_tail, chunk);
        if (wrote == 0) { vTaskDelay(pdMS_TO_TICKS(2)); continue; }
        s_ring_tail = (s_ring_tail + wrote) % PCM_RING_BYTES;
    }
    s_writer = NULL;
    vTaskDelete(NULL);
}

/* The ring belongs to playback, not to one decoder.
 *
 * It used to be allocated and torn down inside play_mp3_file(), so a WAV
 * pushed samples into a ring nobody had made: memcpy through a null pointer,
 * and the first .wav played after boot took the device with it. The writer was
 * not running either, so even with the buffer there the track would have
 * filled it and gone silent. */
static void ring_start(void)
{
    /* PSRAM, because a quarter of a megabyte of internal memory would be
     * absurd for a buffer nothing but memcpy touches. */
    if (!s_ring) s_ring = heap_caps_malloc(PCM_RING_BYTES, MALLOC_CAP_SPIRAM);
    s_ring_head = s_ring_tail = 0;
    s_ring_stop = false;
    if (s_ring && !s_writer)
        xTaskCreatePinnedToCore(writer_task, "musicw", 3072, NULL,
                                OS_AUDIO_TASK_PRIO, &s_writer, OS_AUDIO_TASK_CORE);
}

static void ring_finish(void)
{
    s_ring_stop = true;
    for (int i = 0; i < 100 && s_writer; i++) vTaskDelay(pdMS_TO_TICKS(5));
}

static bool pause_gate(uint32_t rate, bool *open);

/* `rate` and `open` are the decoder's own, for the one case ring_put() hands
 * back: a full ring under a pause. The decoder is nearly always waiting here
 * (it runs ahead of real time), so this is where a pause is noticed -- the
 * codec closes, and what did not fit goes in after the resume, not lost. */
static void write_pcm(const short *pcm, int samples, int channels,
                      uint32_t rate, bool *open)
{
    const void *src = pcm;
    size_t want = (size_t)samples * 2;
    if (channels == 1) {
        short *out = (short *)s_stereo;
        for (int i = 0; i < samples; i++) { out[2 * i] = pcm[i]; out[2 * i + 1] = pcm[i]; }
        src = s_stereo;
        want = (size_t)samples * 4;
    }
    const uint8_t *p = (const uint8_t *)src;
    while (want && !s_ring_stop && !s_stop_req && !s_changed) {
        const size_t put = ring_put(p, want);
        p += put;
        want -= put;
        if (want) while (pause_gate(rate, open) && !s_stop_req && !s_changed) {}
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
    if (rate % 1000 == 0) snprintf(r, sizeof r, "%u kHz", (unsigned)(rate / 1000));
    else snprintf(r, sizeof r, "%u,%u kHz", (unsigned)(rate / 1000),
                  (unsigned)((rate % 1000) / 100));

    if (kbps) snprintf(s_fmt, sizeof s_fmt, "%s  ·  %u kbps  ·  %s", codec,
                       (unsigned)kbps, r);
    else if (bits) snprintf(s_fmt, sizeof s_fmt, "%s  ·  %u bits  ·  %s", codec,
                            (unsigned)bits, r);
    else snprintf(s_fmt, sizeof s_fmt, "%s  ·  %s", codec, r);
}

/* Pause hands the codec back.
 *
 * It used to only stop writing, leaving the I2S channel open on a track nobody
 * was listening to -- and that channel is shared, so a paused song meant the
 * Recorder could not record. Closing the device and reopening it on resume is
 * what makes "paused" mean the hardware is free -- which matters beyond the
 * Recorder now: os_audio asks board_audio_play_open() before it plays a
 * notification tone, so a paused player is a player that lets the device beep
 * and a playing one is not. */
static bool pause_gate(uint32_t rate, bool *open)
{
    if (s_state != PL_PAUSED) {
        if (!*open) { board_audio_play_start(rate); *open = true; }
        return false;
    }
    if (*open) {
        /* Not under a write that is still in flight: the writer parks within
         * one 4 KB chunk (~25 ms) of seeing the pause. Bounded all the same. */
        for (int i = 0; i < 50 && s_writer && !s_writer_parked; i++)
            vTaskDelay(pdMS_TO_TICKS(10));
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
    if (!wav_open(path, &f, &w)) return;

    uint32_t bps = w.sample_rate * w.channels * 2;
    s_dur_sec = bps ? w.data_len / bps : 0;
    s_pos_sec = 0;
    set_fmt("WAV", w.sample_rate, 0, 16);
    ring_start();
    bool open = false;

    uint32_t done = 0;
    while (!s_stop_req && !s_changed) {
        if (pause_gate(w.sample_rate, &open)) continue;

        /* PCM is a flat array of samples, so a second IS a byte offset and the
         * seek lands exactly where it says. */
        int want = s_seek_req;
        if (want >= 0) {
            s_seek_req = -1;
            uint32_t at = (uint32_t)want * bps;
            if (at > w.data_len) at = w.data_len;
            if (fseek(f, (long)(w.data_off + at), SEEK_SET) == 0) {
                done = at;
                s_pos_sec = bps ? done / bps : 0;
            }
        }
        size_t n = fread(s_buf, 1, sizeof(s_buf), f);
        if (n == 0) break;
        write_pcm((const short *)s_buf, (int)(n / 2), w.channels, w.sample_rate, &open);
        done += n;
        if (bps) s_pos_sec = done / bps;
    }
    fclose(f);
    ring_finish();
    /* Only if this track still holds the codec. Stopped while paused, it was
     * already closed -- and by now an alarm may own it, which this used to
     * close under the ringing tone. */
    if (open) board_audio_play_stop();
}

static void play_mp3_file(const char *path, uint32_t id3_skip)
{
    FILE *f = fopen(path, "rb");
    if (!f) return;
    HMP3Decoder dec = MP3InitDecoder();
    if (!dec) { fclose(f); return; }

    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, (long)id3_skip, SEEK_SET);
    uint32_t audio_bytes = (fsize > (long)id3_skip) ? (uint32_t)(fsize - id3_skip) : 0;

    uint8_t *rp = s_mp3in;
    int left = 0;
    bool started = false;
    uint32_t bitrate = 0, consumed = 0, rate = 0;
    s_pos_sec = 0;
    s_dur_sec = 0;

    while (!s_stop_req && !s_changed) {
        /* Rate is only known after the first frame, so the gate cannot reopen
         * the device until then -- which is fine: `started` is false until the
         * same moment, and nothing has been written yet either. */
        if (started && pause_gate((uint32_t)rate, &started)) continue;
        if (!started && s_state == PL_PAUSED) { vTaskDelay(pdMS_TO_TICKS(60)); continue; }

        /* Seek by byte offset, which needs the bitrate -- so nothing can be
         * asked for until the first frame has been decoded.
         *
         * Exact on a constant-bitrate file. On a variable one it is an
         * estimate, and the clock will disagree with the music by however much
         * the file's average differs from its first frame. That is the honest
         * cost of not building a seek table, which would mean reading the whole
         * file before playing a note of it. MP3FindSyncWord below re-aligns to
         * a frame boundary either way, so the landing is always clean audio. */
        int want = s_seek_req;
        if (want >= 0 && started && bitrate) {
            s_seek_req = -1;
            uint32_t at = (uint32_t)(((uint64_t)want * bitrate) / 8);
            if (at > audio_bytes) at = audio_bytes;
            if (fseek(f, (long)id3_skip + (long)at, SEEK_SET) == 0) {
                left = 0;
                rp = s_mp3in;
                consumed = at;
                s_pos_sec = (uint32_t)want;
            }
        }

        if (left < MP3_IN / 2) {                    /* top the buffer up */
            memmove(s_mp3in, rp, (size_t)left);
            rp = s_mp3in;
            size_t got = fread(s_mp3in + left, 1, (size_t)(MP3_IN - left), f);
            left += (int)got;
            if (got == 0 && left == 0) break;       /* end of file */
        }

        int off = MP3FindSyncWord(rp, left);
        if (off < 0) { consumed += (uint32_t)left; left = 0; rp = s_mp3in; continue; }
        rp += off;
        left -= off;
        consumed += (uint32_t)off;

        int before = left;
        int err = MP3Decode(dec, &rp, &left, s_pcm, 0);
        consumed += (uint32_t)(before - left);

        if (err) {
            if (err == ERR_MP3_INDATA_UNDERFLOW || err == ERR_MP3_MAINDATA_UNDERFLOW) continue;
            if (left > 0) { rp++; left--; }         /* corrupt frame: resync */
            continue;
        }

        MP3FrameInfo fi;
        MP3GetLastFrameInfo(dec, &fi);
        if (!started) {
            rate = (uint32_t)fi.samprate;
            board_audio_play_start(rate);
            ring_start();
            bitrate = (uint32_t)fi.bitrate;
            /* The FIRST frame's bitrate. On a VBR file the later ones differ,
             * and a number that flickers while you look at it is worse than one
             * that is right about how the file starts. */
            set_fmt("MP3", (uint32_t)fi.samprate, bitrate / 1000, 0);
            s_dur_sec = bitrate ? (uint32_t)(((uint64_t)audio_bytes * 8) / bitrate) : 0;
            started = true;
        }
        write_pcm(s_pcm, fi.outputSamps, fi.nChans, rate, &started);
        if (bitrate) s_pos_sec = (uint32_t)(((uint64_t)consumed * 8) / bitrate);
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
    for (int i = 0; i < 400 && ring_used() > 0 && !s_stop_req && started; i++)
        vTaskDelay(pdMS_TO_TICKS(5));
    ring_finish();

    if (started) board_audio_play_stop();

}

/* The track at a position in the play order, or -1. */
static int track_at(int pos)
{
    if (!s_order || pos < 0 || pos >= s_order_n) return -1;
    int t = s_order[pos];
    return (t >= 0 && t < s_pl_count) ? t : -1;
}

static int cur_track(void) { return track_at(s_index); }

/* Rebuild the play order. Straight through when shuffle is off; a shuffled
 * deck when it is on, with whatever is playing moved to the position it is
 * already at -- turning shuffle on should change what comes NEXT, not
 * interrupt what you are listening to. */
static void rebuild_order(int keep_track)
{
    int *n = realloc(s_order, (size_t)(s_pl_count > 0 ? s_pl_count : 1) * sizeof(int));
    if (!n) return;
    s_order = n;
    s_order_n = s_pl_count;
    for (int i = 0; i < s_order_n; i++) s_order[i] = i;

    if (s_shuffle && s_order_n > 1) {
        for (int i = s_order_n - 1; i > 0; i--) {   /* Fisher-Yates */
            /* rand() is plenty: this decides a listening order, not a key. It
             * is also what the Calculator's Rand key already uses, so there is
             * one source of randomness in the tree rather than two. */
            int j = rand() % (i + 1);
            int t = s_order[i]; s_order[i] = s_order[j]; s_order[j] = t;
        }
    }
    if (keep_track >= 0) {
        for (int i = 0; i < s_order_n; i++) {
            if (s_order[i] != keep_track) continue;
            int at = (s_index >= 0 && s_index < s_order_n) ? s_index : 0;
            int t = s_order[at]; s_order[at] = s_order[i]; s_order[i] = t;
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
    if (s_order_n <= 0) return false;
    if (s_repeat == REP_ALL) return s_order_n > 1;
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
static lv_timer_t   *s_np_timer;
static void publish_np(void);

static void np_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_np_dirty) return;
    s_np_dirty = false;
    publish_np();
}

static void play_task(void *arg)
{
    (void)arg;
    while (!s_stop_req) {
        pl_lock();
        int ti = cur_track();
        if (ti < 0) { pl_unlock(); break; }
        track_t t = s_pl[ti];                   /* copy: the browser may realloc */
        char path[PATHBUF * 2];
        snprintf(path, sizeof(path), "%s/%s", s_pl_dir, t.file);
        pl_unlock();

        if (t.is_mp3) play_mp3_file(path, t.id3_skip);
        else          play_wav_file(path);

        if (s_stop_req) break;
        if (s_changed) { s_changed = false; continue; }
        if (s_repeat == REP_ONE) continue;          /* same position again */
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
        if (s_index + 1 < s_order_n) s_index++;
        else if (s_repeat == REP_ALL) s_index = 0;
        else { pl_unlock(); break; }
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
    track_t *n = realloc(s_pl, (size_t)(s_count > 0 ? s_count : 1) * sizeof(track_t));
    if (n) {
        s_pl = n;
        for (int i = 0; i < s_count; i++) s_pl[i] = s_tracks[i];
        s_pl_count = s_count;
        strlcpy(s_pl_dir, s_dir, sizeof(s_pl_dir));
        s_index = 0;
        rebuild_order(-1);
    }
    pl_unlock();
}

static void publish_np(void);

/* Play the track at a POSITION in the order. */
static void player_start_pos(int pos)
{
    if (pos < 0 || pos >= s_order_n) return;
    s_index = pos;
    s_seek_req = -1;
    /* A task that has announced its exit is not a task that can take work. It
     * may still be executing its last instructions, so its handle is dropped
     * here -- on the UI side, after the announcement -- and a fresh one is
     * started below. Reaping it here rather than in the task is the whole
     * point: see the note at the end of play_task(). */
    if (s_task != NULL && s_task_done) s_task = NULL;

    if (!s_np_timer) s_np_timer = lv_timer_create(np_tick, 250, NULL);
    if (s_task != NULL) { s_changed = true; s_state = PL_PLAYING; publish_np(); return; }
    s_task_done = false;
    s_stop_req = false;
    s_changed = false;
    s_state = PL_PLAYING;
    /* Decode and drain the PCM ring on LVGL's core, above the UI priority.
     * Both tasks block while waiting for data or the codec, leaving time for
     * drawing without letting a screen frame interrupt the audio stream. */
    xTaskCreatePinnedToCore(play_task, "music", 8192, NULL,
                            OS_AUDIO_TASK_PRIO, &s_task, OS_AUDIO_TASK_CORE);
    publish_np();
}

/* Play a track by its place in the folder, which is what a library row knows.
 * With shuffle on, that track sits somewhere in the deck and this finds it
 * rather than reshuffling around it. */
static void player_start(int track)
{
    for (int i = 0; i < s_order_n; i++)
        if (s_order[i] == track) { player_start_pos(i); return; }
}

static void set_enabled(lv_obj_t *b, bool on);
static void queue_cb(lv_event_t *e);

/* ================= queue ================= */

static lv_obj_t *s_qlist;

static void qrow_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_qlist, e)) return;
    player_start_pos((int)(intptr_t)lv_event_get_user_data(e));
    os_view_pop();                 /* back to the track you just chose */
}

/* One row of the queue. `pos` is a position in the play order, so with shuffle
 * on this lists the deck rather than the folder -- what will actually happen,
 * not what the card happens to contain. */
static void queue_row(lv_obj_t *parent, int pos, bool playing)
{
    int ti = track_at(pos);
    if (ti < 0) return;
    const track_t *tr = &s_pl[ti];

    lv_obj_t *row = lv_button_create(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, OS_ROW_MIN);   /* §2's floor -- a HEIGHT, see os_metrics.h */
    lv_obj_set_style_bg_color(row, lv_color_hex(playing ? 0x161b22 : 0x0d1117),
                              LV_PART_MAIN);
    lv_obj_set_style_radius(row, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 9, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    if (playing) {
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_LEFT, LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 3, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    } else {
        lv_obj_add_event_cb(row, qrow_cb, LV_EVENT_CLICKED, (void *)(intptr_t)pos);
    }

    lv_obj_t *ic = lv_label_create(row);
    lv_label_set_text(ic, playing ? LV_SYMBOL_VOLUME_MAX : LV_SYMBOL_AUDIO);
    lv_obj_set_style_text_color(ic, lv_color_hex(playing ? 0x1f6feb : 0x4c8dff),
                                LV_PART_MAIN);

    lv_obj_t *col = lv_obj_create(row);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(col, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(col, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(col, false);
    /* Same trap as the library rows: a clickable box over the button eats the
     * press, and the only live strip would be the icon at the left edge. */
    lv_obj_set_clickable(col, false);

    lv_obj_t *nm = lv_label_create(col);
    lv_label_set_text(nm, disp_title(tr));
    lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(nm, LV_PCT(100));
    lv_obj_set_style_text_color(nm, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *ar = lv_label_create(col);
    lv_label_set_text(ar, tr->artist[0] ? tr->artist : T(M_UNKNOWN));
    lv_obj_set_style_text_font(ar, &aether_font_20, LV_PART_MAIN);   /* §7: caption */
    lv_label_set_long_mode(ar, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(ar, LV_PCT(100));
    lv_obj_set_style_text_color(ar, lv_color_hex(0x8b949e), LV_PART_MAIN);
}

/* os_list counts from zero; the queue starts one past whatever is playing. */
static void queue_build_row(lv_obj_t *parent, int i, void *user)
{
    (void)user;
    queue_row(parent, s_index + 1 + i, false);
}

static lv_obj_t *section(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0x6e7681), LV_PART_MAIN);
    lv_obj_set_style_pad_top(l, 10, LV_PART_MAIN);
    return l;
}

static void queue_view(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 6, LV_PART_MAIN);

    pl_lock();
    section(root, T(M_NOWPLAYING));
    queue_row(root, s_index, true);

    int left = s_order_n - s_index - 1;
    if (left < 0) left = 0;

    /* "Siguientes" on the left, how many on the right. */
    lv_obj_t *hdr = lv_obj_create(root);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(hdr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(hdr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_top(hdr, 14, LV_PART_MAIN);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(hdr, false);
    lv_obj_set_clickable(hdr, false);
    lv_obj_t *hl = lv_label_create(hdr);
    lv_label_set_text(hl, T(M_UPNEXT));
    lv_obj_set_style_text_color(hl, lv_color_hex(0x6e7681), LV_PART_MAIN);
    lv_obj_t *hn = lv_label_create(hdr);
    lv_label_set_text_fmt(hn, T(M_NTRACKS), left);
    lv_obj_set_style_text_color(hn, lv_color_hex(0x484f58), LV_PART_MAIN);

    s_qlist = os_list_create(root);
    os_list_set_virtual(s_qlist, OS_ROW_MIN);
    os_list_set(s_qlist, left, queue_build_row, NULL);
    pl_unlock();
}

static void queue_destroy(void) { s_qlist = NULL; }

static void queue_cb(lv_event_t *e)
{
    (void)e;
    static os_view_t v;
    v.on_create = queue_view;
    v.on_destroy = queue_destroy;
    os_view_push(&v);
}

/* ================= now playing ================= */

/* The cover fills the width it is given. It used to be a fixed 140 px box in
 * the middle of a 540 px screen -- a stamp floating in empty space, with the
 * art the smallest thing on a screen that exists to show it.
 *
 * ART_MIN only guards the degenerate case: a window so short that a square the
 * width of the screen would push the transport off the bottom. */
#define ART_MIN 120
#define ART_MAX (512 * 1024)

/* What the rest of the portrait column needs below the cover: three lines of
 * metadata, the format line, the progress bar with its two times, and the
 * transport row. Measured against the real font, with room to breathe. */
#define BELOW_ART 300

static uint8_t       *s_art_buf;
static lv_image_dsc_t s_art_dsc;
static int            s_art_shown = -1;

/* Dimensions straight from the encoded bytes: LVGL needs w/h in the descriptor
 * before its decoder opens an in-memory (VARIABLE) image. */
static bool image_size(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h)
{
    if (n > 24 && d[0] == 0x89 && memcmp(d + 1, "PNG", 3) == 0) {
        *w = be32(d + 16);
        *h = be32(d + 20);
        return *w && *h;
    }
    if (n > 4 && d[0] == 0xFF && d[1] == 0xD8) {          /* JPEG: walk to a SOFn */
        size_t i = 2;
        while (i + 9 < n) {
            if (d[i] != 0xFF) { i++; continue; }
            uint8_t m = d[i + 1];
            if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { i += 2; continue; }
            uint32_t seg = ((uint32_t)d[i + 2] << 8) | d[i + 3];
            if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
                *h = ((uint32_t)d[i + 5] << 8) | d[i + 6];
                *w = ((uint32_t)d[i + 7] << 8) | d[i + 8];
                return *w && *h;
            }
            if (seg < 2) break;
            i += 2 + seg;
        }
    }
    return false;
}

static void free_art(void)
{
    if (s_art_buf) { free(s_art_buf); s_art_buf = NULL; }
    memset(&s_art_dsc, 0, sizeof(s_art_dsc));
}

/* A cover sitting next to the music, for the many files that carry no APIC.
 *
 * Ripped libraries overwhelmingly put the sleeve in the album folder rather
 * than inside every track, so without this most real collections show the same
 * grey placeholder however much art they actually have. Returns the file's
 * length, and leaves the path in `out`. */
static size_t folder_art(char *out, size_t cap)
{
    static const char *const NAMES[] = {
        "cover.jpg", "folder.jpg", "album.jpg", "front.jpg",
        "cover.jpeg", "Cover.jpg", "Folder.jpg", "AlbumArt.jpg",
        "cover.png", "folder.png",
    };
    for (unsigned i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        struct stat st;
        snprintf(out, cap, "%s/%s", s_pl_dir, NAMES[i]);
        if (stat(out, &st) == 0 && S_ISREG(st.st_mode) &&
            st.st_size > 0 && st.st_size <= ART_MAX)
            return (size_t)st.st_size;
    }
    out[0] = '\0';
    return 0;
}

static bool load_art(const track_t *t)
{
    free_art();

    char path[PATHBUF + NAME_LEN];
    long   off = 0;
    size_t want = 0;

    if (t->is_mp3 && t->art_len && t->art_len <= ART_MAX) {
        snprintf(path, sizeof(path), "%s/%s", s_pl_dir, t->file);
        off = (long)t->art_off;
        want = t->art_len;
    } else {
        /* Embedded art wins when it exists: it is the art for THIS track, and a
         * folder cover is only ever right for the album as a whole. */
        want = folder_art(path, sizeof(path));
        if (!want) { ESP_LOGD(TAG, "art: none (no APIC, no folder cover)"); return false; }
    }

    FILE *f = fopen(path, "rb");
    if (!f) { ESP_LOGW(TAG, "art: open failed, %s", path); return false; }

    s_art_buf = heap_caps_malloc(want, MALLOC_CAP_SPIRAM);
    if (!s_art_buf) s_art_buf = heap_caps_malloc(want, MALLOC_CAP_DEFAULT);
    if (!s_art_buf) {
        ESP_LOGW(TAG, "art: no room for %u bytes", (unsigned)want);
        fclose(f); return false;
    }

    fseek(f, off, SEEK_SET);
    size_t got = fread(s_art_buf, 1, want, f);
    fclose(f);

    uint32_t w = 0, h = 0;
    if (got != want || !image_size(s_art_buf, got, &w, &h)) {
        ESP_LOGW(TAG, "art: read %u/%u, size %s", (unsigned)got, (unsigned)want,
                 got == want ? "unreadable" : "short");
        free_art(); return false;
    }

    /* Decode JPEG here rather than handing LVGL the encoded bytes.
     *
     * A cover is almost never 140 px, so it is drawn scaled -- and a scaled
     * LV_COLOR_FORMAT_RAW image is a trap. LVGL's TJPGD decoder works in areas,
     * not whole frames, so the transform asks it for a strip, then another, and
     * the JPEG is decoded again for each one. It does not deadlock; it simply
     * never finishes a frame, and the whole UI stops with the draw lock held.
     * Opening a track with cover art hung the device, and the first symptom was
     * the simulator having to be killed.
     *
     * board_jpeg_decode_rgb565() is the decoder Maps already leans on: hardware
     * on the P4, TJPGD on the host. One decode, one bitmap, and the scale is
     * then an ordinary transform over real pixels.
     *
     * PNG stays encoded on purpose -- LODEPNG decodes a whole frame at once, so
     * it has never had this problem. */
    if (s_art_buf[0] == 0xFF && s_art_buf[1] == 0xD8) {
        uint8_t *px = NULL;
        size_t   px_len = 0;
        uint32_t dw = 0, dh = 0;
        if (!board_jpeg_decode_rgb565(s_art_buf, got, &px, &px_len, &dw, &dh) || !px) {
            ESP_LOGW(TAG, "art: jpeg decode failed, %ux%u, %u bytes",
                     (unsigned)w, (unsigned)h, (unsigned)got);
            free_art();
            return false;
        }
        free(s_art_buf);
        s_art_buf = px;
        w = dw;
        h = dh;
        s_art_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_art_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_art_dsc.header.w = (uint16_t)w;
        s_art_dsc.header.h = (uint16_t)h;
        s_art_dsc.header.stride = (uint32_t)w * 2;
        s_art_dsc.data = s_art_buf;
        s_art_dsc.data_size = (uint32_t)px_len;
        return true;
    }

    s_art_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_art_dsc.header.cf = LV_COLOR_FORMAT_RAW;   /* encoded; the decoder sniffs it */
    s_art_dsc.header.w = (uint16_t)w;
    s_art_dsc.header.h = (uint16_t)h;
    s_art_dsc.data = s_art_buf;
    s_art_dsc.data_size = got;
    return true;
}

static lv_obj_t   *s_art_img;
static lv_obj_t   *s_art_note;
static lv_obj_t   *s_art_box;      /* the square the cover is drawn into */
static lv_obj_t   *s_info;         /* everything that is not the cover */
static lv_obj_t   *s_fmt_lbl;
static lv_obj_t   *s_prevbtn, *s_nextbtn, *s_shufbtn, *s_repbtn;
static int32_t     s_art_side;     /* current side length, set by relayout() */
/* The stack depth now-playing sits at. Its timer keeps running while the queue
 * is pushed on top, and without this the rename below would retitle the queue. */
static int         s_np_depth;
static lv_obj_t   *s_title;
static lv_obj_t   *s_artist;
static lv_obj_t   *s_album;
static lv_obj_t   *s_bar;
static lv_obj_t   *s_elapsed;
static lv_obj_t   *s_total;
static lv_obj_t   *s_playbtn;
static lv_timer_t *s_ui_timer;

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
static lv_timer_t   *s_np_timer;

static void mmss(uint32_t sec, char *out, size_t n)
{
    snprintf(out, n, "%u:%02u", (unsigned)(sec / 60), (unsigned)(sec % 60));
}

/* Swap the cover when the track changes (runs in the LVGL timer, so it is safe
 * to touch widgets here). */
/* Scale the cover to the square it is in. Called both when the track changes
 * and when the square does, because rotating the device changes the second
 * without touching the first. */
static void fit_art(void)
{
    if (!s_art_img || !s_art_dsc.data || s_art_side <= 0) return;
    uint32_t big = s_art_dsc.header.w > s_art_dsc.header.h ? s_art_dsc.header.w
                                                          : s_art_dsc.header.h;
    uint32_t zoom = big ? (256u * (uint32_t)s_art_side) / big : 256u;
    lv_image_set_scale(s_art_img, zoom ? zoom : 1);
}

/* The cover takes every pixel it can, and which dimension binds depends on how
 * the device is being held.
 *
 * Upright, the width binds: a square as wide as the screen still leaves room
 * underneath for everything else. On its side there is no height to spare, so
 * the cover is bounded by that instead and the rest moves alongside it. Driven
 * off LV_EVENT_SIZE_CHANGED rather than computed once, because rotation is a
 * resize and a layout decided at build time would be wrong the moment the
 * device turned. */
static void relayout(lv_obj_t *root)
{
    if (!root || !s_art_box || !s_info) return;
    lv_obj_update_layout(root);
    int32_t cw = lv_obj_get_content_width(root);
    int32_t ch = lv_obj_get_content_height(root);
    if (cw <= 0 || ch <= 0) return;

    bool wide = cw > ch;
    int32_t side;
    if (wide) {
        side = ch;
        /* Never more than half the width: past that the metadata column gets
         * too narrow to read a long title in. */
        if (side > cw / 2) side = cw / 2;
        lv_obj_set_flex_flow(root, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
    } else {
        side = cw;
        if (side > ch - BELOW_ART) side = ch - BELOW_ART;
        lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
    }
    if (side < ART_MIN) side = ART_MIN;

    if (side != s_art_side) {
        s_art_side = side;
        lv_obj_set_size(s_art_box, side, side);
        fit_art();
    }
    lv_obj_set_width(s_info, wide ? LV_SIZE_CONTENT : LV_PCT(100));
    /* Grows either way: across in a row, down in a column. A square cover
     * capped by the width of a 540x1168 screen cannot fill it, and the slack
     * has to go somewhere -- centred in the space under the cover, rather than
     * left as a dead band along the bottom. */
    lv_obj_set_flex_grow(s_info, 1);
    lv_obj_set_height(s_info, wide ? LV_SIZE_CONTENT : LV_PCT(100));
}

static void root_resized_cb(lv_event_t *e)
{
    relayout(lv_event_get_target(e));
}

static void refresh_art(void)
{
    if (!s_art_img || s_art_shown == s_index) return;
    s_art_shown = s_index;

    pl_lock();
    int ti = cur_track();
    bool have = (ti >= 0);
    track_t cur;
    if (have) cur = s_pl[ti];
    pl_unlock();

    if (have && load_art(&cur)) {
        lv_image_set_src(s_art_img, &s_art_dsc);
        fit_art();
        lv_obj_set_hidden(s_art_img, false);
        lv_obj_set_hidden(s_art_note, true);
    } else {
        lv_obj_set_hidden(s_art_img, true);
        lv_obj_set_hidden(s_art_note, false);
    }
}

/* Write only when it changed.
 *
 * lv_label_set_text() copies into the label's own heap allocation every time,
 * so a 2 Hz timer rewriting a title that changes once a song is a steady churn
 * of malloc/free for nothing -- and on a device with no MMU that is
 * fragmentation, not just waste. The format label two lines below already
 * guarded itself this way; the rest did not. */
static void set_text_if(lv_obj_t *lbl, const char *txt)
{
    if (lbl == NULL || txt == NULL) return;
    const char *cur = lv_label_get_text(lbl);
    if (cur != NULL && strcmp(cur, txt) == 0) return;
    lv_label_set_text(lbl, txt);
}

static void ui_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_title || s_pl_count == 0) return;
    refresh_art();
    if (s_fmt_lbl && strcmp(lv_label_get_text(s_fmt_lbl), s_fmt) != 0)
        lv_label_set_text(s_fmt_lbl, s_fmt);
    pl_lock();
    int ti = cur_track();
    if (ti < 0) { pl_unlock(); return; }
    track_t copy = s_pl[ti];
    pl_unlock();
    const track_t *tr = &copy;
    set_text_if(s_title, disp_title(tr));
    /* The nav bar names the track, so it has to follow the track -- but only
     * while this screen is the one on top. */
    if (os_view_depth() == s_np_depth)    set_text_if(s_artist, tr->artist[0] ? tr->artist : T(M_UNKNOWN));
    set_text_if(s_album, tr->album);

    char b[16];
    mmss(s_pos_sec, b, sizeof(b));
    set_text_if(s_elapsed, b);
    mmss(s_dur_sec, b, sizeof(b));
    set_text_if(s_total, b);
    /* Never while a finger is on it: the clock and the hand would fight, and
     * the hand would lose twice a second. */
    if (!lv_obj_has_state(s_bar, LV_STATE_PRESSED)) {
        int32_t v = s_dur_sec ? (int32_t)(((uint64_t)s_pos_sec * 1000) / s_dur_sec) : 0;
        lv_slider_set_value(s_bar, v, LV_ANIM_OFF);
    }
    set_text_if(lv_obj_get_child(s_playbtn, 0),
                s_state == PL_PLAYING ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);

    /* A step that leads nowhere is switched off rather than left to be pressed
     * for nothing: with repeat off, back on the first track and forward on the
     * last have no destination. */
    set_enabled(s_prevbtn, can_step(-1));
    set_enabled(s_nextbtn, can_step(+1));

    lv_obj_set_style_bg_color(s_shufbtn,
                              lv_color_hex(s_shuffle ? 0x1f6feb : 0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_repbtn,
                              lv_color_hex(s_repeat != REP_OFF ? 0x1f6feb : 0x0d1117),
                              LV_PART_MAIN);
    /* FontAwesome has no repeat-one glyph, so the count is spelled out beside
     * the loop rather than mimed with an icon that does not exist. It fits
     * because round_btn() takes the theme's button padding off -- see there. */
    lv_label_set_text(lv_obj_get_child(s_repbtn, 0),
                      s_repeat == REP_ONE ? LV_SYMBOL_LOOP "1" : LV_SYMBOL_LOOP);
}

/* THE ONE PLACE THAT TELLS THE REST OF THE OS WHAT IS PLAYING.
 *
 * Called after every transition rather than at each of them, so a new state
 * cannot be added without the control centre learning about it. */
static void publish_np(void)
{
    pl_lock();
    const int ti = cur_track();
    const bool have = (ti >= 0) && (s_state != PL_STOPPED);
    track_t cur;
    if (have) cur = s_pl[ti];
    const bool playing = (s_state == PL_PLAYING);
    pl_unlock();

    if (have) os_nowplaying_set(disp_title(&cur), cur.artist, playing);
    else      os_nowplaying_clear();
}

static void now_playing(lv_obj_t *root);
static void now_playing_destroy(void);

/* WHAT THE SHARED BAR DOES WHEN IT IS TOUCHED, from wherever it is drawn.
 *
 * From Music's own list this is a view push and nothing more. From the control
 * centre the app is not even open, so it is opened first -- os_app_open()
 * clears the view stack and builds the list, and the now-playing view then
 * goes on top of it, which leaves Back working the way it does everywhere
 * else. */
static void np_push(void);

static void np_open_cb(void)
{
    os_app_open("music");
    np_push();
}

static void np_toggle_cb(void)
{
    if (s_task == NULL) player_start(s_index);
    else s_state = (s_state == PL_PLAYING) ? PL_PAUSED : PL_PLAYING;
    publish_np();
}

static void np_push(void)
{
    pl_lock();
    const int ti = cur_track();
    pl_unlock();
    if (ti < 0) return;
    static os_view_t v;
    v.on_create = now_playing;
    v.on_destroy = now_playing_destroy;
    os_view_push(&v);
}

static void stop_cb(lv_event_t *e)
{
    (void)e;
    s_stop_req = true;
    s_state = PL_STOPPED;
    publish_np();
    /* Back to the list: the screen this button is on is about a track that is
     * no longer playing, and leaving somebody looking at it would be the same
     * confusion the bar below is meant to remove. */
    os_view_pop();
}

static void playpause_cb(lv_event_t *e)
{
    (void)e;
    if (s_task == NULL) player_start(s_index);
    else s_state = (s_state == PL_PLAYING) ? PL_PAUSED : PL_PLAYING;
    publish_np();
}
/* Stepping wraps when the whole list repeats, and refuses at the ends when it
 * does not -- the same rule can_step() uses to grey the buttons out, so what
 * they look like and what they do cannot drift apart. */
static void step(int dir)
{
    if (!can_step(dir)) return;
    int to = s_index + dir;
    if (to < 0) to = s_order_n - 1;
    else if (to >= s_order_n) to = 0;
    player_start_pos(to);
}

/* Stepping from a bar somewhere else in the OS -- the control centre, the lock
 * screen. Same can_step() gate as the buttons in this app, so a bar cannot
 * walk off the end of a playlist that the app itself refuses to. */
static void np_prev_cb(void) { step(-1); }
static void np_next_cb(void) { step(1); }

/* Swiping the bar aside and tapping the trash means STOP -- not pause. The
 * same request the app's own stop button makes, so there is one way to end
 * playback and it behaves identically wherever it is asked for. */
static void np_stop_cb(void)
{
    s_stop_req = true;
    s_state = PL_STOPPED;
    publish_np();
}

static void prev_cb(lv_event_t *e) { (void)e; step(-1); }
static void next_cb(lv_event_t *e) { (void)e; step(+1); }

static void seek_by(int delta)
{
    if (s_task == NULL || s_dur_sec == 0) return;
    long to = (long)s_pos_sec + delta;
    if (to < 0) to = 0;
    if (to > (long)s_dur_sec - 1) to = (long)s_dur_sec - 1;
    s_seek_req = (int)to;
}

static void back10_cb(lv_event_t *e)  { (void)e; seek_by(-10); }
static void fwd30_cb(lv_event_t *e)   { (void)e; seek_by(+30); }

static void bar_cb(lv_event_t *e)
{
    if (s_dur_sec == 0) return;
    int32_t v = lv_slider_get_value(lv_event_get_target(e));
    s_seek_req = (int)(((int64_t)v * s_dur_sec) / 1000);
}

static void shuffle_cb(lv_event_t *e)
{
    (void)e;
    s_shuffle = !s_shuffle;
    pl_lock();
    rebuild_order(cur_track());     /* keep playing what is playing */
    pl_unlock();
}

static void repeat_cb(lv_event_t *e)
{
    (void)e;
    s_repeat = (s_repeat == REP_OFF) ? REP_ALL : (s_repeat == REP_ALL) ? REP_ONE : REP_OFF;
}

/* Off means off: not only grey but unclickable, so a button that cannot lead
 * anywhere does not swallow a press and look broken. */
static void set_enabled(lv_obj_t *b, bool on)
{
    if (!b) return;
    if (on) {
        lv_obj_set_clickable(b, true);
        lv_obj_set_style_opa(b, LV_OPA_COVER, LV_PART_MAIN);
    } else {
        lv_obj_set_clickable(b, false);
        lv_obj_set_style_opa(b, LV_OPA_40, LV_PART_MAIN);
    }
}

static lv_obj_t *round_btn(lv_obj_t *row, const char *sym, int size, uint32_t bg,
                           lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(row);
    lv_obj_set_size(b, size, size);
    os_touch_reach(b, size, size);   /* §2: drawing stays, target reaches */
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    /* NO PADDING, WHICH IS WHY REPEAT-ONE FITS. The theme gives a button a
     * default inset, and inside a fixed-size circle that inset is the whole
     * budget: "loop" alone cleared it and "loop 1" did not, so the label spilled
     * out of both sides of the blue disc with the digit clipped against the
     * edge. Nothing here is a text button with a background to breathe against
     * -- every one of them is a glyph in the middle of a circle, and the circle
     * IS the padding. */
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, sym);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *meta_label(lv_obj_t *root, uint32_t color)
{
    lv_obj_t *l = lv_label_create(root);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
    return l;
}

static void now_playing(lv_obj_t *root)
{
    /* Flow and alignment are set by relayout(); this is only the padding that
     * holds either arrangement off the edges. */
    lv_obj_set_style_pad_all(root, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_column(root, 16, LV_PART_MAIN);
    lv_obj_add_event_cb(root, root_resized_cb, LV_EVENT_SIZE_CHANGED, NULL);

    s_art_box = lv_obj_create(root);
    s_art_side = 0;
    lv_obj_set_size(s_art_box, ART_MIN, ART_MIN);      /* relayout() sizes it */
    lv_obj_set_style_radius(s_art_box, 18, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_art_box, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_art_box, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_art_box, 0, LV_PART_MAIN);
    lv_obj_set_style_clip_corner(s_art_box, true, LV_PART_MAIN);
    lv_obj_set_scrollable(s_art_box, false);
    lv_obj_set_clickable(s_art_box, false);

    s_art_note = lv_label_create(s_art_box);
    lv_label_set_text(s_art_note, LV_SYMBOL_AUDIO);
    lv_obj_set_style_text_color(s_art_note, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_center(s_art_note);

    s_art_img = lv_image_create(s_art_box);   /* ID3 cover, or one in the folder */
    lv_obj_center(s_art_img);
    lv_obj_set_hidden(s_art_img, true);
    s_art_shown = -1;

    /* Everything that is not the cover, so the two can sit in a column upright
     * and a row on the side without any of this being rebuilt. */
    s_info = lv_obj_create(root);
    lv_obj_set_height(s_info, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(s_info, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_info, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_info, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_info, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_info, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(s_info, false);
    lv_obj_set_clickable(s_info, false);

    s_title  = meta_label(s_info, 0xffffff);
    /* THE TEXT FACE, NOT THE DISPLAY ONE. A song title is text -- it is exactly
     * the case the display faces were not drawn for, and their glyph set was
     * chosen for numbers and cardinals. Same Roboto at the same size, so this
     * costs nothing and gains every accented character. */
    lv_obj_set_style_text_font(s_title, &aether_font_20, LV_PART_MAIN);
    s_artist = meta_label(s_info, 0x9aa4b2);
    s_album  = meta_label(s_info, 0x6e7681);

    /* Codec, rate and depth. Real numbers off the decoder, not the file name. */
    s_fmt_lbl = meta_label(s_info, 0x484f58);

    lv_obj_t *prog = lv_obj_create(s_info);
    lv_obj_set_width(prog, LV_PCT(100));
    lv_obj_set_height(prog, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(prog, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(prog, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(prog, 0, LV_PART_MAIN);
    /* A 6 px track with 7 px knob padding protrudes 10 px at each
     * endpoint and 7 px vertically; pressing adds another 3 px. */
    lv_obj_set_style_pad_hor(prog, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(prog, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(prog, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(prog, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(prog, false);
    lv_obj_set_clickable(prog, false);

    /* A slider, not a bar: the same shape, but it can be dragged. */
    s_bar = lv_slider_create(prog);
    lv_slider_set_range(s_bar, 0, 1000);
    lv_obj_add_event_cb(s_bar, bar_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_set_width(s_bar, LV_PCT(100));
    lv_obj_set_height(s_bar, 6);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(0x1f6feb), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_bar, 7, LV_PART_KNOB);   /* a thumb-sized target */
    /* A drag along the bar IS a horizontal swipe, and a horizontal swipe is how
     * you go back -- so without this, scrubbing closed the screen instead of
     * seeking. Same trap os_swipe documents for its front panel and Maps hit
     * when panning. */
    lv_obj_set_gesture_bubble(s_bar, false);
    /* AND THE FLAG ON THE BAR ALONE WAS NOT ENOUGH, because the finger does
     * not always land ON the bar: it is 6 px tall, and a press a few pixels
     * off lands on the container behind it, whose gesture still bubbles all
     * the way to the screen -- and out of the screen. So the container is
     * silenced too, and the bar is given a target a thumb can actually hit;
     * scrubbing a six-pixel line was never going to work anyway. */
    lv_obj_set_gesture_bubble(prog, false);
    os_touch_reach(s_bar, 200, 6);
    /* The unplayed part has to be visible, or the bar reads as a short blue
     * line floating in the dark rather than as progress through a track. */
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(0x30363d), LV_PART_MAIN);
    /* The colour alone did nothing: the theme leaves the bar's MAIN part fully
     * transparent, so the unplayed portion was not being drawn at all and the
     * bar looked like a short blue line that stopped in mid-air. */
    lv_obj_set_style_bg_opa(s_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(0x1f6feb), LV_PART_INDICATOR);

    lv_obj_t *times = lv_obj_create(prog);
    lv_obj_set_width(times, LV_PCT(100));
    lv_obj_set_height(times, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(times, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(times, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(times, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(times, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(times, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(times, false);
    lv_obj_set_clickable(times, false);
    s_elapsed = lv_label_create(times);
    lv_obj_set_style_text_color(s_elapsed, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    s_total = lv_label_create(times);
    lv_obj_set_style_text_color(s_total, lv_color_hex(0x9aa4b2), LV_PART_MAIN);

    lv_obj_t *ctl = lv_obj_create(s_info);
    lv_obj_set_width(ctl, LV_PCT(100));
    lv_obj_set_height(ctl, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(ctl, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(ctl, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(ctl, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_top(ctl, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_column(ctl, 18, LV_PART_MAIN);
    lv_obj_set_flex_flow(ctl, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ctl, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(ctl, false);
    lv_obj_set_clickable(ctl, false);
    /* FIVE, AND THE PLAY BUTTON IN THE MIDDLE OF THEM.
     *
     * This row is a symmetry: a big circle with a step either side of it and a
     * skip either side of those. Stop used to be a sixth control bolted onto
     * the left end, which pushed the whole row thirty pixels right of centre --
     * so the play button no longer lined up with anything, least of all with
     * the three mode buttons underneath, which ARE centred. That is what "the
     * stop button breaks the harmony of the screen" was, and it is a layout
     * fault rather than a taste: two rows on one screen disagreeing about
     * where the middle is.
     *
     * Stop is now in the row below, which is where it belonged. Everything in
     * this row moves the position within what is playing; stop is not a
     * position, it is a decision to stop playing -- the same kind of thing as
     * shuffle, repeat and the queue.
     *
     * Still no volume slider: the control centre owns volume for the whole
     * system, and having it in two places is two places to disagree. */
    round_btn(ctl, "-10", 44, 0x161b22, back10_cb);
    s_prevbtn = round_btn(ctl, LV_SYMBOL_PREV, 52, 0x21262d, prev_cb);
    s_playbtn = round_btn(ctl, LV_SYMBOL_PAUSE, 72, 0x1f6feb, playpause_cb);
    s_nextbtn = round_btn(ctl, LV_SYMBOL_NEXT, 52, 0x21262d, next_cb);
    round_btn(ctl, "+30", 44, 0x161b22, fwd30_cb);

    lv_obj_t *modes = lv_obj_create(s_info);
    lv_obj_set_width(modes, LV_PCT(100));
    lv_obj_set_height(modes, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(modes, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(modes, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(modes, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_top(modes, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_column(modes, 34, LV_PART_MAIN);
    lv_obj_set_flex_flow(modes, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(modes, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(modes, false);
    lv_obj_set_clickable(modes, false);
    s_shufbtn = round_btn(modes, LV_SYMBOL_SHUFFLE, 44, 0x0d1117, shuffle_cb);
    s_repbtn  = round_btn(modes, LV_SYMBOL_LOOP, 44, 0x0d1117, repeat_cb);

    round_btn(modes, LV_SYMBOL_LIST, 44, 0x0d1117, queue_cb);
    /* Last, and deliberately at the end: it is the only one here that ENDS
     * something rather than changing how it goes on. */
    round_btn(modes, LV_SYMBOL_STOP, 44, 0x0d1117, stop_cb);

    relayout(root);
    s_np_depth = os_view_depth();
    s_ui_timer = lv_timer_create(ui_tick, 500, NULL);
    ui_tick(NULL);
}

static void now_playing_destroy(void)
{
    if (s_ui_timer) { lv_timer_delete(s_ui_timer); s_ui_timer = NULL; }
    free_art();
    s_art_shown = -1;
    s_art_img = s_art_note = NULL;
    s_title = s_artist = s_album = s_bar = s_elapsed = s_total = s_playbtn = NULL;
    s_art_box = s_info = s_fmt_lbl = NULL;
    s_prevbtn = s_nextbtn = s_shufbtn = s_repbtn = NULL;
    s_art_side = 0;
    s_fmt[0] = '\0';
}

/* ================= browser (folders + tracks) ================= */

static lv_obj_t *s_list;
static lv_obj_t *s_browser_root;
static lv_obj_t *s_path_lbl;

static void refresh_view(void);

static void row_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) return;
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_ecount) return;

    if (s_entries[i].isdir) {
        char nd[PATHBUF * 2];
        snprintf(nd, sizeof(nd), "%s/%s", s_dir, s_entries[i].name);
        strlcpy(s_dir, nd, sizeof(s_dir));
        scan_dir();
        refresh_view();
        return;
    }

    player_adopt_folder();               /* this folder becomes the playlist */
    int track = s_entries[i].track;
    player_start(track);

    static os_view_t v;
    v.on_create = now_playing;
    v.on_destroy = now_playing_destroy;
    os_view_push(&v);
}

static void build_row(lv_obj_t *parent, int i, void *user)
{
    (void)user;
    const entry_t *en = &s_entries[i];
    const track_t *tr = en->isdir ? NULL : &s_tracks[en->track];

    lv_obj_t *row = lv_button_create(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, OS_ROW_MIN);   /* §2's floor -- a HEIGHT, see os_metrics.h */
    lv_obj_set_style_bg_color(row, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_radius(row, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 9, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, OS_TOUCH_GAP, LV_PART_MAIN);   /* §6 */
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_text_font(row, &aether_font_26, LV_PART_MAIN);   /* §7: body */
    lv_obj_add_event_cb(row, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);

    lv_obj_t *ic = lv_label_create(row);
    lv_label_set_text(ic, en->isdir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_AUDIO);
    lv_obj_set_style_text_color(ic, lv_color_hex(0x4c8dff), LV_PART_MAIN);

    lv_obj_t *col = lv_obj_create(row);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(col, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(col, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(col, 1, LV_PART_MAIN);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    /* lv_obj_create() makes this clickable, and LVGL hit-tests children
     * before their parent -- so this column sat on top of the row and ate
     * every press aimed at the title. Only the icon at the left edge, the
     * one strip of row this box does not cover, actually opened anything. */
    lv_obj_set_clickable(col, false);
    lv_obj_set_scrollable(col, false);

    lv_obj_t *nm = lv_label_create(col);
    char label[OS_DIR_NAME_MAX];
    os_text_label(en->name, label, sizeof label);
    lv_label_set_text(nm, tr ? disp_title(tr) : label);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(nm, LV_PCT(100));
    lv_obj_set_style_text_color(nm, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    if (tr && tr->artist[0]) {
        lv_obj_t *ar = lv_label_create(col);
        lv_label_set_text(ar, tr->artist);
        lv_label_set_long_mode(ar, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(ar, LV_PCT(100));
        lv_obj_set_style_text_color(ar, lv_color_hex(0x7d8590), LV_PART_MAIN);
    }

    if (en->isdir) {
        lv_obj_t *ch = lv_label_create(row);
        lv_label_set_text(ch, LV_SYMBOL_RIGHT);
        lv_obj_set_style_text_color(ch, lv_color_hex(0x7d8590), LV_PART_MAIN);
    }
}

static void update_header(void)
{
    if (!s_path_lbl) return;
    lv_label_set_text(s_path_lbl, s_dir);
}

static void refresh_view(void)
{
    update_header();
    if (s_list) os_list_set(s_list, s_ecount, build_row, NULL);
}

/* Back climbs subfolders, then leaves the app at the folder chosen on open. */
static bool on_back(void)
{
    if (strcmp(s_dir, s_start_dir) == 0) return false;
    char *slash = strrchr(s_dir, '/');
    if (slash && slash != s_dir) *slash = '\0';
    if (strlen(s_dir) < strlen(s_start_dir)) strcpy(s_dir, s_start_dir);
    scan_dir();
    refresh_view();
    return true;
}

static void message(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_top(l, 24, LV_PART_MAIN);
}

static void on_create(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 10, LV_PART_MAIN);

    s_browser_root = root;
    if (!board_sd_mounted()) { message(root, T(M_NOSD)); return; }

    lv_obj_t *hdr = lv_obj_create(root);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(hdr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(hdr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(hdr, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(hdr, false);

    s_path_lbl = lv_label_create(hdr);
    lv_label_set_long_mode(s_path_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_flex_grow(s_path_lbl, 1);
    lv_obj_set_style_text_color(s_path_lbl, lv_color_hex(0x9aa4b2), LV_PART_MAIN);

    /* A WAY BACK TO WHAT IS PLAYING.
     *
     * Starting a track pushes the now-playing view; pressing Back returns to
     * the list and the music keeps going -- which is right -- but there was
     * then no way to reach it again short of restarting the track from the
     * beginning.
     *
     * The bar itself now lives in os_nowplaying, because the control centre
     * wants the same one and two copies would drift. */
    os_nowplaying_bar(root);

    s_list = os_list_create(root);
    os_list_set_virtual(s_list, OS_ROW_MIN);

    /* ONLY ON A FRESH OPEN. on_resume() rebuilds through here when the
     * now-playing view is popped, and scan_start_dir() resets the browser to
     * /sdcard/Music -- so picking a song three folders in and pressing Back
     * landed on the root, with the folder you were in nowhere in sight. */
    if (s_fresh_open) { scan_start_dir(); s_fresh_open = false; }
    else              scan_dir();
    refresh_view();
    if (s_ecount == 0) message(root, T(M_NOTRACKS));
}

static void on_resume(void)
{
    if (s_browser_root == NULL) return;
    s_fresh_open = false;          /* keep the folder the user walked to */
    lv_obj_clean(s_browser_root);
    s_list = NULL;
    on_create(s_browser_root);
}

static void on_destroy(void)
{
    /* Next time the app is OPENED it starts at its own folder again; only a
     * return from a pushed view keeps where the user was. */
    s_fresh_open = true;
    now_playing_destroy();
    s_list = NULL;
    s_path_lbl = NULL;
    s_browser_root = NULL;
}

static const os_app_t MUSIC_APP = {
    .id = "music",
    .name = music_name,
    .icon = AETHER_SYM_MUSIC,
    .color = 0xd9480f,
    .needs_sd = true,
    .on_create = on_create,
    .on_back = on_back,
    .on_destroy = on_destroy,
    /* THE SAME TRAP MESHTASTIC FELL INTO, in the app next door.
     *
     * os_view_pop() reveals the app's root as it was left rather than
     * rebuilding it, so coming back from the now-playing view showed a list
     * built before anything was playing -- and the bar that says what IS
     * playing only appeared after closing and reopening the whole app, which is
     * exactly how it was reported. */
    .on_resume = on_resume,
};

void app_music_register(void)
{
    if (!s_pl_lock) s_pl_lock = xSemaphoreCreateMutex();
    os_app_register(&MUSIC_APP);
    /* Registered once at boot rather than when the app opens: the control
     * centre may draw the bar long after Music has been closed, and a player
     * that is still running should still be reachable from it. */
    os_nowplaying_set_controls(np_open_cb, np_toggle_cb);
    os_nowplaying_set_steps(np_prev_cb, np_next_cb);
    os_nowplaying_set_stop(np_stop_cb);
}
