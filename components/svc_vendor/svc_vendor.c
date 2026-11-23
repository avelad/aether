#include "svc_vendor.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_vfs_fat.h"
#include "os_storage.h"
#include "svc_net.h"
#include "vendor_build.h"
#include "vendor_db.h"

static const char *TAG = "svc_vendor";

/* THE SAME TWO URLS THE HOST TOOL USES, and they belong in one place -- two
 * copies of a URL is two things to update when a registry moves house. They are
 * repeated here rather than shared because tools/build-vendor-db.sh is shell
 * and this is C; the comment in each points at the other. */
#define OUI_URL "https://standards-oui.ieee.org/oui/oui.csv"
#define SIG_URL                                            \
    "https://bitbucket.org/bluetooth-SIG/public/raw/HEAD/" \
    "assigned_numbers/company_identifiers/company_identifiers.yaml"

/* WHERE THE RECORD OF THE UPDATE LIVES. Not the files' timestamps: FAT keeps
 * them only as well as the clock was set when the file was written, and a
 * screen that says "last updated" needs an answer it can trust. This also carries the counts, so the screen
 * can say "40,081 manufacturers" without opening a 768 KB file. */
#define META_PATH  VENDOR_DB_DIR "/vendor.meta"
#define META_MAGIC 0x444D4541u          /* "AEMD" */

typedef struct {
    uint32_t magic;
    uint32_t version;
    int64_t when;                      /* epoch seconds; 0 = clock was not set */
    uint32_t oui_entries, company_entries;
    uint32_t bytes;
} meta_t;

/* HOW BIG THE JOB IS ALLOWED TO GET, decided here rather than discovered.
 *
 * IEEE has about 40,000 assignments and adds a few hundred a month; the SIG
 * has about 4,000. The headroom is years, and the point of
 * a fixed bound is that a registry which doubles overnight makes this refuse
 * loudly instead of exhausting the heap two thirds of the way through. */
#define OUI_MAX_ENTRIES     70000u
#define OUI_BLOB_BYTES      (1536u * 1024u)
#define COMPANY_MAX_ENTRIES 16000u
#define COMPANY_BLOB_BYTES  (384u * 1024u)

/* A read at a time off the socket. Bigger is fewer syscalls and this is four
 * megabytes; smaller would be four thousand round trips. */
#define CHUNK 4096

/* The OUI registry is about 95 % of the bytes, so the progress bar is mostly
 * it, and saying so beats a bar that sits at 0 and then jumps. */
#define OUI_SHARE 90

static vendor_job_t s_job;
static volatile bool s_cancel;
static volatile bool s_busy;

/* PSRAM, ALWAYS. The working set is about three megabytes and the internal heap
 * is the one everything else on this device is competing for -- see
 * CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL in sdkconfig.defaults for what happened
 * the last time something large landed in it by default. */
static void *ext_alloc(size_t n)
{
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
}
static void ext_free(void *p)
{
    heap_caps_free(p);
}

/* ------------------------------------------------------------------ files
 *
 * THE TABLES LIVE ON THE microSD (vendor_db.h), so these are plain stdio on
 * FAT. A write goes to `<path>.tmp` and is renamed over the old file once it
 * is complete: FAT will not rename onto an existing name, so the old one is
 * removed first, and a power cut in that instant leaves no table rather than
 * half of one -- which reads as "not installed", never as wrong names. */

static int file_read(const char *path, void *buf, size_t len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return -1;
    }
    const size_t n = fread(buf, 1, len, f);
    fclose(f);
    return (int)n;
}

static bool file_write(const char *path, const void *data, size_t len)
{
    if (!os_storage_ensure_parent(path)) {
        return false;
    }
    char tmp[64];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (f == NULL) {
        return false;
    }
    const size_t w = fwrite(data, 1, len, f);
    const bool ok = (fclose(f) == 0) && (w == len);
    if (!ok) {
        remove(tmp);
        return false;
    }
    remove(path);
    return rename(tmp, path) == 0;
}

/* Free bytes on the card, or 0 with no card. */
static uint64_t card_free(void)
{
    uint64_t total = 0;
    uint64_t freeb = 0;
    if (esp_vfs_fat_info(OS_SD_ROOT, &total, &freeb) != ESP_OK) {
        return 0;
    }
    return freeb;
}

/* ------------------------------------------------------------------- meta */

static void meta_read(vendor_installed_t *out)
{
    memset(out, 0, sizeof *out);

    struct stat sb;
    out->present = (stat(VENDOR_DB_OUI_PATH, &sb) == 0);
    if (!out->present) {
        return;
    }
    out->bytes = (uint32_t)sb.st_size;
    if (stat(VENDOR_DB_COMPANY_PATH, &sb) == 0) {
        out->bytes += (uint32_t)sb.st_size;
    }

    meta_t m;
    /* MISSING IS NOT BROKEN. Tables copied onto the card from a computer (or
     * built by tools/build-vendor-db.sh) come with no record of when. "Present,
     * date unknown" is the truth and the screen says exactly that. */
    if (file_read(META_PATH, &m, sizeof m) != (int)sizeof m) {
        return;
    }
    if (m.magic != META_MAGIC) {
        return;
    }
    out->when = (time_t)m.when;
    out->oui_entries = m.oui_entries;
    out->company_entries = m.company_entries;
}

static void meta_write(uint32_t oui, uint32_t company, uint32_t bytes)
{
    const meta_t m = {
        .magic = META_MAGIC,
        .version = 1,
        .when = (int64_t)time(NULL),
        .oui_entries = oui,
        .company_entries = company,
        .bytes = bytes,
    };
    file_write(META_PATH, &m, sizeof m);
}

/* ------------------------------------------------------------- downloading */

static void fail(vendor_err_t e)
{
    s_job.err = e;
    s_job.state = VENDOR_FAILED;
}

/* Streams `url` into `b`. The builder is fed as bytes arrive and the file is
 * never held whole: four megabytes of CSV would be four megabytes of PSRAM for
 * no reason, and the parse does not need to look backwards. */
static bool download(const char *url, vendor_build_t *b, int pct_from, int pct_to)
{
    const esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 30000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        /* IEEE ANSWERS THE DEFAULT AGENT WITH 418. The host tool learned this
         * the same way; saying who we are is not politeness here, it is the
         * difference between a download and a teapot. */
        .user_agent = "aether-fetch-vendor-db/1.0 (+https://github.com/)",
        .buffer_size = CHUNK,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (c == NULL) {
        fail(VENDOR_ERR_MEMORY);
        return false;
    }

    bool ok = false;
    uint8_t *buf = ext_alloc(CHUNK);
    if (buf == NULL) {
        esp_http_client_cleanup(c);
        fail(VENDOR_ERR_MEMORY);
        return false;
    }

    if (esp_http_client_open(c, 0) != ESP_OK) {
        ESP_LOGW(TAG, "could not open %s", url);
        fail(VENDOR_ERR_HTTP);
        goto out;
    }
    const int64_t len = esp_http_client_fetch_headers(c);
    const int status = esp_http_client_get_status_code(c);
    if (status != 200) {
        ESP_LOGW(TAG, "HTTP %d for %s", status, url);
        fail(VENDOR_ERR_HTTP);
        goto out;
    }

    s_job.bytes = 0;
    s_job.total = (len > 0) ? (uint32_t)len : 0;
    s_job.rate_bps = 0;
    s_job.eta_s = -1;

    /* A RATE OVER THE LAST SECOND, NOT SINCE THE START. An average over the
     * whole download keeps climbing out of a slow patch long after the slow
     * patch, so it is exactly wrong when somebody is watching to find out
     * whether it has stalled. */
    int64_t win_at = esp_timer_get_time();
    uint32_t win_bytes = 0;

    for (;;) {
        if (s_cancel) {
            s_job.state = VENDOR_CANCELLED;
            goto out;
        }
        const int n = esp_http_client_read(c, (char *)buf, CHUNK);
        if (n < 0) {
            fail(VENDOR_ERR_HTTP);
            goto out;
        }
        if (n == 0) {
            break;
        }
        vendor_build_feed(b, buf, (size_t)n);
        s_job.bytes += (uint32_t)n;
        win_bytes += (uint32_t)n;

        const int64_t now = esp_timer_get_time();
        const int64_t dt = now - win_at;
        if (dt >= 1000LL * 1000) {
            s_job.rate_bps = (uint32_t)((int64_t)win_bytes * 1000000 / dt);
            win_at = now;
            win_bytes = 0;
            /* Only with a content-length, and only once there is a rate: an
             * estimate from no numbers is a number somebody will believe. */
            s_job.eta_s = (len > 0 && s_job.rate_bps > 0)
                              ? (int32_t)(((uint32_t)len - s_job.bytes) / s_job.rate_bps)
                              : -1;
        }
        /* A CONTENT-LENGTH IS A COURTESY, not a guarantee: a chunked response
         * gives -1 and the bar would sit still for four megabytes. Without one
         * it creeps towards the end of its share and never reaches it, which
         * is at least honest about not knowing. */
        if (len > 0) {
            s_job.pct = pct_from + (int)((int64_t)(pct_to - pct_from) * s_job.bytes / len);
        } else if (s_job.pct < pct_to - 1) {
            s_job.pct =
                pct_from + (pct_to - pct_from) * (int)(s_job.bytes >> 16) / (int)((s_job.bytes >> 16) + 32);
        }
    }
    vendor_build_end(b);
    ok = true;

out:
    ext_free(buf);
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return ok;
}

/* Builds one table and writes it. The image is laid out in PSRAM and handed to
 * file_write(), which writes a temporary file and renames it -- so a vendor
 * file is never cut in the middle. One cut short would not fail to open; its
 * index would point into nothing. */
static bool build_one(const char *url, const char *path, vendor_build_kind_t kind, uint32_t max_entries,
    size_t blob_bytes, int pct_from, int pct_to, uint32_t *entries_out)
{
    vendor_build_t *b = vendor_build_begin(kind, max_entries, blob_bytes, ext_alloc, ext_free);
    if (b == NULL) {
        fail(VENDOR_ERR_MEMORY);
        return false;
    }

    bool ok = false;
    if (!download(url, b, pct_from, pct_to)) {
        goto out;
    }

    const uint32_t n = vendor_build_count(b);
    ESP_LOGI(TAG, "%s: %u entries, %u rows refused", path, (unsigned)n, (unsigned)vendor_build_skipped(b));
    /* NOTHING PARSED MEANS THE FORMAT MOVED, and it is worth its own error:
     * retrying will not help, and an empty table installed over a good one
     * would be the update making things worse. The host tool exits on the same
     * condition for the same reason. */
    if (n == 0) {
        fail(VENDOR_ERR_FORMAT);
        goto out;
    }

    const size_t size = vendor_build_size(b);
    const uint64_t room = card_free();
    if ((uint64_t)size + 65536u > room) {
        /* +64 KB: a cluster or two of slack for the temporary copy, which
         * exists beside the old file until the rename. */
        ESP_LOGE(TAG, "%s needs %u bytes, %llu free", path, (unsigned)size, (unsigned long long)room);
        fail(VENDOR_ERR_SPACE);
        goto out;
    }

    uint8_t *img = ext_alloc(size);
    if (img == NULL) {
        fail(VENDOR_ERR_MEMORY);
        goto out;
    }
    const size_t wrote = vendor_build_finish(b, img, size);
    ok = (wrote > 0) && file_write(path, img, wrote);
    ext_free(img);
    if (!ok) {
        fail(VENDOR_ERR_WRITE);
    } else if (entries_out) {
        *entries_out = n;
    }

out:
    vendor_build_free(b);
    return ok;
}

static void worker(void *arg)
{
    (void)arg;

    uint32_t oui = 0;
    uint32_t company = 0;

    s_job.state = VENDOR_FETCH_OUI;
    if (!build_one(OUI_URL, VENDOR_DB_OUI_PATH, VENDOR_BUILD_OUI, OUI_MAX_ENTRIES, OUI_BLOB_BYTES, 0,
            OUI_SHARE, &oui)) {
        goto done;
    }
    s_job.oui_entries = oui;

    s_job.state = VENDOR_FETCH_COMPANY;
    if (!build_one(SIG_URL, VENDOR_DB_COMPANY_PATH, VENDOR_BUILD_COMPANY, COMPANY_MAX_ENTRIES,
            COMPANY_BLOB_BYTES, OUI_SHARE, 99, &company)) {
        goto done;
    }
    s_job.company_entries = company;

    s_job.state = VENDOR_WRITING;
    {
        vendor_installed_t inst;
        meta_read(&inst);
        meta_write(oui, company, inst.bytes);
    }

    /* The reader caches what it found at boot -- including that it found
     * nothing. Without this a device that had no tables still has none as far
     * as every screen is concerned until it is restarted. */
    vendor_db_init();

    s_job.pct = 100;
    s_job.state = VENDOR_DONE;
    ESP_LOGI(TAG, "installed: %u manufacturers, %u companies", (unsigned)oui, (unsigned)company);

done:
    s_busy = false;
    s_cancel = false;
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------- API */

void svc_vendor_init(void)
{
    memset(&s_job, 0, sizeof s_job);
}

bool svc_vendor_update(void)
{
    if (s_busy) {
        return false;
    }

    memset(&s_job, 0, sizeof s_job);
    s_job.state = VENDOR_CHECKING;

    /* ASKED BEFORE THE FOUR MEGABYTES, not discovered during them. A device
     * that has never had an address would otherwise spend a thirty-second
     * timeout to say the same thing, and say it as "HTTP failed". */
    net_status_t net;
    svc_net_get(&net);
    if (!net.connected) {
        fail(VENDOR_ERR_OFFLINE);
        return false;
    }
    if (!os_storage_ensure(VENDOR_DB_DIR)) {
        fail(VENDOR_ERR_NO_CARD);
        return false;
    }

    s_busy = true;
    s_cancel = false;
    /* 6 KB: the deepest this goes is mbedTLS's TLS handshake, which is not a
     * shallow call chain, and the parse under it. */
    if (xTaskCreate(worker, "vendordb", 6144, NULL, 3, NULL) != pdPASS) {
        s_busy = false;
        fail(VENDOR_ERR_MEMORY);
        return false;
    }
    return true;
}

void svc_vendor_cancel(void)
{
    if (s_busy) {
        s_cancel = true;
    }
}

void svc_vendor_job(vendor_job_t *out)
{
    if (out) {
        *out = s_job;
    }
}
bool svc_vendor_busy(void)
{
    return s_busy;
}

bool svc_vendor_delete(void)
{
    if (s_busy) {
        return false;
    }
    const bool a = remove(VENDOR_DB_OUI_PATH) == 0;
    const bool b = remove(VENDOR_DB_COMPANY_PATH) == 0;
    remove(META_PATH);
    vendor_db_init();                   /* forget what it cached */
    memset(&s_job, 0, sizeof s_job);
    return a || b;
}

void svc_vendor_installed(vendor_installed_t *out)
{
    if (out) {
        meta_read(out);
    }
}
