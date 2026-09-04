/*
 * Settings › Co-processor — what the other chip is running, and the only way
 * to change it.
 *
 * The P4 cannot put the co-processor into download mode, so after the one
 * manual flash in coproc/README.md this screen is the entire update story. It
 * reads an image from the card rather than carrying one inside Aether: the
 * firmware and the OS are versioned separately and shipping one inside the
 * other would tie every co-processor fix to a full P4 release.
 *
 * NOTHING HERE TOUCHES THE LINK ON THE LVGL TASK. coproc_start() power-cycles
 * the far chip and waits for it, which is about 1.6 s, and coproc_update()
 * spends its time in flash writes on the other side. Both run on a worker; the
 * worker only ever writes the small state below, and a timer renders it. That
 * is the same shape the Wi-Fi join screen uses, and for the same reason.
 *
 * AND IT BORROWS THE LINK RATHER THAN TAKING IT. svc_scan holds the link open
 * for as long as any radio toggle is on, so this screen was talking over it:
 * two tasks pumping one bus means the version reply went to whichever pumped
 * first, so this screen timed out and said the chip was absent while it was
 * plainly running -- and tearing the bus down on the way out, under a task
 * still using it, crashed the device on the second visit. The receiver is asked
 * to stand down, the bus stays up across the handover, and it is given back.
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings_internal.h"
#include "aether_font.h"
#include "coproc.h"
#include "os_busy.h"
#include "svc_scan.h"

typedef enum {
    CP_CONNECTING,
    CP_READY,
    CP_ABSENT,
    CP_INSTALLING,
    CP_DONE,
    CP_FAILED,
} cp_state_t;

/* Written by a worker, read by the timer. The strings are filled before the
 * state that publishes them is stored, so a reader that sees CP_READY sees a
 * complete version too. */
static volatile cp_state_t s_state;
static volatile int        s_pct;
static volatile bool       s_worker;   /* one at a time, and it owns the link */
static char                s_fw[48];
static char                s_slot[24];

static lv_obj_t *s_state_val;
static lv_obj_t *s_fw_val;
static lv_obj_t *s_slot_val;
static lv_obj_t *s_offer;      /* the card that names the file, or its absence */
static lv_obj_t *s_offer_head;
static lv_obj_t *s_offer_sub;
static lv_obj_t *s_bar;
static lv_obj_t *s_btn;
static lv_obj_t *s_btn_lbl;
static lv_obj_t *s_warn;
static lv_timer_t *s_tick;
static long s_img_bytes;

/* "5990546-dirty@ota_0" -> the two rows it is really answering. A build with no
 * suffix is an older co-processor that predates the slot being reported, and
 * saying so beats leaving the row blank. */
static void copy_bounded(char *dst, size_t cap, const char *src, size_t len)
{
    if (len > cap - 1) len = cap - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void split_version(const char *v)
{
    const char *at = strchr(v, '@');
    if (at != NULL) {
        copy_bounded(s_fw, sizeof s_fw, v, (size_t)(at - v));
        copy_bounded(s_slot, sizeof s_slot, at + 1, strlen(at + 1));
    } else {
        copy_bounded(s_fw, sizeof s_fw, v, strlen(v));
        copy_bounded(s_slot, sizeof s_slot, "?", 1);
    }
}

static void read_version(void)
{
    char ver[64];
    if (coproc_version(ver, sizeof ver)) {
        split_version(ver);
        s_state = CP_READY;
    } else {
        s_state = CP_ABSENT;
    }
}

/* True while this screen holds the link, so the way out knows whether to give
 * it back. */
static volatile bool s_borrowed;

/* Two seconds is many poll intervals; if the receiver has not let go by then
 * something is wrong with it, and saying the co-processor is unavailable is
 * better than talking over a task that is still using the bus. */
#define BORROW_MS 2000

static bool take_link(void)
{
    if (!s_borrowed) s_borrowed = svc_scan_link_borrow(BORROW_MS);
    return s_borrowed;
}

static void connect_task(void *arg)
{
    (void)arg;
    /* Already up if the receiver was running or the screen was left and
     * re-entered: ask, do not power-cycle it again. */
    if (take_link() && (coproc_is_up() || coproc_start())) read_version();
    else                                                   s_state = CP_ABSENT;
    s_worker = false;
    vTaskDelete(NULL);
}

static void on_progress(int pct) { s_pct = pct; }

static void install_task(void *arg)
{
    (void)arg;
    s_pct = 0;

    if (!coproc_update(COPROC_IMAGE_PATH, on_progress)) {
        s_state = CP_FAILED;
        s_worker = false;
        vTaskDelete(NULL);
        return;
    }

    /* THE ANSWER COMES FROM THE CHIP, NOT FROM THE TRANSFER. The image was
     * accepted, which is not the same as it having booted -- the far
     * bootloader can still roll back to what it had. Restarting and asking
     * again is the only thing that distinguishes those two, and it is what
     * makes the slot row worth showing. */
    /* A deliberate power cycle: the far chip has to boot the image it just
     * accepted before its version means anything. The borrow is held across
     * it, so nothing else touches the bus meanwhile. */
    coproc_stop();
    if (coproc_start()) {
        read_version();
        if (s_state == CP_READY) s_state = CP_DONE;
    } else {
        s_state = CP_ABSENT;
    }
    s_worker = false;
    vTaskDelete(NULL);
}

static bool start_worker(TaskFunction_t fn, const char *name)
{
    if (s_worker) return false;
    s_worker = true;
    if (xTaskCreate(fn, name, 6144, NULL, 4, NULL) != pdPASS) {
        s_worker = false;
        s_state = CP_ABSENT;
        return false;
    }
    return true;
}

static void install_cb(lv_event_t *e)
{
    (void)e;
    if (s_worker || s_state == CP_INSTALLING) return;
    if (s_state != CP_READY && s_state != CP_DONE && s_state != CP_FAILED) return;
    if (s_img_bytes <= 0) return;

    s_state = CP_INSTALLING;
    if (!start_worker(install_task, "coproc_ota")) s_state = CP_FAILED;
}

static const char *state_text(cp_state_t st)
{
    switch (st) {
    case CP_CONNECTING: return settings_d(D_CP_CONNECTING);
    case CP_READY:      return settings_d(D_CP_CONN);
    case CP_INSTALLING: return settings_d(D_CP_WRITING);
    case CP_DONE:       return settings_d(D_CP_DONE);
    case CP_FAILED:     return settings_d(D_CP_FAIL);
    default:            return settings_d(D_CP_ABSENT);
    }
}

static uint32_t state_colour(cp_state_t st)
{
    switch (st) {
    case CP_READY:
    case CP_DONE:   return 0x2f9e44;
    case CP_ABSENT:
    case CP_FAILED: return 0xe5484d;
    default:        return 0x7d8590;
    }
}

/* THE CURTAIN IS NOT THIS SCREEN'S. It is raised while an install is running,
 * whoever is looking at what, and it is lowered when the install is over --
 * which may be minutes after the person walked away from Settings. Everything
 * below the early return belongs to the screen; this does not. */
static void curtain_sync(cp_state_t st)
{
    if (st != CP_INSTALLING) { os_busy_end(); return; }

    os_busy_begin(settings_d(D_CP_BUSY_TITLE), settings_d(D_CP_BUSY_WARN));
    char line[96];
    const char *slash = strrchr(COPROC_IMAGE_PATH, '/');
    snprintf(line, sizeof line, "%s  \xC2\xB7  %ld KB",
             slash ? slash + 1 : COPROC_IMAGE_PATH, s_img_bytes / 1024);
    os_busy_progress(s_pct, line);
}

/* Gives the link back and lets the co-processor go, once nothing is using it.
 * Deliberately not in destroy_cb alone: an install that outlives the screen
 * still has to hand the link back when it finishes. */
static void release_link(void)
{
    if (s_borrowed) { s_borrowed = false; svc_scan_link_return(); }
    if (!svc_scan_running()) coproc_stop();
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    const cp_state_t st = s_state;

    curtain_sync(st);

    /* THE TIMER OUTLIVES THE SCREEN WHEN AN INSTALL DOES. destroy_cb leaves it
     * running and clears the widget pointers; from here on it exists to carry
     * the curtain and to tidy up at the end. An LVGL timer is not attached to
     * a screen, which is what makes that possible without a second thread. */
    if (!s_state_val) {
        if (!s_worker && st != CP_INSTALLING) {
            release_link();
            lv_timer_delete(s_tick);
            s_tick = NULL;
        }
        return;
    }

    lv_label_set_text(s_state_val, state_text(st));
    lv_obj_set_style_text_color(s_state_val, lv_color_hex(state_colour(st)), LV_PART_MAIN);

    const bool known = (st == CP_READY || st == CP_INSTALLING || st == CP_DONE);
    lv_label_set_text(s_fw_val,   known ? s_fw   : "-");
    lv_label_set_text(s_slot_val, known ? s_slot : "-");

    if (s_img_bytes <= 0) {
        lv_obj_add_flag(s_bar, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_offer_head, settings_d(D_CP_NOFILE));
        lv_label_set_text(s_offer_sub, settings_d(D_CP_NOFILE_NOTE));
    } else {
        /* The head names the file in every state. Putting the verb here as
         * well as in the status row said "Installing" twice on one screen and
         * left the thing being installed unnamed. */
        const char *slash = strrchr(COPROC_IMAGE_PATH, '/');
        lv_label_set_text_fmt(s_offer_head, "%s  \xC2\xB7  %ld KB",
                              slash ? slash + 1 : COPROC_IMAGE_PATH,
                              s_img_bytes / 1024);
        if (st == CP_INSTALLING) {
            lv_obj_remove_flag(s_bar, LV_OBJ_FLAG_HIDDEN);
            lv_bar_set_value(s_bar, s_pct, LV_ANIM_OFF);
            lv_label_set_text_fmt(s_offer_sub, "%d%%", s_pct);
        } else {
            lv_obj_add_flag(s_bar, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(s_offer_sub, settings_d(D_CP_FOUND));
        }
    }

    /* Only while it matters. Standing next to the note permanently, it read as
     * one paragraph of small grey text and neither line was heard. */
    if (st == CP_INSTALLING) lv_obj_remove_flag(s_warn, LV_OBJ_FLAG_HIDDEN);
    else                     lv_obj_add_flag(s_warn, LV_OBJ_FLAG_HIDDEN);

    /* The button stays visible and stops responding rather than disappearing:
     * a control that vanishes mid-task reads as the screen having lost the
     * task with it. */
    const bool armed = (s_img_bytes > 0) &&
                       (st == CP_READY || st == CP_DONE || st == CP_FAILED);
    lv_obj_set_style_bg_color(s_btn, lv_color_hex(armed ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
    lv_obj_set_style_text_color(s_btn_lbl, lv_color_hex(armed ? 0xffffff : 0x6e7681), LV_PART_MAIN);
}

static void destroy_cb(lv_event_t *e)
{
    (void)e;
    /* THE POINTERS GO; THE TIMER MAY NOT. Clearing these is what tells tick_cb
     * the screen is gone -- and while a worker is running it must keep ticking,
     * because it is the only thing carrying the curtain and the only thing that
     * will give the link back when the install ends. An LVGL timer belongs to
     * the timer list, not to a screen, so leaving it is legitimate rather than
     * a leak: it deletes itself the moment there is nothing left to do.
     *
     * AND NOT os_busy_end() EITHER. The curtain outliving this screen is the
     * whole point of it being global: taking it down here would leave a
     * firmware write running with nothing on the panel saying so, which is
     * precisely when somebody puts the device down or switches it off. */
    s_state_val = s_fw_val = s_slot_val = NULL;
    s_offer = s_offer_head = s_offer_sub = NULL;
    s_bar = s_btn = s_btn_lbl = s_warn = NULL;
    if (s_tick && !s_worker) { lv_timer_delete(s_tick); s_tick = NULL; }

    /* GIVEN BACK, NOT PUT AWAY. The receiver wants this link the moment this
     * screen is gone, and it is already up -- stopping it here would cost a
     * power cycle on the way out and another on the way back in, which is what
     * made leaving this screen slow.
     *
     * Only cut it if nobody wants it, and never during an update: a chip that
     * cannot be reflashed by hand must not lose power mid-write. */
    if (!s_worker) release_link();
}

void settings_coproc_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);

    struct stat sb;
    s_img_bytes = (stat(COPROC_IMAGE_PATH, &sb) == 0) ? (long)sb.st_size : 0;

    lv_obj_t *r = settings_row(c, settings_d(D_CP_STATE));
    s_state_val = lv_label_create(r);

    r = settings_row(c, settings_d(D_CP_FW));
    s_fw_val = lv_label_create(r);
    lv_label_set_long_mode(s_fw_val, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_color(s_fw_val, lv_color_hex(0x7d8590), LV_PART_MAIN);

    r = settings_row(c, settings_d(D_CP_SLOT));
    s_slot_val = lv_label_create(r);
    lv_obj_set_style_text_color(s_slot_val, lv_color_hex(0x7d8590), LV_PART_MAIN);

    s_offer = lv_obj_create(c);
    lv_obj_set_width(s_offer, LV_PCT(100));
    lv_obj_set_height(s_offer, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_offer, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_offer, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_offer, 8, LV_PART_MAIN);
    lv_obj_remove_flag(s_offer, LV_OBJ_FLAG_SCROLLABLE);

    s_offer_head = lv_label_create(s_offer);
    s_offer_sub  = lv_label_create(s_offer);
    lv_label_set_long_mode(s_offer_sub, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_offer_sub, LV_PCT(100));
    lv_obj_set_style_text_color(s_offer_sub, lv_color_hex(0x7d8590), LV_PART_MAIN);

    s_bar = lv_bar_create(s_offer);
    lv_obj_set_width(s_bar, LV_PCT(100));
    lv_obj_set_height(s_bar, 8);
    lv_bar_set_range(s_bar, 0, 100);
    lv_obj_add_flag(s_bar, LV_OBJ_FLAG_HIDDEN);

    s_btn = lv_button_create(c);
    lv_obj_set_width(s_btn, LV_PCT(100));
    lv_obj_set_style_margin_top(s_btn, 8, LV_PART_MAIN);   /* §6 xs, off the card */
    lv_obj_set_height(s_btn, 96);
    lv_obj_add_event_cb(s_btn, install_cb, LV_EVENT_CLICKED, NULL);
    s_btn_lbl = lv_label_create(s_btn);
    lv_label_set_text(s_btn_lbl, settings_d(D_CP_INSTALL));
    lv_obj_center(s_btn_lbl);

    settings_hint(c, settings_d(D_CP_NOTE));

    s_warn = lv_label_create(c);
    lv_label_set_text(s_warn, settings_d(D_CP_WARN));
    lv_label_set_long_mode(s_warn, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_warn, LV_PCT(100));
    lv_obj_set_style_text_font(s_warn, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_warn, lv_color_hex(0xe3902b), LV_PART_MAIN);
    lv_obj_add_flag(s_warn, LV_OBJ_FLAG_HIDDEN);

    /* EVEN "IT IS ALREADY UP" GOES THROUGH THE WORKER. coproc_version() is a
     * request with a timeout, so asking it here would stall the UI for as long
     * as a co-processor that has stopped answering takes to time out. If a
     * worker is already running -- an install the user walked away from --
     * leave it alone and render whatever it publishes. */
    if (!s_worker) {
        s_state = CP_CONNECTING;
        start_worker(connect_task, "coproc_up");
    }

    s_tick = lv_timer_create(tick_cb, 200, NULL);
    tick_cb(NULL);
    lv_obj_add_event_cb(root, destroy_cb, LV_EVENT_DELETE, NULL);
}
