#include "os_palette.h"
#include "os_powermenu.h"

#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#ifndef AETHER_SIM
#include "sdkconfig.h"
#endif
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_ui.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "os_metrics.h"
#include "os_core.h"
#include "os_busy.h"
#include "os_modal.h"

#include "os_powermenu_i18n_P.inc"

static const char *T(int id)
{
    const char *s = P_STR[os_i18n_lang()][id];
    return s ? s : P_STR[OS_LANG_EN][id];
}

static const char *TAG = "powermenu";

/* The armed row, and the timer that disarms it. Only the power-off row can be
 * armed, so one pair is enough. */
static lv_obj_t *s_armed;
static lv_timer_t *s_disarm;

/* ------------------------------------------------------------ the doing --- */

/* Cover everything and say what is happening. Full screen rather than a card:
 * there is nothing to go back to, and a scrim implies a way out that does not
 * exist. */
static void curtain(const char *what, const char *why, uint32_t colour)
{
    os_modal_close();

    lv_obj_t *o = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(o, lv_color_hex(OS_C_WELL), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
    /* Nothing under this may be reached; it is the last screen. */
    lv_obj_set_clickable(o, true);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(o, 24, LV_PART_MAIN);   /* §6: `m` */

    lv_obj_t *ico = lv_label_create(o);
    lv_label_set_text(ico, AETHER_SYM_POWER);
    lv_obj_set_style_text_font(ico, &aether_icons_40, LV_PART_MAIN);
    lv_obj_set_style_text_color(ico, lv_color_hex(colour), LV_PART_MAIN);

    lv_obj_t *t = lv_label_create(o);
    lv_label_set_text(t, what);
    lv_obj_set_style_text_font(t, &aether_font_32, LV_PART_MAIN);   /* §7: title */
    lv_obj_set_style_text_color(t, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);

    lv_obj_t *s = lv_label_create(o);
    lv_label_set_text(s, why);
    lv_obj_set_style_text_font(s, &aether_font_20, LV_PART_MAIN);   /* §7: caption */
    lv_obj_set_style_text_color(s, lv_color_hex(OS_C_FAINT), LV_PART_MAIN);
}

/* The curtain has to be ON THE PANEL before the rails start going away, and
 * LVGL draws on its own task — returning from a click handler is not the same
 * as having drawn. So the work runs from a one-shot timer, one tick later. */
static void do_power_off(lv_timer_t *t)
{
    lv_timer_delete(t);
    ESP_LOGW(TAG, "powering off");
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
    defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
    if (!board_prepare_power_off()) {
        /* Do not enter deep sleep while a USB client still owns transfers. */
        ESP_LOGE(TAG, "USB/board shutdown incomplete; restarting safely");
        board_restart();
        return;
    }
#else
    board_prepare_power_off();
#endif
    /* PrepareDriversForPowerOff() drops LDO 3 and 4 and leaves every enable
     * line safe; on a device with a battery the rail does not actually go, so
     * deep sleep is what makes it stay off. */
    esp_deep_sleep_start();
}

static void do_restart(lv_timer_t *t)
{
    lv_timer_delete(t);
    ESP_LOGW(TAG, "restarting");
    /* A RESTART IS NOT A POWER-OFF (as LILYGO's own firmware has it): running
     * the shutdown sequence and coming straight back is a slower and more
     * fragile reboot than asking for one.
     * The card is still closed first, because a torn FAT survives a reboot. */
    /* THE SCREEN GOES DARK BEFORE THE CHIP GOES.
     *
     * A reset does not stop the panel: it keeps scanning whatever is in its
     * own framebuffer while the host comes back up, which on this AMOLED is
     * the blue field that was reported. LILYGO's Application::RestartSystem()
     * blocks input, takes the brightness to zero, pauses the flush and sleeps
     * the panel before esp_restart(), and the first of those is the one doing
     * the work.
     *
     * No flush to pause here: this runs ON the LVGL task, from a timer, so
     * nothing else is drawing while we are inside it. The delay is for the
     * panel's own dimming to land -- normally forbidden on this task, and
     * acceptable in the one function whose next statement is a reset. */
    os_ui_gate_input(true);
    board_set_brightness(0);
    vTaskDelay(pdMS_TO_TICKS(80));

    board_sd_unmount();
    /* A power cycle on V2 and the AIR, a reset on V1 -- see board.h. */
    board_restart();
}

/* ------------------------------------------------------------- the sheet --- */

static void disarm(lv_timer_t *t);

static void row_set(lv_obj_t *row, const char *title, const char *sub, uint32_t ink, uint32_t icon_bg)
{
    lv_obj_t *ico = lv_obj_get_child(row, 0);
    lv_obj_set_style_bg_color(ico, lv_color_hex(icon_bg), LV_PART_MAIN);
    lv_obj_t *col = lv_obj_get_child(row, 1);
    lv_label_set_text(lv_obj_get_child(col, 0), title);
    lv_obj_set_style_text_color(lv_obj_get_child(col, 0), lv_color_hex(ink), LV_PART_MAIN);
    lv_obj_t *subtitle = lv_obj_get_child(col, 1);
    lv_label_set_text(subtitle, sub);
    if (sub[0]) {
        lv_obj_set_hidden(subtitle, false);
    } else {
        lv_obj_set_hidden(subtitle, true);
    }
}

static void forget_armed(void)
{
    if (s_disarm) {
        lv_timer_delete(s_disarm);
        s_disarm = NULL;
    }
    s_armed = NULL;
}

static void disarm(lv_timer_t *t)
{
    (void)t;
    if (s_armed) {
        row_set(s_armed, T(P_OFF), "", OS_C_TEXT, OS_C_BAD_FILL);
        lv_obj_set_style_bg_opa(s_armed, LV_OPA_TRANSP, LV_PART_MAIN);
    }
    forget_armed();
}

static void off_cb(lv_event_t *e)
{
    lv_obj_t *row = lv_event_get_target(e);

    if (s_armed == row) {                       /* second tap: go */
        forget_armed();
        os_haptic_click();
        curtain(T(P_OFFING), T(P_OFFING_SUB), OS_C_BAD);
        lv_timer_create(do_power_off, 60, NULL);
        return;
    }

    /* First tap: arm, and say so in the row itself. */
    os_haptic_tick();
    s_armed = row;
    row_set(row, T(P_OFF_ARM), T(P_OFF_ARM_SUB), OS_C_BAD, OS_C_BAD_FILL);
    lv_obj_set_style_bg_color(row, lv_color_hex(OS_C_BAD_DIM), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_PART_MAIN);
    if (s_disarm) {
        lv_timer_delete(s_disarm);
    }
    s_disarm = lv_timer_create(disarm, OS_POWERMENU_ARM_MS, NULL);
    lv_timer_set_repeat_count(s_disarm, 1);
}

static void restart_cb(lv_event_t *e)
{
    (void)e;
    forget_armed();
    os_haptic_click();
    curtain(T(P_RESTARTING), T(P_RESTARTING_SUB), OS_C_DIM);
    lv_timer_create(do_restart, 60, NULL);
}

static lv_obj_t *row(lv_obj_t *card, const char *sym, uint32_t icon_bg, const char *title, const char *sub,
    lv_event_cb_t cb, bool last)
{
    lv_obj_t *r = lv_obj_create(card);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, OS_ROW_MIN);            /* §2 — a height, see os_metrics.h */
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_radius(r, 10, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, last ? 0 : 1, LV_PART_MAIN);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_color(r, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(r, 24, LV_PART_MAIN);   /* §6: `m` */
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(r, false);
    lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *ico = lv_obj_create(r);
    lv_obj_set_size(ico, 56, 56);                /* the same 56 as Settings */
    lv_obj_set_style_radius(ico, 14, LV_PART_MAIN);
    lv_obj_set_style_bg_color(ico, lv_color_hex(icon_bg), LV_PART_MAIN);
    lv_obj_set_style_border_width(ico, 0, LV_PART_MAIN);
    lv_obj_set_clickable(ico, false);
    lv_obj_set_scrollable(ico, false);
    lv_obj_t *si = lv_label_create(ico);
    lv_label_set_text(si, sym);
    lv_obj_set_style_text_font(si, &aether_icons_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(si, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    lv_obj_center(si);

    lv_obj_t *col = lv_obj_create(r);
    lv_obj_set_size(col, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(col, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(col, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    /* lv_obj_create() is clickable and LVGL hit-tests children first, so this
     * column would eat every press meant for the row under it — the same trap
     * the scanner lists fell into. */
    lv_obj_set_clickable(col, false);
    lv_obj_set_scrollable(col, false);

    lv_obj_t *t = lv_label_create(col);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_font(t, &aether_font_26, LV_PART_MAIN);   /* §7: body */
    lv_obj_set_style_text_color(t, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);

    lv_obj_t *s = lv_label_create(col);
    lv_label_set_text(s, sub);
    if (!sub[0]) {
        lv_obj_set_hidden(s, true);
    }
    lv_obj_set_style_text_font(s, &aether_font_20, LV_PART_MAIN);   /* §7: caption */
    lv_obj_set_style_text_color(s, lv_color_hex(OS_C_FAINT), LV_PART_MAIN);
    return r;
}

void os_powermenu_open(void)
{
    /* NOT WHILE SOMETHING UNINTERRUPTIBLE IS RUNNING. A long press during a
     * co-processor firmware write is exactly the accident the curtain is
     * warning about, and offering "apagar" underneath that warning would be
     * this OS contradicting itself. The hardware force-off still works; that
     * one is not ours to take away. */
    if (os_busy_active()) {
        return;
    }

    if (os_modal_is_open()) {
        return;      /* one long press, one menu */
    }
    forget_armed();

    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);

    lv_obj_t *h = lv_label_create(card);
    lv_label_set_text(h, T(P_TITLE));
    lv_obj_set_style_text_font(h, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(h, lv_color_hex(OS_C_FAINT), LV_PART_MAIN);
    lv_obj_set_style_align(h, LV_ALIGN_CENTER, LV_PART_MAIN);

    row(card, AETHER_SYM_POWER, OS_C_BAD_FILL, T(P_OFF), "", off_cb, false);
    row(card, AETHER_SYM_RESTART, OS_C_BTN, T(P_RESTART), T(P_RESTART_SUB), restart_cb, true);
}

bool os_powermenu_is_open(void)
{
    return os_modal_is_open();
}

void os_powermenu_close(void)
{
    forget_armed();
    os_modal_close();
}

/* --- the launcher entry --------------------------------------------------- */

static lv_timer_t *s_watch;

/* The sheet can go away four ways -- power, restart, tapping outside, the
 * navigation bar -- and polling for its absence covers all of them without
 * threading a callback through os_modal for one caller. Quarter-second, which
 * nobody can perceive against a screen that is about to change anyway. */
static void power_watch(lv_timer_t *t)
{
    (void)t;
    if (os_powermenu_is_open()) {
        return;
    }
    lv_timer_delete(s_watch);
    s_watch = NULL;
    os_app_open("launcher");
}

static void power_app_create(lv_obj_t *root)
{
    (void)root;
    os_powermenu_open();
    if (s_watch == NULL) {
        s_watch = lv_timer_create(power_watch, 250, NULL);
    }
}

static void power_app_destroy(void)
{
    if (s_watch) {
        lv_timer_delete(s_watch);
        s_watch = NULL;
    }
    if (os_powermenu_is_open()) {
        os_powermenu_close();
    }
}

static const char *power_app_name(void)
{
    return T(P_APP);
}

static const os_app_t POWER_APP = {
    .id = "power",
    .name = power_app_name,
    .icon = AETHER_SYM_POWER,
    .color = 0x8e2a2a,
    .on_create = power_app_create,
    .on_destroy = power_app_destroy,
};

void os_powermenu_register_app(void)
{
    os_app_register(&POWER_APP);
}
