/*
 * Settings › Aircraft — the ADS-B aircraft database, beside Manufacturers and
 * built the same way, because it is the same kind of thing: a table that
 * comes off the network, names what a receiver hears, and quietly goes stale.
 *
 * Mode S gives an address; this file on the card turns it into a
 * registration and a type (svc_adsb.h, adsb_db.h). It is tar1090-db's export
 * of the Mictronics database, fetched by the device on request: nothing is
 * bundled, because the source states no licence to redistribute it.
 *
 * Only where an LR2021 can hear 1090 MHz: Settings › Network shows the row
 * when svc_adsb_available() says so, and nowhere else.
 *
 * Nothing on this screen blocks: svc_adsb owns the worker, this reads what it
 * publishes on a timer, as settings_vendor.c does.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "settings_internal.h"
#include "aether_font.h"
#include "svc_adsb.h"

static lv_obj_t *s_state_val, *s_when_val, *s_count_val, *s_ops_val, *s_size_val;
static lv_obj_t *s_bar, *s_bar_pct, *s_bar_bytes;
static lv_obj_t *s_update, *s_update_lbl, *s_del, *s_del_lbl, *s_warn;
static lv_timer_t *s_tick;
static int s_previous_state = -1;

static const char *state_text(const svc_adsb_db_job_t *j, const svc_adsb_db_installed_t *inst)
{
    switch (j->state) {
    case SVC_ADSB_DB_CHECKING:
        return settings_d(D_VDB_CHECKING);
    case SVC_ADSB_DB_DOWNLOADING:
        return settings_d(D_ADB_FETCH);
    case SVC_ADSB_DB_OPERATORS:
        return settings_d(D_ADB_FETCH_OPS);
    case SVC_ADSB_DB_DONE:
        return inst->present ? settings_d(D_VDB_INSTALLED) : settings_d(D_VDB_ABSENT);
    case SVC_ADSB_DB_CANCELLED:
        return settings_d(D_VDB_CANCELLED);
    case SVC_ADSB_DB_FAILED:
        switch (j->err) {
        case SVC_ADSB_DB_ERR_OFFLINE:
            return settings_d(D_VDB_E_OFFLINE);
        case SVC_ADSB_DB_ERR_HTTP:
            return settings_d(D_VDB_E_HTTP);
        case SVC_ADSB_DB_ERR_FORMAT:
            return settings_d(D_VDB_E_FORMAT);
        case SVC_ADSB_DB_ERR_MEMORY:
            return settings_d(D_VDB_E_MEMORY);
        case SVC_ADSB_DB_ERR_NO_CARD:
            return settings_d(D_ADB_E_CARD);
        default:
            return settings_d(D_VDB_E_WRITE);
        }
    default:
        return inst->present ? settings_d(D_VDB_INSTALLED) : settings_d(D_VDB_ABSENT);
    }
}

static uint32_t state_colour(const svc_adsb_db_job_t *j, const svc_adsb_db_installed_t *inst)
{
    if (j->state == SVC_ADSB_DB_FAILED) {
        return 0xe5484d;
    }
    if (j->state == SVC_ADSB_DB_DONE) {
        return 0x2f9e44;
    }
    if (svc_adsb_db_busy()) {
        return 0x1f6feb;
    }
    return inst->present ? 0x2f9e44 : 0x8a949e;
}

static void update_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (svc_adsb_db_busy()) {
        svc_adsb_db_cancel();
        return;
    }
    svc_adsb_db_download();       /* its own error is what the row will say */
}

static void delete_cb(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    if (svc_adsb_db_busy()) {
        return;
    }
    /* Armed, then done -- the second tap Manufacturers asks for too. */
    if (!settings_confirm_action(btn, settings_d(D_VDB_DELETE), settings_d(D_VDB_DELETE_OK))) {
        return;
    }
    bool ok = svc_adsb_db_delete();
    settings_feedback(btn, settings_q(ok ? Q_DELETED : Q_ERROR), !ok);
}

static void fmt_when(char *out, size_t cap, const svc_adsb_db_installed_t *inst)
{
    if (!inst->present) {
        snprintf(out, cap, "%s", settings_d(D_VDB_NEVER));
        return;
    }
    if (inst->when == 0) {
        snprintf(out, cap, "%s", settings_d(D_VDB_UNDATED));
        return;
    }
    struct tm tm;
    time_t t = (time_t)inst->when;
    localtime_r(&t, &tm);
    strftime(out, cap, "%d/%m/%Y %H:%M", &tm);
}

static void tick_cb(lv_timer_t *t)
{
    LV_UNUSED(t);
    if (s_state_val == NULL) {
        return;
    }

    svc_adsb_db_job_t j;
    svc_adsb_db_installed_t inst;
    svc_adsb_db_job(&j);
    svc_adsb_db_installed(&inst);
    const bool busy = svc_adsb_db_busy();
    if (s_previous_state >= 0 && s_previous_state != (int)j.state && j.state == SVC_ADSB_DB_DONE) {
        settings_feedback(s_state_val, settings_d(D_VDB_DONE), false);
    }
    s_previous_state = (int)j.state;

    lv_label_set_text(s_state_val, state_text(&j, &inst));
    lv_obj_set_style_text_color(s_state_val, lv_color_hex(state_colour(&j, &inst)), LV_PART_MAIN);

    char buf[64];
    fmt_when(buf, sizeof buf, &inst);
    lv_label_set_text(s_when_val, buf);
    if (inst.present) {
        lv_label_set_text_fmt(s_count_val, "%lu", (unsigned long)inst.entries);
        if (inst.operators) {
            lv_label_set_text_fmt(s_ops_val, "%lu", (unsigned long)inst.operators);
        } else {
            lv_label_set_text(s_ops_val, "-");
        }
        lv_label_set_text_fmt(s_size_val, "%lu KB", (unsigned long)(inst.bytes / 1024));
    } else {
        lv_label_set_text(s_count_val, "-");
        lv_label_set_text(s_ops_val, "-");
        lv_label_set_text(s_size_val, "-");
    }

    if (busy) {
        lv_obj_set_hidden(s_bar, false);
        lv_obj_set_hidden(s_bar_pct, false);
        lv_obj_set_hidden(s_bar_bytes, false);
        lv_bar_set_value(s_bar, j.pct, LV_ANIM_OFF);
        lv_label_set_text_fmt(s_bar_pct, "%d%%", j.pct);
        char line[80];
        int n = snprintf(line, sizeof line, "%lu", (unsigned long)(j.bytes / 1024));
        if (j.total) {
            n += snprintf(line + n, sizeof line - n, "/%lu", (unsigned long)(j.total / 1024));
        }
        n += snprintf(line + n, sizeof line - n, " KB");
        if (j.rate_bps) {
            n += snprintf(line + n, sizeof line - n, " · %lu kB/s", (unsigned long)(j.rate_bps / 1024));
        }
        if (j.eta_s >= 0) {
            snprintf(line + n, sizeof line - n, " · %lds", (long)j.eta_s);
        }
        lv_label_set_text(s_bar_bytes, line);
    } else {
        lv_obj_set_hidden(s_bar, true);
        lv_obj_set_hidden(s_bar_pct, true);
        lv_obj_set_hidden(s_bar_bytes, true);
    }

    /* The network is checked here too, before the button is touched. */
    const bool online = svc_adsb_db_online();
    lv_obj_set_hidden(s_warn, online || busy);

    lv_label_set_text(s_update_lbl, busy ? settings_d(D_VDB_CANCEL) : settings_d(D_VDB_UPDATE));
    const bool armed = busy || online;
    if (armed) {
        lv_obj_remove_state(s_update, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(s_update, LV_STATE_DISABLED);
    }
    const uint32_t color = armed && !busy ? 0x1f6feb : 0x21262d;
    lv_obj_set_style_bg_color(s_update, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_text_color(s_update_lbl, lv_color_hex(armed ? 0xffffff : 0x6e7681), LV_PART_MAIN);

    const bool can_delete = inst.present && !busy;
    if (can_delete) {
        lv_obj_remove_state(s_del, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(s_del, LV_STATE_DISABLED);
    }
    if (!can_delete && lv_obj_has_state(s_del, LV_STATE_USER_1)) {
        lv_obj_remove_state(s_del, LV_STATE_USER_1);
    }
    if (!lv_obj_has_state(s_del, LV_STATE_USER_1)) {
        lv_label_set_text(s_del_lbl, settings_d(D_VDB_DELETE));
    }
    lv_obj_set_style_text_color(s_del_lbl, lv_color_hex(can_delete ? 0xf0645f : 0x6e7681), LV_PART_MAIN);
}

static void destroy_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    s_state_val = s_when_val = s_count_val = s_ops_val = s_size_val = NULL;
    s_bar = s_bar_pct = s_bar_bytes = NULL;
    s_update = s_update_lbl = s_del = s_del_lbl = s_warn = NULL;
    /* Leaving the screen does not cancel the download (eight megabytes). */
}

static lv_obj_t *action(lv_obj_t *c, lv_event_cb_t cb, uint32_t bg, lv_obj_t **lbl_out)
{
    lv_obj_t *b = lv_button_create(c);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_height(b, 96);
    lv_obj_set_style_margin_top(b, 8, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_center(l);
    if (lbl_out) {
        *lbl_out = l;
    }
    return b;
}

static lv_obj_t *dim_value(lv_obj_t *c, int key)
{
    lv_obj_t *r = settings_row(c, settings_d(key));
    lv_obj_t *v = lv_label_create(r);
    lv_obj_set_style_text_color(v, lv_color_hex(0x7d8590), LV_PART_MAIN);
    return v;
}

void settings_aircraft_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root, settings_d(D_ADB));

    lv_obj_t *r = settings_row(c, settings_d(D_VDB_STATE));
    s_state_val = lv_label_create(r);
    s_when_val = dim_value(c, D_VDB_WHEN);
    s_count_val = dim_value(c, D_ADB);
    s_ops_val = dim_value(c, D_ADB_OPS);
    s_size_val = dim_value(c, D_VDB_SIZE);

    s_bar = lv_bar_create(c);
    lv_obj_set_width(s_bar, LV_PCT(100));
    lv_obj_set_height(s_bar, 8);
    lv_bar_set_range(s_bar, 0, 100);
    lv_obj_set_style_margin_top(s_bar, 8, LV_PART_MAIN);
    lv_obj_set_hidden(s_bar, true);

    lv_obj_t *line = lv_obj_create(c);
    lv_obj_remove_style_all(line);
    lv_obj_set_width(line, LV_PCT(100));
    lv_obj_set_height(line, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(line, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_bar_pct = lv_label_create(line);
    s_bar_bytes = lv_label_create(line);
    lv_obj_set_style_text_color(s_bar_pct, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_text_color(s_bar_bytes, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_bar_pct, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_bar_bytes, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_hidden(s_bar_pct, true);
    lv_obj_set_hidden(s_bar_bytes, true);

    settings_group_head(root, settings_q(Q_MANAGE));
    c = settings_card(root);
    s_warn = lv_label_create(c);
    lv_label_set_text(s_warn, settings_d(D_VDB_NEED_NET));
    lv_label_set_long_mode(s_warn, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_warn, LV_PCT(100));
    lv_obj_set_style_text_font(s_warn, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_warn, lv_color_hex(0xe3902b), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_warn, lv_color_hex(0x2b2412), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_warn, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_warn, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_warn, 16, LV_PART_MAIN);
    lv_obj_set_style_margin_top(s_warn, 8, LV_PART_MAIN);
    lv_obj_set_hidden(s_warn, true);

    s_update = action(c, update_cb, 0x1f6feb, &s_update_lbl);
    s_del = action(c, delete_cb, 0x21262d, &s_del_lbl);

    settings_hint(c, settings_d(D_ADB_NOTE));

    if (s_tick) {
        lv_timer_delete(s_tick);
    }
    s_tick = lv_timer_create(tick_cb, 300, NULL);
    s_previous_state = -1;
    tick_cb(NULL);

    lv_obj_add_event_cb(root, destroy_cb, LV_EVENT_DELETE, NULL);
}
