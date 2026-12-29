/* The aircraft database, fetched by the device: svc_adsb.h has the contract.
 *
 * tar1090-db publishes the Mictronics aircraft database as one gzip'd CSV of
 * about 8 MB. It is streamed: HTTP in 4 KB slices, through an inflater with a
 * 32 KB window, into adsb_db's builder, which writes 48-byte records to a
 * temporary file on the card. Nothing holds the 40 MB of CSV or the 30 MB of
 * records at once. The file is renamed into place only once it is complete,
 * so a failed or interrupted download leaves the previous database (or none)
 * rather than half of one.
 *
 * The inflater is the chip ROM's miniz on the device and zlib on the host --
 * the split image_decode/png_decode.c already makes. Both are fed the raw
 * DEFLATE stream after adsb_gzip_header_len(), so the header parser runs on
 * both.
 *
 * Nothing is bundled with the firmware: the owner asks for the download, from
 * a public URL, on their own device. */
#include "svc_adsb.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "adsb_db.h"
#include "esp_http_client.h"
#include "os_save.h"
#include "svc_net.h"

#ifdef ESP_PLATFORM
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "miniz.h"
static const char *TAG = "adsb_db";
#define LOGW(...) ESP_LOGW(TAG, __VA_ARGS__)
#define LOGI(...) ESP_LOGI(TAG, __VA_ARGS__)
static void *ext_alloc(size_t n)
{
    return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM);
}
#else
#include <pthread.h>
#include <time.h>
#include <zlib.h>
#define LOGW(...)                          \
    do {                                   \
        printf("W adsb_db: " __VA_ARGS__); \
        printf("\n");                      \
    } while (0)
#define LOGI(...)                          \
    do {                                   \
        printf("I adsb_db: " __VA_ARGS__); \
        printf("\n");                      \
    } while (0)
static void *ext_alloc(size_t n)
{
    return calloc(1, n);
}
#endif

#define DB_DIR  "/sdcard/adsb"
#define DB_TMP  DB_DIR "/aircraft.tmp"
#define OPS_TMP DB_DIR "/operators.tmp"
#define CHUNK   4096
#define WINDOW  32768

static volatile svc_adsb_db_job_t s_job;
static volatile bool s_running, s_cancel;

static int64_t now_ms(void)
{
#ifdef ESP_PLATFORM
    return esp_timer_get_time() / 1000;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}

void svc_adsb_db_job(svc_adsb_db_job_t *out)
{
    out->state = s_job.state;
    out->err = s_job.err;
    out->pct = s_job.pct;
    out->bytes = s_job.bytes;
    out->total = s_job.total;
    out->rate_bps = s_job.rate_bps;
    out->eta_s = s_job.eta_s;
    out->entries = s_job.entries;
    out->operators = s_job.operators;
}

bool svc_adsb_db_busy(void)
{
    return s_running;
}
void svc_adsb_db_cancel(void)
{
    if (s_running) {
        s_cancel = true;
    }
}

void svc_adsb_db_installed(svc_adsb_db_installed_t *out)
{
    memset(out, 0, sizeof *out);
    out->entries = svc_adsb_db_count();
    out->operators = svc_adsb_ops_count();
    out->present = out->entries > 0;
    struct stat st;
    if (out->present && stat(SVC_ADSB_DB_PATH, &st) == 0) {
        out->bytes = (uint32_t)st.st_size;
        /* Both files are the database, as far as the card is concerned. */
        struct stat ops;
        if (stat(SVC_ADSB_OPS_PATH, &ops) == 0) {
            out->bytes += (uint32_t)ops.st_size;
        }
        /* Before 2024 is a clock that was never set, not a date. */
        out->when = st.st_mtime > 1704067200 ? (int64_t)st.st_mtime : 0;
    }
}

bool svc_adsb_db_delete(void)
{
    if (s_running) {
        return false;
    }
    const bool ok = remove(SVC_ADSB_DB_PATH) == 0;
    os_save_remove(SVC_ADSB_DB_PATH); /* and what a cut left beside it */
    os_save_remove(SVC_ADSB_OPS_PATH);
    svc_adsb_db_changed();
    memset((void *)&s_job, 0, sizeof s_job);
    return ok;
}

bool svc_adsb_db_online(void)
{
    net_status_t st;
    svc_net_get(&st);
    return st.connected;
}

static void fail(svc_adsb_db_err_t e)
{
    s_job.err = e;
    s_job.state = SVC_ADSB_DB_FAILED;
}

/* --- records to the card --------------------------------------------------- */

typedef struct {
    FILE *f;
    uint8_t buf[8192];
    size_t used;
} writer_t;

static bool w_flush(writer_t *w)
{
    if (!w->used) {
        return true;
    }
    const bool ok = fwrite(w->buf, 1, w->used, w->f) == w->used;
    w->used = 0;
    return ok;
}

static bool w_put(writer_t *w, const uint8_t *rec, size_t n)
{
    if (w->used + n > sizeof w->buf && !w_flush(w)) {
        return false;
    }
    memcpy(w->buf + w->used, rec, n);
    w->used += n;
    return true;
}

static bool emit(void *ctx, const uint8_t rec[ADSB_DB_RECORD])
{
    return w_put(ctx, rec, ADSB_DB_RECORD);
}

static bool emit_op(void *ctx, const uint8_t rec[ADSB_OPS_RECORD])
{
    return w_put(ctx, rec, ADSB_OPS_RECORD);
}

/* --- the inflater, one per platform ---------------------------------------- */

typedef struct {
#ifdef ESP_PLATFORM
    tinfl_decompressor *d;
    size_t ofs;
#else
    z_stream z;
#endif
    uint8_t *win;
} inflater_t;

static bool inf_init(inflater_t *s)
{
    memset(s, 0, sizeof *s);
    s->win = ext_alloc(WINDOW);
    if (!s->win) {
        return false;
    }
#ifdef ESP_PLATFORM
    s->d = ext_alloc(sizeof *s->d);
    if (!s->d) {
        return false;
    }
    tinfl_init(s->d);
    return true;
#else
    return inflateInit2(&s->z, -MAX_WBITS) == Z_OK;      /* raw DEFLATE */
#endif
}

static void inf_end(inflater_t *s)
{
#ifdef ESP_PLATFORM
    free(s->d);
#else
    inflateEnd(&s->z);
#endif
    free(s->win);
}

/* Inflate `n` bytes into the builder. 1 more wanted, 0 at the end of the
 * stream, -1 on corrupt data or a write error. */
static int inf_feed(inflater_t *s, const uint8_t *in, size_t n, adsb_db_builder_t *b)
{
#ifdef ESP_PLATFORM
    size_t pos = 0;
    for (;;) {
        size_t in_n = n - pos;
        size_t out_n = WINDOW - s->ofs;
        const tinfl_status st = tinfl_decompress(
            s->d, in + pos, &in_n, s->win, s->win + s->ofs, &out_n, TINFL_FLAG_HAS_MORE_INPUT);
        pos += in_n;
        if (out_n && !adsb_db_builder_feed(b, (const char *)s->win + s->ofs, out_n)) {
            return -1;
        }
        s->ofs = (s->ofs + out_n) & (WINDOW - 1);
        if (st == TINFL_STATUS_DONE) {
            return 0;
        }
        if (st < 0) {
            return -1;
        }
        if (st == TINFL_STATUS_NEEDS_MORE_INPUT && pos >= n) {
            return 1;
        }
        if (!in_n && !out_n) {
            return st == TINFL_STATUS_NEEDS_MORE_INPUT ? 1 : -1;
        }
    }
#else
    s->z.next_in = (Bytef *)in;
    s->z.avail_in = (uInt)n;
    for (;;) {
        s->z.next_out = s->win;
        s->z.avail_out = WINDOW;
        const int st = inflate(&s->z, Z_NO_FLUSH);
        const size_t out_n = WINDOW - s->z.avail_out;
        if (out_n && !adsb_db_builder_feed(b, (const char *)s->win, out_n)) {
            return -1;
        }
        if (st == Z_STREAM_END) {
            return 0;
        }
        if (st != Z_OK && st != Z_BUF_ERROR) {
            return -1;
        }
        if (s->z.avail_in == 0 && out_n < WINDOW) {
            return 1;
        }
    }
#endif
}

/* --- the job ------------------------------------------------------------- */

/* The aircraft: aircraft.csv.gz -> aircraft.bin. 0-95 % of the bar. */
/* GET `url` with the headers read. *c is set whenever a client exists, so the
 * caller can clean it up; false after fail() has said why. */
static bool http_get(const char *url, esp_http_client_handle_t *c, int64_t *len)
{
    const esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 30000,
#ifdef ESP_PLATFORM
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = CHUNK,
#endif
        .user_agent = "aether-adsb-db/1.0",
    };
    *c = esp_http_client_init(&cfg);
    if (!*c) {
        fail(SVC_ADSB_DB_ERR_MEMORY);
        return false;
    }
    if (esp_http_client_open(*c, 0) != ESP_OK) {
        fail(SVC_ADSB_DB_ERR_HTTP);
        return false;
    }
    *len = esp_http_client_fetch_headers(*c);
    const int status = esp_http_client_get_status_code(*c);
    if (status != 200) {
        LOGW("HTTP %d", status);
        fail(SVC_ADSB_DB_ERR_HTTP);
        return false;
    }
    return true;
}
/* The temporary file, with a header that says it holds nothing yet. */
static bool tmp_open(writer_t *w, const char *tmp, const uint8_t *header)
{
    w->f = fopen(tmp, "wb");
    if (!w->f) {
        fail(SVC_ADSB_DB_ERR_NO_CARD);
        return false;
    }
    if (fwrite(header, 1, ADSB_DB_HEADER, w->f) != ADSB_DB_HEADER) {
        fail(SVC_ADSB_DB_ERR_WRITE);
        return false;
    }
    return true;
}
/* Write the final header, close, and move the file into place. */
static bool tmp_commit(writer_t *w, const uint8_t *header, const char *tmp, const char *path)
{
    const bool written =
        fseek(w->f, 0, SEEK_SET) == 0 && fwrite(header, 1, ADSB_DB_HEADER, w->f) == ADSB_DB_HEADER;
    const bool closed = fclose(w->f) == 0;
    w->f = NULL;
    if (!written || !closed) {
        fail(SVC_ADSB_DB_ERR_WRITE);
        return false;
    }
    if (!os_save_replace(tmp, path)) {
        fail(SVC_ADSB_DB_ERR_WRITE);
        return false;
    }
    return true;
}
/* One read of the body: >0 bytes, 0 at the end, -1 cancelled or failed. */
static int body_read(esp_http_client_handle_t c, uint8_t *buf)
{
    if (s_cancel) {
        s_job.state = SVC_ADSB_DB_CANCELLED;
        return -1;
    }
    const int n = esp_http_client_read(c, (char *)buf, CHUNK);
    if (n < 0) {
        fail(SVC_ADSB_DB_ERR_HTTP);
        return -1;
    }
    s_job.bytes += (uint32_t)n;
    return n;
}
typedef struct {
    uint8_t head[512];
    size_t head_n;
    long skip;
    int64_t win_at;
    uint32_t win_bytes;
} download_t;
/* A rate over the last second, as Manufacturers shows it: a stall reads as a
 * stall instead of being averaged away. */
static void rate_update(download_t *d, int n)
{
    if (s_job.total) {
        s_job.pct = (int)((uint64_t)s_job.bytes * 95u / s_job.total);
    }
    d->win_bytes += (uint32_t)n;
    const int64_t t = now_ms();
    if (t - d->win_at < 1000) {
        return;
    }
    s_job.rate_bps = (uint32_t)((int64_t)d->win_bytes * 1000 / (t - d->win_at));
    d->win_at = t;
    d->win_bytes = 0;
    s_job.eta_s =
        (s_job.total && s_job.rate_bps) ? (int32_t)((s_job.total - s_job.bytes) / s_job.rate_bps) : -1;
}
/* The gzip header first: it is small, but may straddle two reads. Moves *p
 * and *pn past it; 0 while it is still arriving, -1 when it is not gzip. */
static int gzip_skip(download_t *d, const uint8_t **p, size_t *pn)
{
    if (d->skip > 0) {
        return 1;
    }
    const size_t take = *pn < sizeof d->head - d->head_n ? *pn : sizeof d->head - d->head_n;
    memcpy(d->head + d->head_n, *p, take);
    d->head_n += take;
    d->skip = adsb_gzip_header_len(d->head, d->head_n);
    if (d->skip < 0 || (d->skip == 0 && d->head_n == sizeof d->head)) {
        fail(SVC_ADSB_DB_ERR_FORMAT);
        return -1;
    }
    if (d->skip == 0) {
        return 0;
    }
    /* What followed the header in this read is the start of the data. */
    const size_t before = d->head_n - take;
    *p += (size_t)d->skip - before;
    *pn -= (size_t)d->skip - before;
    return 1;
}
/* The whole body through the inflater into the builder. *more is the
 * inflater's last answer: 0 once the stream ended. */
static bool aircraft_stream(
    esp_http_client_handle_t c, uint8_t *buf, inflater_t *inf, adsb_db_builder_t *b, int *more)
{
    static download_t d;
    d = (download_t){.win_at = now_ms()};
    *more = 1;
    s_job.eta_s = -1;
    for (;;) {
        const int n = body_read(c, buf);
        if (n <= 0) {
            return n == 0;
        }
        rate_update(&d, n);
        const uint8_t *p = buf;
        size_t pn = (size_t)n;
        const int gz = gzip_skip(&d, &p, &pn);
        if (gz < 0) {
            return false;
        }
        if (gz && *more == 1 && pn) {
            *more = inf_feed(inf, p, pn, b);
            if (*more < 0) {
                fail(b->failed ? SVC_ADSB_DB_ERR_WRITE : SVC_ADSB_DB_ERR_FORMAT);
                return false;
            }
        }
        s_job.entries = b->rows;
    }
}
static bool aircraft_import(
    writer_t *w, adsb_db_builder_t *b, uint8_t *buf, inflater_t *inf, esp_http_client_handle_t *c)
{
    uint8_t header[ADSB_DB_HEADER];
    adsb_db_header(header, 0);
    if (!tmp_open(w, DB_TMP, header)) {
        return false;
    }
    adsb_db_builder_init(b, emit, w);
    int64_t len = 0;
    if (!http_get(SVC_ADSB_DB_URL, c, &len)) {
        return false;
    }
    s_job.total = len > 0 ? (uint32_t)len : 0;
    s_job.state = SVC_ADSB_DB_DOWNLOADING;
    int more;
    if (!aircraft_stream(*c, buf, inf, b, &more)) {
        return false;
    }
    if (more != 0 || !adsb_db_builder_finish(b) || !w_flush(w)) {
        fail(more != 0 ? SVC_ADSB_DB_ERR_FORMAT : SVC_ADSB_DB_ERR_WRITE);
        return false;
    }
    /* Fewer than this is not the database, whatever it was. */
    if (b->rows < 100000) {
        fail(SVC_ADSB_DB_ERR_FORMAT);
        return false;
    }
    adsb_db_header(header, b->rows);
    if (!tmp_commit(w, header, DB_TMP, SVC_ADSB_DB_PATH)) {
        return false;
    }
    s_job.entries = b->rows;
    svc_adsb_db_changed();
    LOGI("%lu aircraft written (%lu rows skipped)", (unsigned long)b->rows, (unsigned long)b->skipped);
    return true;
}
static void http_close(esp_http_client_handle_t c)
{
    if (c) {
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
    }
}
static bool run_aircraft(void)
{
    writer_t *w = ext_alloc(sizeof *w);
    adsb_db_builder_t *b = ext_alloc(sizeof *b);
    uint8_t *buf = ext_alloc(CHUNK);
    inflater_t inf;
    const bool inf_ok = inf_init(&inf);
    esp_http_client_handle_t c = NULL;
    bool ok = false;
    if (!w || !b || !buf || !inf_ok) {
        fail(SVC_ADSB_DB_ERR_MEMORY);
    } else {
        ok = aircraft_import(w, b, buf, &inf, &c);
    }
    http_close(c);
    if (w && w->f) {
        fclose(w->f);
    }
    if (!ok) {
        remove(DB_TMP);
    }
    if (inf_ok) {
        inf_end(&inf);
    }
    free(w);
    free(b);
    free(buf);
    return ok;
}

/* The airlines: operators.json -> operators.bin, 330 KB of plain JSON.
 * 95-100 % of the bar. */
static bool operators_import(writer_t *w, adsb_ops_builder_t *b, uint8_t *buf, esp_http_client_handle_t *c)
{
    uint8_t header[ADSB_DB_HEADER];
    adsb_ops_header(header, 0);
    if (!tmp_open(w, OPS_TMP, header)) {
        return false;
    }
    adsb_ops_builder_init(b, emit_op, w);
    int64_t len = 0;
    if (!http_get(SVC_ADSB_OPS_URL, c, &len)) {
        return false;
    }
    s_job.state = SVC_ADSB_DB_OPERATORS;
    s_job.bytes = 0;
    s_job.total = len > 0 ? (uint32_t)len : 0;
    s_job.eta_s = -1;
    for (int n; (n = body_read(*c, buf)) != 0;) {
        if (n < 0) {
            return false;
        }
        if (s_job.total) {
            s_job.pct = 95 + (int)((uint64_t)s_job.bytes * 4u / s_job.total);
        }
        if (!adsb_ops_builder_feed(b, (const char *)buf, (size_t)n)) {
            fail(b->failed ? SVC_ADSB_DB_ERR_WRITE : SVC_ADSB_DB_ERR_FORMAT);
            return false;
        }
        s_job.operators = b->rows;
    }
    if (!w_flush(w)) {
        fail(SVC_ADSB_DB_ERR_WRITE);
        return false;
    }
    /* Fewer than this is not the table, whatever it was. */
    if (b->rows < 1000) {
        fail(SVC_ADSB_DB_ERR_FORMAT);
        return false;
    }
    adsb_ops_header(header, b->rows);
    if (!tmp_commit(w, header, OPS_TMP, SVC_ADSB_OPS_PATH)) {
        return false;
    }
    s_job.operators = b->rows;
    svc_adsb_db_changed();
    LOGI("%lu airlines written (%lu keys skipped)", (unsigned long)b->rows, (unsigned long)b->skipped);
    return true;
}
static bool run_operators(void)
{
    writer_t *w = ext_alloc(sizeof *w);
    adsb_ops_builder_t *b = ext_alloc(sizeof *b);
    uint8_t *buf = ext_alloc(CHUNK);
    esp_http_client_handle_t c = NULL;
    bool ok = false;
    if (!w || !b || !buf) {
        fail(SVC_ADSB_DB_ERR_MEMORY);
    } else {
        ok = operators_import(w, b, buf, &c);
    }
    http_close(c);
    if (w && w->f) {
        fclose(w->f);
    }
    if (!ok) {
        remove(OPS_TMP);
    }
    free(w);
    free(b);
    free(buf);
    return ok;
}

static void run(void)
{
    s_job.state = SVC_ADSB_DB_CHECKING;
    if (!svc_adsb_db_online()) {
        fail(SVC_ADSB_DB_ERR_OFFLINE);
        return;
    }
    if (mkdir(DB_DIR, 0755) != 0 && errno != EEXIST) {
        fail(SVC_ADSB_DB_ERR_NO_CARD);
        return;
    }
    if (!run_aircraft() || !run_operators()) {
        return;
    }
    s_job.pct = 100;
    s_job.state = SVC_ADSB_DB_DONE;
}

#ifdef ESP_PLATFORM
static void worker(void *arg)
{
    (void)arg;
    run();
    s_running = false;
    vTaskDelete(NULL);
}
#else
static void *worker(void *arg)
{
    (void)arg;
    run();
    s_running = false;
    return NULL;
}
#endif

bool svc_adsb_db_download(void)
{
    if (s_running) {
        return true;
    }
    memset((void *)&s_job, 0, sizeof s_job);
    s_job.state = SVC_ADSB_DB_CHECKING;
    s_job.eta_s = -1;
    s_cancel = false;
    s_running = true;
#ifdef ESP_PLATFORM
    if (xTaskCreate(worker, "adsb_db", 8192, NULL, 3, NULL) != pdPASS) {
        s_running = false;
        fail(SVC_ADSB_DB_ERR_MEMORY);
        return false;
    }
#else
    pthread_t t;
    if (pthread_create(&t, NULL, worker, NULL) != 0) {
        s_running = false;
        fail(SVC_ADSB_DB_ERR_MEMORY);
        return false;
    }
    pthread_detach(t);
#endif
    return true;
}
