/*
 * The vendor tables, on a machine with no esp_http_client.
 *
 * WHAT THE SCREEN NEEDS FROM THE SERVICE is not the transport: it is a sequence
 * of states — checking, downloading two files with a byte count and a
 * percentage, saving, and either a date or a reason it failed. All of those are
 * reproducible here, and they are the part a person sees. Same argument as
 * coproc_stub.c, which stands in for the SDIO link for the same reason.
 *
 * WHAT THIS CANNOT CHECK is the part that broke on real registries: IEEE's
 * quoting, the SIG's YAML, the truncation of a name whose last character is
 * three bytes long. None of that is stubbed, because none of it lives in the
 * service — it is vendor_build.c, which is pure, which the host tests hammer,
 * and which tools/build-vendor-db.sh compiles and runs on this very machine.
 *
 * The presence and the counts are read from the real files on the simulated
 * card (sim/sdcard/vendors), so a
 * simulator that has run that script shows what it actually has.
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "svc_vendor.h"
#include "vendor_db.h"

#define META_PATH  VENDOR_DB_DIR "/vendor.meta"
#define META_MAGIC 0x444D4541u

typedef struct {
    uint32_t magic, version;
    int64_t when;
    uint32_t oui_entries, company_entries, bytes;
} meta_t;

static int meta_load(void *buf, size_t len)
{
    FILE *f = fopen(META_PATH, "rb");
    if (!f) {
        return -1;
    }
    const size_t n = fread(buf, 1, len, f);
    fclose(f);
    return (int)n;
}

static void meta_save(const void *buf, size_t len)
{
    FILE *f = fopen(META_PATH, "wb");
    if (!f) {
        return;
    }
    fwrite(buf, 1, len, f);
    fclose(f);
}

static vendor_job_t s_job;
static volatile bool s_busy, s_cancel;

/* The header vendor_db.c reads: magic, version, kind, count, names offset. The
 * count is four bytes in at offset 8, and reading it is how this reports what
 * is on disk without a meta file — which is what a card filled by
 * tools/build-vendor-db.sh looks like. */
static uint32_t entries_in(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 0;
    }
    uint8_t h[16];
    const size_t n = fread(h, 1, sizeof h, f);
    fclose(f);
    if (n != sizeof h) {
        return 0;
    }
    uint32_t magic, count;
    memcpy(&magic, h, 4);
    memcpy(&count, h + 8, 4);
    return (magic == 0x44564541u) ? count : 0;
}

static long size_of(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 0;
    }
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fclose(f);
    return n;
}

void svc_vendor_init(void)
{
    memset(&s_job, 0, sizeof s_job);
}

void svc_vendor_installed(vendor_installed_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    out->oui_entries = entries_in(VENDOR_DB_OUI_PATH);
    out->present = out->oui_entries > 0;
    if (!out->present) {
        return;
    }
    out->company_entries = entries_in(VENDOR_DB_COMPANY_PATH);
    out->bytes = (uint32_t)(size_of(VENDOR_DB_OUI_PATH) + size_of(VENDOR_DB_COMPANY_PATH));

    meta_t m;
    if (meta_load(&m, sizeof m) == (int)sizeof m && m.magic == META_MAGIC) {
        out->when = (time_t)m.when;
    }
    /* No meta means present and undated, which is exactly what a card filled
     * by the build script looks like and a state the screen must handle. */
}

static void worker(void *arg)
{
    (void)arg;
    /* Paced like a download rather than a loop, for the same reason
     * coproc_stub.c is: every state between "start" and "done" has to be
     * long enough to photograph. Roughly four megabytes at a plausible rate. */
    static const struct {
        vendor_state_t st;
        int from, to;
        uint32_t bytes;
    } PHASE[] = {
        {VENDOR_CHECKING, 0, 2, 0},
        {VENDOR_FETCH_OUI, 2, 90, 3830836},
        {VENDOR_FETCH_COMPANY, 90, 99, 209204},
        {VENDOR_WRITING, 99, 100, 0},
    };

    for (size_t p = 0; p < sizeof PHASE / sizeof PHASE[0]; p++) {
        s_job.state = PHASE[p].st;
        s_job.bytes = 0;
        for (int step = 0; step <= 20; step++) {
            if (s_cancel) {
                s_job.state = VENDOR_CANCELLED;
                goto done;
            }
            s_job.pct = PHASE[p].from + (PHASE[p].to - PHASE[p].from) * step / 20;
            s_job.bytes = PHASE[p].bytes * (uint32_t)step / 20u;
            usleep(60 * 1000);
        }
    }

    s_job.oui_entries = entries_in(VENDOR_DB_OUI_PATH);
    s_job.company_entries = entries_in(VENDOR_DB_COMPANY_PATH);
    /* THE TABLES ARE NOT INVENTED. Nothing here can produce a real one, so the
     * stub dates whatever is already on the card rather than writing a file
     * full of nothing — a simulator showing 40,081 manufacturers it does not
     * have would be the one lie this is not allowed to tell. */
    if (s_job.oui_entries) {
        const meta_t m = {
            .magic = META_MAGIC,
            .version = 1,
            .when = (int64_t)time(NULL),
            .oui_entries = s_job.oui_entries,
            .company_entries = s_job.company_entries,
            .bytes = (uint32_t)(size_of(VENDOR_DB_OUI_PATH) + size_of(VENDOR_DB_COMPANY_PATH)),
        };
        meta_save(&m, sizeof m);
        s_job.state = VENDOR_DONE;
    } else {
        /* Nothing on the card: run tools/build-vendor-db.sh. Reported as the
         * format error, which is the closest true thing. */
        s_job.err = VENDOR_ERR_FORMAT;
        s_job.state = VENDOR_FAILED;
    }
    vendor_db_init();

done:
    s_busy = false;
    s_cancel = false;
    vTaskDelete(NULL);
}

bool svc_vendor_update(void)
{
    if (s_busy) {
        return false;
    }
    memset(&s_job, 0, sizeof s_job);
    s_busy = true;
    s_cancel = false;
    xTaskCreate(worker, "vendordb", 8192, NULL, 3, NULL);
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
    vendor_db_init();
    memset(&s_job, 0, sizeof s_job);
    return a || b;
}
