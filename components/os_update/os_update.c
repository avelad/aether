/*
 * os_update — see os_update.h for what this owns and why.
 *
 * THE SHAPE: a worker task does anything that can take
 * longer than a frame (hashing a 5 MB file, writing flash, talking over the
 * link), it only ever writes the small volatile state below, and an LVGL timer
 * renders that state -- here, into the os_busy curtain. The timer belongs to
 * the LVGL timer list, not to a screen, so an install outlives the app that
 * started it and the curtain comes down when the install ends.
 */
#include "os_update.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "nvs.h"
#include "mbedtls/sha256.h"
#include "lvgl.h"

#include "aether_icons.h"
#include "board.h"
#include "coproc.h"
#include "os_busy.h"
#include "os_i18n.h"
#include "os_notify.h"
#include "os_ui.h"
#include "os_svc.h"
#include "svc_scan.h"

#if __has_include("hal/efuse_hal.h")
#include "hal/efuse_hal.h"
#define HAVE_EFUSE_HAL 1
#endif

#include "os_update_i18n_U.inc"

static const char *TAG = "os_update";

static const char *U(int id)
{
    const char *s = U_STR[os_i18n_lang()][id];
    return s ? s : U_STR[OS_LANG_EN][id];
}

/* --- persistent choices ----------------------------------------------------
 *
 * cp_pin     the co-processor was chosen by hand ("system only", or a
 *            co-processor image from the card): the boot sync leaves it alone.
 * after_sys  a combined install has just rebooted: the sync is step 2 of 2,
 *            and says so on the curtain.
 * cp_foreign the co-processor was last found running somebody else's firmware
 *            (V1's factory ESP-AT): the alert is posted at every boot, before
 *            the chip is even asked, until our firmware answers. */
#define NVS_NS "update"

static bool nvs_flag(const char *key)
{
    nvs_handle_t h;
    int32_t v = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    if (nvs_get_i32(h, key, &v) != ESP_OK) {
        v = 0;
    }
    nvs_close(h);
    return v != 0;
}

static void nvs_set_flag(const char *key, bool on)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "nvs: cannot record %s", key);
        return;
    }
    if (on) {
        nvs_set_i32(h, key, 1);
    } else {
        nvs_erase_key(h, key);
    }
    nvs_commit(h);
    nvs_close(h);
}

/* --- what this system is ---------------------------------------------------- */

static const uint8_t *s_carried;
static size_t s_carried_len;

#ifndef ESP_PLATFORM
/* The simulator has no image header; sim/update_stub.c describes a V1. */
const aether_fw_desc_t *os_update_sim_desc(void);
#endif

/* Our own descriptor, read from where the linker put it: straight after
 * esp_app_desc_t in the first DROM segment, which is where the image format
 * says it is and where esp_app_get_description() points. */
static const aether_fw_desc_t *running_desc(void)
{
#ifdef ESP_PLATFORM
    const aether_fw_desc_t *d =
        (const aether_fw_desc_t *)((const uint8_t *)esp_app_get_description() + sizeof(esp_app_desc_t));
    return d->magic == AETHER_FW_DESC_MAGIC ? d : NULL;
#else
    return os_update_sim_desc();
#endif
}

static void host_of(fw_host_t *h)
{
    const board_info_t *bi = board_info();
    switch (bi ? bi->target : BOARD_TARGET_T_DISPLAY_P4) {
    case BOARD_TARGET_T_DISPLAY_P4_V2:
        h->board = FW_BOARD_V2;
        break;
    case BOARD_TARGET_T_DISPLAY_P4_AIR:
        h->board = FW_BOARD_AIR;
        break;
    default:
        h->board = FW_BOARD_V1;
        break;
    }
    h->coproc_chip = h->board == FW_BOARD_V1 ? FW_CHIP_ESP32C6 : FW_CHIP_ESP32C5;
#ifdef HAVE_EFUSE_HAL
    h->chip_rev = (int)efuse_hal_chip_revision();
#else
    h->chip_rev = -1;
#endif
}

/* --- a co-processor that is not running our firmware -----------------------
 *
 * ONLY V1. Its C6 ships with LILYGO's ESP-AT slave, which enumerates on the
 * SDIO bus like ours and never answers rid_link -- and the P4 has no BOOT
 * line to replace it, so nothing here can fix it: it needs the one-time USB-TTL
 * flash in coproc/README.md. V2 and the AIR (C5) do not ship that way, and a
 * silent C5 there stays "not answering". */

static bool foreign_possible(void)
{
    fw_host_t h;
    host_of(&h);
    return h.board == FW_BOARD_V1;
}

#define FOREIGN_REF "cp_foreign"

static bool s_foreign_alerted;   /* once per boot */

/* From the worker, never the LVGL task: os_notify takes the UI lock. */
static void foreign_alert(void)
{
    /* The switches stay as chosen; the apps behind them close their doors. */
    os_radio_set_unusable(OS_RADIO_C6);
    if (s_foreign_alerted) {
        return;
    }
    s_foreign_alerted = true;
    ESP_LOGW(TAG, "alert posted: the co-processor is not running our firmware");
    os_notify_post_ref("updates", OS_NOTE_ALERT, U(U_FOREIGN_TITLE), U(U_FOREIGN_BODY), FOREIGN_REF);
}

static void foreign_clear(void)
{
    os_radio_set_unusable(0);
    if (!nvs_flag("cp_foreign")) {
        return;
    }
    nvs_set_flag("cp_foreign", false);
    os_notify_drop_ref("updates", FOREIGN_REF);
    ESP_LOGI(TAG, "co-processor answers with our firmware now; alert cleared");
}

/* The link is up and the chip would not say what it runs. True if that is
 * because it runs somebody else's firmware -- recorded and announced. */
static bool foreign_check(void)
{
    if (!foreign_possible()) {
        return false;
    }
    char hint[64];
    if (coproc_identify(hint, sizeof hint) != COPROC_FW_FOREIGN) {
        return false;
    }
    ESP_LOGE(TAG,
        "the co-processor runs firmware that is not Aether's%s%s%s; "
        "it must be flashed once by USB-TTL (coproc/README.md)",
        hint[0] ? " (\"" : "", hint, hint[0] ? "\")" : "");
    nvs_set_flag("cp_foreign", true);
    foreign_alert();
    return true;
}

void os_update_running(os_update_running_t *out)
{
    memset(out, 0, sizeof *out);
    const esp_app_desc_t *a = esp_app_get_description();
    fw_info_t *in = &out->info;
    in->kind = FW_KIND_SYSTEM;
    in->chip = FW_CHIP_ESP32P4;
    in->hash_appended = true;
    snprintf(in->version, sizeof in->version, "%s", a->version);
    snprintf(in->project, sizeof in->project, "%s", a->project_name);
    snprintf(in->date, sizeof in->date, "%s", a->date);
    snprintf(in->time, sizeof in->time, "%s", a->time);
#ifdef ESP_PLATFORM
    memcpy(in->elf_sha, a->app_elf_sha256, sizeof in->elf_sha);
#endif
    const aether_fw_desc_t *d = running_desc();
    if (d) {
        in->has_desc = true;
        in->desc = *d;
    }

    const esp_partition_t *p = esp_ota_get_running_partition();
    snprintf(out->slot, sizeof out->slot, "%s", p ? p->label : "?");
    host_of(&out->host);
}

/* --- the worker and the state it publishes ------------------------------- */

static volatile bool s_worker;     /* one at a time            */
static volatile os_update_op_t s_op;
static volatile os_update_phase_t s_phase;
static volatile int s_pct;
static volatile os_update_err_t s_err;

/* What the curtain names. Written before the phase that shows it. */
static char s_what[80];
static long s_what_size;
static os_update_via_t s_via; /* where the image comes from: what the warning says */
static bool s_step;          /* part of a two-step combined install */

static os_update_coproc_t s_cp;  /* written by the worker, copied out whole */
static uint8_t s_cp_sha[32];   /* what it runs, when it said */

static volatile bool s_borrowed;
static volatile bool s_release_wanted;
static lv_timer_t *s_tick;
static bool s_curtain;

/* The receiver may be starting from cold -- a 1.55 s power cycle, the
 * enumeration and the mode request, ~2.3 s measured on V1 -- before it looks at
 * a borrow at all. */
#define BORROW_MS 5000

static bool take_link(void)
{
    if (!s_borrowed) {
        s_borrowed = svc_scan_link_borrow(BORROW_MS);
    }
    return s_borrowed;
}

/* Hands the link back and lets the co-processor go if nobody wants it. Never
 * while a worker runs: a chip mid-write must not lose its power. */
static void give_link(void)
{
    if (s_borrowed) {
        s_borrowed = false;
        svc_scan_link_return();
    }
    /* A receiver that is "running" never takes back a chip that is not ours
     * (svc_scan's link_start refuses it), so nobody else would cut the rail. */
    if (!svc_scan_running() || coproc_foreign()) {
        if (coproc_foreign() && coproc_is_up()) {
            ESP_LOGW(TAG, "co-processor powered off: it is not running our firmware");
        }
        coproc_stop();
    }
}

static void on_progress(int pct)
{
    s_pct = pct;
}

/* How a worker body ends: the state it leaves behind. The body RETURNS after
 * this; the trampoline below is the only place a task deletes itself, so no
 * body relies on vTaskDelete() not returning. */
static void end(os_update_phase_t phase, os_update_err_t err)
{
    s_err = err;
    s_phase = phase;
}

static void trampoline(void *arg)
{
    ((void (*)(void))arg)();
    s_worker = false;
    vTaskDelete(NULL);
}

/* "5990546-dirty@ota_0" -> version and slot. */
static void read_coproc(void)
{
    char v[64];
    os_update_coproc_t cp = s_cp;
    cp.pinned = nvs_flag("cp_pin");
    if (!coproc_version(v, sizeof v)) {
        cp.state = foreign_check() ? OS_UPD_CP_FOREIGN : OS_UPD_CP_ABSENT;
        s_cp = cp;
        return;
    }
    foreign_clear();
    char *at = strchr(v, '@');
    if (at) {
        *at = '\0';
        snprintf(cp.slot, sizeof cp.slot, "%s", at + 1);
    } else {
        snprintf(cp.slot, sizeof cp.slot, "?");
    }
    snprintf(cp.version, sizeof cp.version, "%s", v);

    uint8_t sha[32];
    const aether_fw_desc_t *d = running_desc();
    cp.sha_known = coproc_app_sha(sha);
    if (cp.sha_known) {
        memcpy(s_cp_sha, sha, sizeof sha);
    }
    /* The same rule the boot sync applies: the number when both have one. */
    char carried[sizeof d->coproc_version + 1] = {0};
    if (d) {
        memcpy(carried, d->coproc_version, sizeof d->coproc_version);
    }
    fw_semver_t vt;
    fw_semver_t vo;
    if (d && fw_semver_parse(cp.version, &vt) && fw_semver_parse(carried, &vo)) {
        cp.matches_carried = fw_semver_cmp(&vt, &vo) == 0;
    } else {
        cp.matches_carried = cp.sha_known && d && memcmp(sha, d->coproc_elf_sha, sizeof sha) == 0;
    }
    cp.state = OS_UPD_CP_READY;
    s_cp = cp;
}

static bool start_worker(void (*body)(void), const char *name, os_update_op_t op)
{
    if (s_worker) {
        return false;
    }
    s_worker = true;
    /* A release still pending from the last worker is cancelled: this one
     * inherits the borrow, and the tick must not hand the link back under it. */
    s_release_wanted = false;
    s_op = op;
    s_pct = 0;
    s_err = OS_UPD_OK;
    /* 8 KB: a SHA-256 context and the link's request path on top of stdio. The
     * 16 KB read buffer is on the heap, not here -- ESP-IDF counts BYTES. */
    if (xTaskCreate(trampoline, name, 8192, (void *)body, 4, NULL) != pdPASS) {
        s_worker = false;
        return false;
    }
    return true;
}

/* --- hashing a file -------------------------------------------------------- */

#define CHUNK (16 * 1024)

/* The integrity check an install depends on: the SHA-256 of every byte but the
 * last 32 equals the last 32. A card copy cut short or bit-flipped fails here,
 * before anything is erased. esp_ota_end() checks again after the write; this
 * one is what keeps a bad file from costing a slot. */
static os_update_err_t verify_file(const char *path, const fw_info_t *info, uint8_t *buf)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        return OS_UPD_E_READ;
    }
    const size_t hashed = fw_image_hashed_len(info, (size_t)st.st_size);
    if (hashed == 0) {
        return OS_UPD_E_CORRUPT;
    }

    FILE *f = fopen(path, "rb");
    if (!f) {
        return OS_UPD_E_READ;
    }

    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    size_t done = 0;
    os_update_err_t err = OS_UPD_OK;
    while (done < hashed) {
        size_t want = hashed - done < CHUNK ? hashed - done : CHUNK;
        if (fread(buf, 1, want, f) != want) {
            err = OS_UPD_E_READ;
            break;
        }
        mbedtls_sha256_update(&sha, buf, want);
        done += want;
        s_pct = (int)((uint64_t)done * 100 / hashed);
    }
    uint8_t digest[32];
    uint8_t tail[32];
    mbedtls_sha256_finish(&sha, digest);
    mbedtls_sha256_free(&sha);
    if (err == OS_UPD_OK && fread(tail, 1, 32, f) != 32) {
        err = OS_UPD_E_READ;
    }
    fclose(f);
    if (err == OS_UPD_OK && memcmp(digest, tail, 32) != 0) {
        err = OS_UPD_E_CORRUPT;
    }
    return err;
}

/* --- installing the system ------------------------------------------------- */

/* The other slot, being written front to back. The flash is erased a 64 KB
 * block at a time just ahead of the data: one block erase costs far less than
 * its sixteen sectors one by one (what OTA_WITH_SEQUENTIAL_WRITES does), and
 * the bar still moves from the start instead of waiting for the whole slot. */
#define ERASE_BLOCK (64 * 1024)

typedef struct {
    const esp_partition_t *slot;
    esp_ota_handle_t h;
    uint32_t size, done, erased;
} slot_writer_t;

static os_update_err_t slot_open(slot_writer_t *w, uint32_t size)
{
    memset(w, 0, sizeof *w);
    w->slot = esp_ota_get_next_update_partition(NULL);
    /* A size of one sector: esp_ota_begin() erases just that, and leaves the
     * rest to slot_write(). */
    if (!w->slot || size == 0 || size > w->slot->size ||
        esp_ota_begin(w->slot, w->slot->erase_size, &w->h) != ESP_OK) {
        return OS_UPD_E_WRITE;
    }
    w->size = size;
    w->erased = w->slot->erase_size;
    return OS_UPD_OK;
}

static os_update_err_t slot_write(slot_writer_t *w, const void *buf, size_t n)
{
    if (n > w->size - w->done) {
        return OS_UPD_E_WRITE;
    }
    const uint32_t sector = w->slot->erase_size;
    const uint32_t whole = (w->size + sector - 1) / sector * sector;
    while (w->erased < w->done + n) {
        uint32_t to = (w->erased / ERASE_BLOCK + 1) * ERASE_BLOCK;
        if (to > whole) {
            to = whole;
        }
        if (esp_partition_erase_range(w->slot, w->erased, to - w->erased) != ESP_OK) {
            return OS_UPD_E_WRITE;
        }
        w->erased = to;
    }
    if (esp_ota_write(w->h, buf, n) != ESP_OK) {
        return OS_UPD_E_WRITE;
    }
    w->done += (uint32_t)n;
    s_pct = (int)((uint64_t)w->done * 100 / w->size);
    return OS_UPD_OK;
}

/* esp_ota_end() validates the whole image in place -- segments, checksum, the
 * appended hash -- and refuses to mark a slot bootable otherwise. */
static os_update_err_t slot_close(slot_writer_t *w, bool keep_coproc)
{
    if (esp_ota_end(w->h) != ESP_OK || esp_ota_set_boot_partition(w->slot) != ESP_OK) {
        return OS_UPD_E_WRITE;
    }
    /* THE CHOICE ABOUT THE CO-PROCESSOR IS WRITTEN BEFORE THE RESTART, because
     * the next thing to read it is the new system's boot sync. */
    nvs_set_flag("cp_pin", keep_coproc);
    nvs_set_flag("after_sys", !keep_coproc);
    return OS_UPD_OK;
}

/* Long enough for the curtain to say so (and for the answer to leave). The new
 * image boots on probation and os_update_boot() confirms it; if it never gets
 * that far, the bootloader goes back to the one that wrote it. */
static void restart_body(void)
{
    s_pct = 100;
    s_phase = OS_UPD_RESTART;
    vTaskDelay(pdMS_TO_TICKS(1500));
    /* This is not the LVGL task, and the shutdown deletes the panel and the
     * touch: hold LVGL out of them. Never released -- a reset follows. */
    os_ui_lock();
    board_restart();
    end(OS_UPD_DONE, OS_UPD_OK);
}

static os_update_file_t s_file;   /* the one being installed */
static bool s_keep;

static void system_body(void)
{
    uint8_t *buf = malloc(CHUNK);
    if (!buf) {
        end(OS_UPD_FAILED, OS_UPD_E_WRITE);
        return;
    }

    s_phase = OS_UPD_VERIFY;
    os_update_err_t err = verify_file(s_file.path, &s_file.info, buf);
    if (err != OS_UPD_OK) {
        free(buf);
        end(OS_UPD_FAILED, err);
        return;
    }

    FILE *f = fopen(s_file.path, "rb");
    if (!f) {
        free(buf);
        end(OS_UPD_FAILED, OS_UPD_E_READ);
        return;
    }

    s_pct = 0;
    s_phase = OS_UPD_WRITE;
    slot_writer_t w;
    err = slot_open(&w, (uint32_t)s_file.size);
    if (err != OS_UPD_OK) {
        fclose(f);
        free(buf);
        end(OS_UPD_FAILED, err);
        return;
    }
    ESP_LOGI(TAG, "writing %s (%ld bytes) into %s", s_file.name, s_file.size, w.slot->label);
    while (err == OS_UPD_OK && w.done < w.size) {
        const size_t n = fread(buf, 1, CHUNK, f);
        err = n == 0 ? OS_UPD_E_READ : slot_write(&w, buf, n);
    }
    fclose(f);
    free(buf);
    if (err != OS_UPD_OK) {
        esp_ota_abort(w.h);
        end(OS_UPD_FAILED, err);
        return;
    }
    err = slot_close(&w, s_keep);
    if (err != OS_UPD_OK) {
        end(OS_UPD_FAILED, err);
        return;
    }
    ESP_LOGW(TAG, "system written to %s; restarting into it", w.slot->label);
    restart_body();
}

/* --- installing a co-processor image from the card ------------------------ */

static void coproc_body(void)
{
    uint8_t *buf = malloc(CHUNK);
    if (!buf) {
        end(OS_UPD_FAILED, OS_UPD_E_WRITE);
        return;
    }
    s_phase = OS_UPD_VERIFY;
    const os_update_err_t err = verify_file(s_file.path, &s_file.info, buf);
    free(buf);
    if (err != OS_UPD_OK) {
        end(OS_UPD_FAILED, err);
        return;
    }

    s_pct = 0;
    s_phase = OS_UPD_WRITE;
    if (!take_link() || (!coproc_is_up() && !coproc_start())) {
        end(OS_UPD_FAILED, OS_UPD_E_LINK);
        return;
    }
    if (!coproc_update(s_file.path, on_progress)) {
        end(OS_UPD_FAILED, OS_UPD_E_WRITE);
        return;
    }

    /* Pinned as soon as the far chip has accepted it, so a power cut between
     * here and the answer below still leaves the boot sync out of it. */
    nvs_set_flag("cp_pin", true);
    nvs_set_flag("after_sys", false);

    /* THE ANSWER COMES FROM THE CHIP: accepted is not booted, and its own
     * bootloader can still roll back. A power cycle and a question are the
     * only way to tell those apart. The borrow is held across it. */
    coproc_stop();
    if (coproc_start()) {
        read_coproc();
    } else {
        s_cp.state = OS_UPD_CP_ABSENT;
    }
    end(OS_UPD_DONE, OS_UPD_OK);
}

/* --- asking the co-processor what it runs --------------------------------- */

static void probe_body(void)
{
    /* Already up if the receiver runs or the app was opened before: ask, do
     * not power-cycle it again. */
    if (take_link() && (coproc_is_up() || coproc_start())) {
        read_coproc();
        /* Given back at once, not when the app closes: while it is borrowed
         * the Wi-Fi station's frames stop (net_hosted yields the link), so the
         * Internet check this app runs next would time out on DNS. An install
         * borrows it again. */
        give_link();
    } else {
        os_update_coproc_t cp = s_cp;
        cp.state = OS_UPD_CP_ABSENT;
        cp.pinned = nvs_flag("cp_pin");
        s_cp = cp;
    }
    end(OS_UPD_IDLE, OS_UPD_OK);
}

/* --- the boot sync --------------------------------------------------------- */

static void mark_valid(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (run && esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        /* The shell is drawn and every service started: this image boots.
         * Confirmed BEFORE the co-processor push, deliberately -- a power cut
         * during that push must not also cost the system it just installed. */
        if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
            ESP_LOGW(TAG, "%s confirmed; rollback cancelled", run->label);
        } else {
            ESP_LOGE(TAG, "could not confirm %s", run->label);
        }
    }
}

/* The sync found no radio allowed to power the co-processor and left it. */
static volatile bool s_sync_deferred;
/* Somebody is about to power it all the same (os_update_before_coproc()). */
static volatile bool s_sync_wanted;

static void sync_run(void)
{
    mark_valid();

    /* FROM WHAT THE LAST BOOT FOUND, before anything is powered: an alert that
     * waited for the chip would never come in airplane mode. The check below
     * clears it once our firmware answers. */
    if (foreign_possible() && nvs_flag("cp_foreign")) {
        os_update_coproc_t cp = s_cp;
        cp.state = OS_UPD_CP_FOREIGN;
        s_cp = cp;
        foreign_alert();
    }

    /* NOT WHILE ITS RAIL IS MEANT TO BE OFF. With every co-processor radio off
     * -- airplane mode above all -- the rail is cut, and asking the chip what it
     * runs means powering it. MEASURED on V1: every boot in airplane mode
     * brought the C6 up for two seconds to answer this question. The sync waits
     * for the first radio (os_update_radio_on) or the first I/Q session
     * (os_update_before_coproc), and "after_sys" is left set so a combined
     * install still says "2 of 2" when it gets there. */
    const bool wanted = s_sync_wanted;
    s_sync_wanted = false;
    if (!wanted && !os_radio_any(OS_RADIO_C6)) {
        ESP_LOGI(TAG, "no co-processor radio on; sync deferred until one is");
        s_sync_deferred = true;
        end(OS_UPD_IDLE, OS_UPD_OK);
        return;
    }
    s_sync_deferred = false;

    const bool step = nvs_flag("after_sys");
    nvs_set_flag("after_sys", false);

    char ours[64] = {0};
    if (s_carried == NULL || !coproc_image_version(s_carried, s_carried_len, ours, sizeof ours)) {
        ESP_LOGW(TAG, "this system carries no co-processor image");
        end(OS_UPD_IDLE, OS_UPD_OK);
        return;
    }
    if (nvs_flag("cp_pin")) {
        /* Chosen by hand, and it stays chosen until a combined install. */
        ESP_LOGI(TAG, "co-processor pinned by hand; carried %s left unused", ours);
        end(OS_UPD_IDLE, OS_UPD_OK);
        return;
    }
    if (!take_link()) {
        /* The receiver would not lend it. The two will still disagree next
         * boot, and a co-processor on the previous firmware still works. */
        ESP_LOGW(TAG, "the receiver would not lend the link");
        end(OS_UPD_IDLE, OS_UPD_E_LINK);
        return;
    }
    /* Every way out from here gives the link back when the worker ends. */
    s_release_wanted = true;
    if (foreign_possible() && coproc_foreign()) {
        /* The receiver already found out, on its own power cycle: asking
         * again would cost a second for the same answer. Checked after the
         * borrow, which is what waits for the receiver to finish trying. */
        nvs_set_flag("cp_foreign", true);
        os_update_coproc_t cp = s_cp;
        cp.state = OS_UPD_CP_FOREIGN;
        s_cp = cp;
        foreign_alert();
        end(OS_UPD_IDLE, OS_UPD_E_LINK);
        return;
    }
    if (!coproc_is_up() && !coproc_start()) {
        ESP_LOGW(TAG, "no co-processor to sync with");
        end(OS_UPD_IDLE, OS_UPD_E_LINK);
        return;
    }
    char theirs[64] = {0};
    if (!coproc_version(theirs, sizeof theirs)) {
        if (foreign_check()) {
            os_update_coproc_t cp = s_cp;
            cp.state = OS_UPD_CP_FOREIGN;
            s_cp = cp;
        } else {
            ESP_LOGW(TAG, "the co-processor will not say what it runs");
        }
        end(OS_UPD_IDLE, OS_UPD_E_LINK);
        return;
    }
    foreign_clear();

    /* THE NUMBER WHEN BOTH HAVE ONE. A release carries the bare number of
     * coproc/firmware/version.txt, which release-please moves only when the
     * co-processor changed, so a release whose co-processor did not change
     * pushes nothing -- the image hash would differ on every rebuild and push
     * the same code again each time. Which way the numbers differ does not
     * matter: the P4 talks to the co-processor it carries, so an older P4
     * takes its own one back.
     *
     * THE BUILD ID, BETWEEN TWO DEVELOPMENT BUILDS. "1.0.0+g1a2b3c4d" names
     * the last commit that touched the co-processor's inputs
     * (cmake/aether_version.cmake): the same string is the same source, a
     * different one is a change the number has not caught up with yet. A
     * release against a development build parses on one side only and falls
     * to the hash below, which differs.
     *
     * THE HASH, FOR A CHIP THAT REPORTS NO NUMBER. A git describe never
     * parses as a version; such a chip is compared by hash, updated once, and
     * answers in numbers from then on. */
    const char *how;
    bool same;
    fw_semver_t vt;
    fw_semver_t vo;
    const char *at = strchr(theirs, '@');
    const size_t theirs_len = at ? (size_t)(at - theirs) : strlen(theirs);
    if (fw_semver_parse(theirs, &vt) && fw_semver_parse(ours, &vo)) {
        same = fw_semver_cmp(&vt, &vo) == 0;
        how = "version";
    } else if (memchr(theirs, '+', theirs_len) && strchr(ours, '+')) {
        same = strlen(ours) == theirs_len && strncmp(theirs, ours, theirs_len) == 0;
        how = "build id";
    } else {
        uint8_t ours_sha[32];
        uint8_t theirs_sha[32];
        const bool exact =
            coproc_image_elf_sha(s_carried, s_carried_len, ours_sha) && coproc_app_sha(theirs_sha);
        /* PREFIX, NOT EQUALITY: the reply carries "@ota_N", where it runs from. */
        same = exact ? memcmp(ours_sha, theirs_sha, 32) == 0 : strncmp(theirs, ours, strlen(ours)) == 0;
        how = exact ? "image hash" : "version string";
    }
    if (same) {
        ESP_LOGI(TAG, "co-processor on %s; nothing to do (%s)", theirs, how);
        end(OS_UPD_IDLE, OS_UPD_OK);
        return;
    }

    fw_host_t host;
    host_of(&host);
    snprintf(s_what, sizeof s_what, "%s %s", os_update_chip_name(host.coproc_chip), ours);
    s_what_size = (long)s_carried_len;
    s_step = step;
    s_pct = 0;
    s_phase = OS_UPD_WRITE;          /* this, and only this, raises the curtain */
    ESP_LOGW(TAG, "co-processor runs %s, this system carries %s -- updating", theirs, ours);
    if (!coproc_update_image(s_carried, s_carried_len, on_progress)) {
        ESP_LOGE(TAG, "the update did not take; the co-processor keeps %s", theirs);
        end(OS_UPD_FAILED, OS_UPD_E_WRITE);
        return;
    }
    coproc_stop();
    if (coproc_start() && coproc_version(theirs, sizeof theirs)) {
        ESP_LOGW(TAG, "co-processor now runs %s", theirs);
    } else {
        ESP_LOGE(TAG, "the co-processor did not come back from the update");
    }
    end(OS_UPD_DONE, OS_UPD_OK);
}

/* --- the curtain ----------------------------------------------------------- */

static bool curtain_wanted(os_update_op_t op, os_update_phase_t ph)
{
    if (op == OS_UPD_OP_SYNC) {
        return ph == OS_UPD_WRITE;
    }
    if (op == OS_UPD_OP_SYSTEM || op == OS_UPD_OP_COPROC) {
        return ph == OS_UPD_VERIFY || ph == OS_UPD_WRITE || ph == OS_UPD_RESTART;
    }
    return false;
}

static const char *warning(bool sys)
{
    if (!sys) {
        return U(U_CP_WARN);
    }
    switch (s_via) {
    case OS_UPD_VIA_USB:
        return U(U_USB_WARN);
    case OS_UPD_VIA_BLUETOOTH:
        return U(U_BLE_WARN);
    default:
        return U(U_SYS_WARN);
    }
}

static void curtain_render(os_update_op_t op, os_update_phase_t ph, int pct)
{
    const bool sys = op == OS_UPD_OP_SYSTEM;
    os_busy_begin(sys ? AETHER_SYM_UPDATE : AETHER_SYM_COPROC, U(sys ? U_SYS_TITLE : U_CP_TITLE),
        warning(sys));
    s_curtain = true;

    char size[24];
    char line[160];
    os_update_fmt_size(s_what_size, size, sizeof size);
    if (ph == OS_UPD_VERIFY) {
        os_busy_progress(pct, U(U_CHECKING));
        return;
    }
    if (ph == OS_UPD_RESTART) {
        os_busy_progress(100, U(U_RESTARTING));
        return;
    }
    if (s_step) {
        snprintf(line, sizeof line, "%s  \xC2\xB7  %s  \xC2\xB7  %s",
            U(op == OS_UPD_OP_SYSTEM ? U_STEP_1 : U_STEP_2), s_what, size);
    } else {
        snprintf(line, sizeof line, "%s  \xC2\xB7  %s", s_what, size);
    }
    os_busy_progress(pct, line);
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    const os_update_op_t op = s_op;
    const os_update_phase_t ph = s_phase;

    if (curtain_wanted(op, ph)) {
        curtain_render(op, ph, s_pct);
    } else if (s_curtain) {
        os_busy_end();
        s_curtain = false;
    }

    if (s_worker) {
        return;
    }
    /* The worker is over. Give back what it borrowed if somebody asked, and
     * stop ticking unless the app still wants the link (it releases later). */
    if (s_release_wanted) {
        s_release_wanted = false;
        give_link();
    }
    if (!s_curtain) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
}

static void ensure_tick(void)
{
    if (!s_tick) {
        s_tick = lv_timer_create(tick_cb, 200, NULL);
    }
}

/* --- public ---------------------------------------------------------------- */

void os_update_init(const uint8_t *carried, size_t len)
{
    s_carried = carried;
    s_carried_len = len;
}

static void sync_body(void)
{
    sync_run();
    /* Powered for this alone: the rail goes back off with the link in hand. */
    if (s_borrowed && !os_radio_any(OS_RADIO_C6)) {
        coproc_stop();
    }
}

void os_update_boot(void)
{
    s_phase = OS_UPD_IDLE;
    if (!start_worker(sync_body, "upd_sync", OS_UPD_OP_SYNC)) {
        return;
    }
    ensure_tick();
}

void os_update_radio_on(void)
{
    if (!s_sync_deferred) {
        return;
    }
    s_sync_deferred = false;
    if (!start_worker(sync_body, "upd_sync", OS_UPD_OP_SYNC)) {
        s_sync_deferred = true;
        return;
    }
    ensure_tick();
}

void os_update_poll(void)
{
    if (!s_sync_wanted) {
        return;
    }
    if (s_sync_deferred) {
        os_update_radio_on();
    } else if (!s_worker) {
        s_sync_wanted = false; /* a radio came on first and it has run */
    }
}

void os_update_before_coproc(const volatile bool *stop)
{
    if (s_sync_deferred) {
        s_sync_wanted = true;
    }
    /* `s_worker` too: a session that gave up mid-update and came back must
     * not take the link from under it. */
    while ((s_sync_wanted || (s_worker && s_op == OS_UPD_OP_SYNC)) && !*stop) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

bool os_update_probe(void)
{
    if (s_worker) {
        return false;
    }
    os_update_coproc_t cp = s_cp;
    if (cp.state != OS_UPD_CP_READY) {
        cp.state = OS_UPD_CP_CONNECTING;
    }
    s_cp = cp;
    s_phase = OS_UPD_IDLE;
    return start_worker(probe_body, "upd_probe", OS_UPD_OP_NONE);
}

void os_update_coproc(os_update_coproc_t *out)
{
    *out = s_cp;
    out->pinned = nvs_flag("cp_pin");
}

void os_update_release(void)
{
    if (s_worker) {
        s_release_wanted = true;
        ensure_tick();
        return;
    }
    give_link();
}

void os_update_status(os_update_status_t *out)
{
    out->op = s_op;
    out->phase = s_phase;
    out->pct = s_pct;
    out->err = s_err;
}

bool os_update_busy(void)
{
    return s_worker;
}

void os_update_power(os_update_power_t *out)
{
    board_battery_t b;
    memset(out, 0, sizeof *out);
    out->percent = -1;
    if (!board_battery_read(&b)) {
        /* No gauge to ask. A rule that can never be satisfied would lock the
         * device out of updates for good, so the unknown case is allowed. */
        out->ok = true;
        return;
    }
    out->external = b.external || !b.present;
    out->percent = b.present ? b.percent : -1;
    out->ok = out->external || (out->percent >= OS_UPDATE_MIN_BATTERY) || (out->percent < 0);
}

os_update_err_t os_update_install(const os_update_file_t *f, bool keep_coproc)
{
    if (s_worker) {
        return OS_UPD_E_BUSY;
    }
    if (!f || !f->compatible) {
        return OS_UPD_E_INCOMPATIBLE;
    }
    os_update_power_t pw;
    os_update_power(&pw);
    if (!pw.ok) {
        return OS_UPD_E_POWER;
    }

    s_file = *f;
    s_keep = keep_coproc;
    s_via = OS_UPD_VIA_CARD;
    snprintf(s_what, sizeof s_what, "%s", f->name);
    s_what_size = f->size;
    s_step = f->info.kind == FW_KIND_SYSTEM && !keep_coproc;
    s_phase = OS_UPD_IDLE;

    const bool sys = f->info.kind == FW_KIND_SYSTEM;
    if (!start_worker(sys ? system_body : coproc_body, sys ? "upd_sys" : "upd_cp",
            sys ? OS_UPD_OP_SYSTEM : OS_UPD_OP_COPROC)) {
        return OS_UPD_E_BUSY;
    }
    ensure_tick();
    tick_cb(NULL);            /* the curtain now, not a tick from now */
    return OS_UPD_OK;
}

/* --- an image sent by a computer or a phone -------------------------------- */

static slot_writer_t s_in;

uint32_t os_update_slot_size(void)
{
    const esp_partition_t *slot = esp_ota_get_next_update_partition(NULL);
    return slot ? slot->size : 0;
}

os_update_err_t os_update_stream_check(const uint8_t *head, size_t n, uint32_t size, fw_info_t *info)
{
    os_update_running_t run;
    os_update_running(&run);
    if (!fw_image_parse(head, n, info) || info->kind != FW_KIND_SYSTEM ||
        !fw_image_compatible(info, &run.host) || fw_image_hashed_len(info, size) == 0) {
        return OS_UPD_E_INCOMPATIBLE;
    }
    if (size > os_update_slot_size()) {
        return OS_UPD_E_SPACE;
    }
    if (s_worker) {
        return OS_UPD_E_BUSY;
    }
    os_update_power_t pw;
    os_update_power(&pw);
    return pw.ok ? OS_UPD_OK : OS_UPD_E_POWER;
}

os_update_err_t os_update_stream_begin(const fw_info_t *info, uint32_t size, os_update_via_t via)
{
    if (s_worker) {
        return OS_UPD_E_BUSY;
    }
    s_worker = true;             /* the caller's task is the worker until end or abort */
    s_release_wanted = false;
    s_err = OS_UPD_OK;
    s_pct = 0;
    s_via = via;
    s_step = true;
    snprintf(s_what, sizeof s_what, "Aether %s", info->version);
    s_what_size = (long)size;
    s_op = OS_UPD_OP_SYSTEM;
    const os_update_err_t err = slot_open(&s_in, size);
    if (err != OS_UPD_OK) {
        end(OS_UPD_FAILED, err);
        s_worker = false;
        return err;
    }
    s_phase = OS_UPD_WRITE;
    ESP_LOGI(TAG, "receiving %s (%lu bytes) into %s", s_what, (unsigned long)size, s_in.slot->label);
    ensure_tick();
    tick_cb(NULL);
    return OS_UPD_OK;
}

os_update_err_t os_update_stream_write(const uint8_t *buf, size_t n)
{
    return slot_write(&s_in, buf, n);
}

void os_update_stream_abort(os_update_err_t why)
{
    esp_ota_abort(s_in.h);
    ESP_LOGW(TAG, "install stopped at %lu of %lu bytes", (unsigned long)s_in.done, (unsigned long)s_in.size);
    end(OS_UPD_FAILED, why);
    s_worker = false;
}

os_update_err_t os_update_stream_end(void)
{
    if (s_in.done != s_in.size) {
        os_update_stream_abort(OS_UPD_E_READ);
        return OS_UPD_E_READ;
    }
    const os_update_err_t err = slot_close(&s_in, false);
    if (err != OS_UPD_OK) {
        end(OS_UPD_FAILED, err);
        s_worker = false;
        return err;
    }
    ESP_LOGW(TAG, "system written to %s; restarting into it", s_in.slot->label);
    if (xTaskCreate(trampoline, "upd_restart", 4096, (void *)restart_body, 4, NULL) != pdPASS) {
        restart_body();
    }
    return OS_UPD_OK;
}

/* --- the card --------------------------------------------------------------- */

static bool is_bin(const char *name)
{
    const size_t n = strlen(name);
    return n > 4 && name[0] != '.' && strcasecmp(name + n - 4, ".bin") == 0;
}

/* One file, as the list shows it: what its header says, whether it may be
 * installed here, and how it compares with what it would replace. */
static bool describe(const char *path, const char *name, const os_update_running_t *run, os_update_file_t *f)
{
    uint8_t head[FW_IMAGE_HEAD_BYTES];
    memset(f, 0, sizeof *f);
    snprintf(f->path, sizeof f->path, "%s", path);
    snprintf(f->name, sizeof f->name, "%s", name);

    struct stat st;
    if (stat(f->path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return false;
    }
    f->size = (long)st.st_size;
    FILE *fp = fopen(f->path, "rb");
    if (!fp) {
        return false;
    }
    const size_t got = fread(head, 1, sizeof head, fp);
    fclose(fp);
    if (!fw_image_parse(head, got, &f->info)) {
        return false;   /* not firmware */
    }

    f->compatible =
        fw_image_compatible(&f->info, &run->host) && fw_image_hashed_len(&f->info, (size_t)f->size) > 0;
    if (f->info.kind == FW_KIND_SYSTEM) {
        /* Two releases are ordered by their numbers; anything else -- a
         * development build, or one release rebuilt around a newer
         * co-processor -- by when it was built. */
        const int64_t mine = fw_image_build_stamp(run->info.date, run->info.time);
        const int64_t theirs = fw_image_build_stamp(f->info.date, f->info.time);
        fw_semver_t vf;
        fw_semver_t vr;
        const int c = fw_semver_parse(f->info.version, &vf) && fw_semver_parse(run->info.version, &vr)
                          ? fw_semver_cmp(&vf, &vr)
                          : 0;
        if (memcmp(f->info.elf_sha, run->info.elf_sha, 32) == 0 && theirs == mine) {
            f->age = OS_UPD_AGE_SAME;
        } else if (c) {
            f->age = c > 0 ? OS_UPD_AGE_NEWER : OS_UPD_AGE_OLDER;
        } else if (theirs && mine) {
            if (theirs > mine) {
                f->age = OS_UPD_AGE_NEWER;
            } else if (theirs < mine) {
                f->age = OS_UPD_AGE_OLDER;
            } else {
                f->age = OS_UPD_AGE_SAME;
            }
        }
    } else if (f->info.kind == FW_KIND_COPROC && s_cp.state == OS_UPD_CP_READY) {
        /* The far chip reports a version and a hash, never a build date.
         * Numbered on both sides, the numbers order them; otherwise only
         * "this is the one it runs" is knowable. */
        fw_semver_t vf;
        fw_semver_t vr;
        if (fw_semver_parse(f->info.version, &vf) && fw_semver_parse(s_cp.version, &vr)) {
            const int c = fw_semver_cmp(&vf, &vr);
            if (c > 0) {
                f->age = OS_UPD_AGE_NEWER;
            } else if (c < 0) {
                f->age = OS_UPD_AGE_OLDER;
            } else {
                f->age = OS_UPD_AGE_SAME;
            }
        } else if (s_cp.sha_known && memcmp(f->info.elf_sha, s_cp_sha, 32) == 0) {
            f->age = OS_UPD_AGE_SAME;
        }
    }
    return true;
}

bool os_update_file_at(const char *path, os_update_file_t *out)
{
    os_update_running_t run;
    os_update_running(&run);
    const char *slash = strrchr(path, '/');
    return describe(path, slash ? slash + 1 : path, &run, out);
}

static int scan_dir(const char *dir, const os_update_running_t *run, os_update_file_t *out, int n, int max)
{
    DIR *d = opendir(dir);
    if (!d) {
        return n;
    }
    struct dirent *e;
    while (n < max && (e = readdir(d)) != NULL) {
        if (!is_bin(e->d_name)) {
            continue;
        }
        char path[sizeof out->path];
        const int length = snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        /* A cut path names some other file, or none: leave that one out. */
        if (length < 0 || (size_t)length >= sizeof path) {
            continue;
        }
        if (describe(path, e->d_name, run, &out[n])) {
            n++;
        }
    }
    closedir(d);
    return n;
}

static int by_rank(const void *a, const void *b)
{
    const os_update_file_t *x = a;
    const os_update_file_t *y = b;
    if (x->compatible != y->compatible) {
        return x->compatible ? -1 : 1;
    }
    if (x->info.kind != y->info.kind) {
        return x->info.kind < y->info.kind ? -1 : 1;
    }
    const int64_t sx = fw_image_build_stamp(x->info.date, x->info.time);
    const int64_t sy = fw_image_build_stamp(y->info.date, y->info.time);
    if (sx != sy) {
        return sx > sy ? -1 : 1;
    }
    return strcmp(x->name, y->name);
}

int os_update_scan(os_update_file_t *out, int max)
{
    os_update_running_t run;
    os_update_running(&run);
    int n = scan_dir(OS_UPDATE_DIR, &run, out, 0, max);
    n = scan_dir("/sdcard", &run, out, n, max);
    qsort(out, (size_t)n, sizeof *out, by_rank);
    return n;
}

/* --- formatting ------------------------------------------------------------- */

void os_update_fmt_size(long bytes, char *out, size_t cap)
{
    if (bytes >= 1024 * 1024) {
        const long tenths = (bytes * 10 + 512 * 1024) / (1024 * 1024);
        snprintf(out, cap, "%ld%s%ld MB", tenths / 10, U(U_DEC), tenths % 10);
    } else {
        snprintf(out, cap, "%ld KB", (bytes + 512) / 1024);
    }
}

const char *os_update_chip_name(uint16_t chip)
{
    switch (chip) {
    case FW_CHIP_ESP32C6:
        return "ESP32-C6";
    case FW_CHIP_ESP32C5:
        return "ESP32-C5";
    case FW_CHIP_ESP32P4:
        return "ESP32-P4";
    default:
        return "ESP32";
    }
}
