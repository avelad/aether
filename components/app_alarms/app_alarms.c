/*
 * Alarms — the list and the editor, plus the screen that takes over when one
 * rings.
 *
 * The counting is not here. svc_alarms owns the schedule, the store and the
 * ringing, because "wake me at 06:45" only means anything if you can leave the
 * app — and apps are torn down when closed. This file edits records and draws
 * them.
 *
 * The ringing overlay is the exception, and it is why app_alarms_register()
 * must run at boot rather than when the app opens: the moment an alarm goes off
 * the app is almost certainly not running, and something still has to take the
 * screen. It lives on lv_layer_top() and is moved to the front, so it covers
 * the lock screen too — which also lives there, and would otherwise be drawn
 * over it.
 */
#include "app_alarms.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "os_audio.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_list.h"
#include "os_notify.h"
#include "os_power.h"
#include "os_time.h"
#include "os_ui.h"
#include "svc_alarms.h"

enum {
    A_NAME, A_WARN, A_NONE, A_ONCE, A_EVERY, A_NEW, A_EDIT, A_SAVE,
    A_DELETE, A_LABEL, A_REPEAT, A_SNOOZE, A_DISMISS, A_NEXT_IN, A_FULL,
    A_VIBRATE,
    A_COUNT,
};
static const char *const STR[OS_LANG_COUNT][A_COUNT] = {
    [OS_LANG_EN] = {[A_NAME] = "Alarms",
        [A_WARN] = "Rings only while the device is powered on — the screen may be off or locked.",
        [A_NONE] = "No alarms", [A_ONCE] = "Once", [A_EVERY] = "Every day", [A_NEW] = "New alarm", [A_EDIT] = "Edit alarm", [A_SAVE] = "Save",
        [A_DELETE] = "Delete alarm", [A_LABEL] = "Label", [A_REPEAT] = "Repeat", [A_SNOOZE] = "Snooze", [A_DISMISS] = "Dismiss",
        [A_NEXT_IN] = "Next in", [A_FULL] = "24 alarms is the limit", [A_VIBRATE] = "Vibrate"},
    [OS_LANG_ES] = {[A_NAME] = "Alarmas",
        [A_WARN] = "Solo suena con el equipo encendido — la pantalla puede estar apagada o bloqueada.",
        [A_NONE] = "Sin alarmas", [A_ONCE] = "Una vez", [A_EVERY] = "Todos los días", [A_NEW] = "Nueva alarma", [A_EDIT] = "Editar alarma",
        [A_SAVE] = "Guardar", [A_DELETE] = "Eliminar alarma", [A_LABEL] = "Etiqueta", [A_REPEAT] = "Repetir", [A_SNOOZE] = "Posponer",
        [A_DISMISS] = "Descartar", [A_NEXT_IN] = "Dentro de", [A_FULL] = "El límite son 24 alarmas", [A_VIBRATE] = "Vibración"},
    [OS_LANG_FR] = {[A_NAME] = "Alarmes",
        [A_WARN] = "Sonne uniquement si l'appareil est allumé — l'écran peut être éteint ou verrouillé.",
        [A_NONE] = "Aucune alarme", [A_ONCE] = "Une fois", [A_EVERY] = "Tous les jours", [A_NEW] = "Nouvelle alarme",
        [A_EDIT] = "Modifier l'alarme", [A_SAVE] = "Enregistrer", [A_DELETE] = "Supprimer l'alarme",
        [A_LABEL] = "Libellé", [A_REPEAT] = "Répéter", [A_SNOOZE] = "Rappel", [A_DISMISS] = "Ignorer", [A_NEXT_IN] = "Dans", [A_FULL] = "La limite est de 24 alarmes",
        [A_VIBRATE] = "Vibreur"},
    [OS_LANG_DE] = {[A_NAME] = "Wecker",
        [A_WARN] = "Klingelt nur bei eingeschaltetem Gerät — der Bildschirm darf aus oder gesperrt sein.",
        [A_NONE] = "Keine Wecker", [A_ONCE] = "Einmal", [A_EVERY] = "Täglich", [A_NEW] = "Neuer Wecker", [A_EDIT] = "Wecker bearbeiten",
        [A_SAVE] = "Sichern", [A_DELETE] = "Wecker löschen", [A_LABEL] = "Bezeichnung", [A_REPEAT] = "Wiederholen",
        [A_SNOOZE] = "Schlummern", [A_DISMISS] = "Beenden", [A_NEXT_IN] = "In", [A_FULL] = "24 Wecker sind das Maximum", [A_VIBRATE] = "Vibration"},
    [OS_LANG_IT] = {[A_NAME] = "Sveglie",
        [A_WARN] = "Suona solo con il dispositivo acceso — lo schermo può essere spento o bloccato.",
        [A_NONE] = "Nessuna sveglia", [A_ONCE] = "Una volta", [A_EVERY] = "Ogni giorno", [A_NEW] = "Nuova sveglia",
        [A_EDIT] = "Modifica sveglia", [A_SAVE] = "Salva", [A_DELETE] = "Elimina sveglia", [A_LABEL] = "Etichetta",
        [A_REPEAT] = "Ripeti", [A_SNOOZE] = "Posticipa", [A_DISMISS] = "Ignora", [A_NEXT_IN] = "Tra", [A_FULL] = "Il limite è 24 sveglie", [A_VIBRATE] = "Vibrazione"},
    [OS_LANG_PT] = {[A_NAME] = "Alarmes",
        [A_WARN] = "Só toca com o equipamento ligado — o ecrã pode estar desligado ou bloqueado.",
        [A_NONE] = "Sem alarmes", [A_ONCE] = "Uma vez", [A_EVERY] = "Todos os dias", [A_NEW] = "Novo alarme", [A_EDIT] = "Editar alarme",
        [A_SAVE] = "Guardar", [A_DELETE] = "Eliminar alarme", [A_LABEL] = "Etiqueta", [A_REPEAT] = "Repetir", [A_SNOOZE] = "Adiar",
        [A_DISMISS] = "Dispensar", [A_NEXT_IN] = "Dentro de", [A_FULL] = "O limite são 24 alarmes", [A_VIBRATE] = "Vibração"},
};
static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}
static const char *alarms_name(void) { return T(A_NAME); }

/* --- weekday order ---
 * The mask numbers days with Sunday as bit 0 (matching struct tm). The UI shows
 * them starting wherever the region setting says the week begins, which
 * os_time_week_start() reports as 0 = Monday. These two conventions meet here
 * and nowhere else. */
static int slot_to_mask_bit(int slot)
{
    int mon0 = (os_time_week_start() + slot) % 7;   /* 0 = Monday */
    return (mon0 + 1) % 7;                          /* 0 = Sunday, as the mask */
}
static const char *slot_name(int slot)
{
    return os_time_weekday_short((os_time_week_start() + slot) % 7);
}

/* --- shared bits --- */

static lv_obj_t *s_root;
static lv_obj_t *s_list;
static lv_obj_t *s_ring;          /* the takeover screen; may outlive the app */
static lv_timer_t *s_ring_timer;  /* keeps it in front of later arrivals    */
static int       s_edit_index;    /* -1 while adding */
static alarm_t   s_draft;

static void build_list(lv_obj_t *root);

static void fmt_time(const alarm_t *a, char *buf, size_t n)
{
    if (os_time_is_24h()) {
        snprintf(buf, n, "%02d:%02d", a->hour, a->minute);
    } else {
        int h = a->hour % 12;
        if (h == 0) h = 12;
        snprintf(buf, n, "%d:%02d %s", h, a->minute, a->hour < 12 ? "AM" : "PM");
    }
}

/* "Once" / "Every day" / "Mon Tue Wed" — the days in the user's week order. */
static void fmt_days(const alarm_t *a, char *buf, size_t n)
{
    if (a->days == 0) { strlcpy(buf, T(A_ONCE), n); return; }
    if ((a->days & ALARM_EVERY_DAY) == ALARM_EVERY_DAY) {
        strlcpy(buf, T(A_EVERY), n);
        return;
    }
    buf[0] = '\0';
    for (int s = 0; s < 7; s++) {
        if (!(a->days & (1u << slot_to_mask_bit(s)))) continue;
        if (buf[0]) strlcat(buf, " ", n);
        strlcat(buf, slot_name(s), n);
    }
}

/* --- the ringing takeover --------------------------------------------------
 *
 * Built on lv_layer_top() and moved to the front so it covers the lock screen,
 * which lives on the same layer. Torn down on snooze or dismiss, leaving
 * whatever was underneath — the lock screen or the launcher — exactly as it
 * was, which is what a phone does. */

/* Staying on top is not a one-off. lv_layer_top() has other tenants — the lock
 * screen, the notification banner, the keyboard — and whoever is created LAST
 * is drawn last. Moving to the front once only wins against what already
 * exists: let the screen time out while an alarm is ringing and the lock
 * appears straight over it, which is exactly how "it does not come to the
 * front" was reported. So the overlay re-asserts itself for as long as it is
 * up. The check keeps it from invalidating the screen every tick. */
static void ring_top_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_ring) return;
    lv_obj_t *top = lv_layer_top();
    uint32_t n = lv_obj_get_child_count(top);
    if (n && lv_obj_get_child(top, n - 1) == s_ring) return;
    lv_obj_move_foreground(s_ring);
}

static void ring_close(void)
{
    if (s_ring_timer) { lv_timer_delete(s_ring_timer); s_ring_timer = NULL; }
    if (s_ring) { lv_obj_delete(s_ring); s_ring = NULL; }
}

static void snooze_cb(lv_event_t *e) { (void)e; svc_alarms_snooze(); ring_close(); }
static void dismiss_cb(lv_event_t *e) { (void)e; svc_alarms_dismiss(); ring_close(); }

static lv_obj_t *ring_button(lv_obj_t *parent, const char *txt, uint32_t bg,
                             uint32_t fg, bool wide, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    /* Shorter and narrower in landscape, where the height is the scarce axis. */
    lv_obj_set_size(b, wide ? LV_PCT(52) : LV_PCT(76), wide ? 52 : 78);
    lv_obj_set_style_radius(b, wide ? 26 : 39, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, lv_color_hex(fg), LV_PART_MAIN);
    lv_obj_set_style_text_font(l, &aether_font_16, LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

static void ring_build(void *unused)
{
    (void)unused;
    if (s_ring) return;
    int idx = svc_alarms_ringing_index();
    if (idx < 0) return;
    alarm_t a;
    if (!svc_alarms_get(idx, &a)) return;

    s_ring = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_ring, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_ring, lv_color_hex(0x0b0e12), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ring, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_ring, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_ring, 0, LV_PART_MAIN);
    lv_obj_remove_flag(s_ring, LV_OBJ_FLAG_SCROLLABLE);
    /* Layer-top does not inherit the theme font — see docs/APP-PATTERN.md. */
    lv_obj_set_style_text_font(s_ring, &aether_font_16, LV_PART_MAIN);
    /* Above the lock screen, which is also parented here. */
    lv_obj_move_foreground(s_ring);

    /* Laid out, not nailed to fixed offsets. The first version placed the icon,
     * the time and the buttons at absolute distances that only added up in
     * portrait; in landscape the icon sat on top of the digits and the buttons
     * ran off the bottom. A flex column with a compact landscape variant adds
     * up at both shapes. */
    bool wide = lv_display_get_horizontal_resolution(NULL) >
                lv_display_get_vertical_resolution(NULL);

    lv_obj_set_flex_flow(s_ring, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_ring, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(s_ring, wide ? 12 : 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_ring, wide ? 8 : 16, LV_PART_MAIN);

    lv_obj_t *icon = lv_label_create(s_ring);
    lv_label_set_text(icon, AETHER_SYM_BELL);
    lv_obj_set_style_text_font(icon, &aether_icons_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(icon, lv_color_hex(0xf59f0b), LV_PART_MAIN);

    char buf[24];
    fmt_time(&a, buf, sizeof(buf));
    lv_obj_t *t = lv_label_create(s_ring);
    lv_label_set_text(t, buf);
    lv_obj_set_style_text_font(t, &aether_display_48, LV_PART_MAIN);
    lv_obj_set_style_text_color(t, lv_color_hex(0xffffff), LV_PART_MAIN);

    lv_obj_t *lbl = lv_label_create(s_ring);
    lv_label_set_text(lbl, a.label[0] ? a.label : T(A_NAME));
    lv_obj_set_style_text_color(lbl, lv_color_hex(0x9aa4b2), LV_PART_MAIN);

    char snz[32];
    snprintf(snz, sizeof(snz), "%s %d min", T(A_SNOOZE), svc_alarms_snooze_minutes());
    ring_button(s_ring, snz, 0x21262d, 0xe6edf3, wide, snooze_cb);
    ring_button(s_ring, T(A_DISMISS), 0xe5484d, 0xffffff, wide, dismiss_cb);

    if (s_ring_timer) lv_timer_delete(s_ring_timer);
    s_ring_timer = lv_timer_create(ring_top_cb, 200, NULL);
}

/* Called from the alarms task, so it cannot touch LVGL directly.
 *
 * lv_async_call() is not a free pass: it links a node into an LVGL list, so it
 * needs the UI lock exactly as any other LVGL call from a foreign task does.
 * Without it this races the render loop and corrupts the heap — which is how it
 * showed up, as a malloc "pointer being freed was not allocated" the moment an
 * alarm went off. ring_build itself runs inside lv_timer_handler and must NOT
 * take the lock; the recursive mutex would allow it, but the caller already
 * holds it. */
static void on_ring(void)
{
    os_power_wake();
    os_ui_lock();
    lv_async_call(ring_build, NULL);
    os_ui_unlock();
}

/* --- editor --- */

static lv_obj_t *s_hour_roller, *s_min_roller, *s_label_ta;
static lv_obj_t *s_day_btn[7];

static void day_cb(lv_event_t *e)
{
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    uint8_t bit = (uint8_t)(1u << slot_to_mask_bit(slot));
    s_draft.days ^= bit;
    lv_obj_t *b = lv_event_get_target(e);
    bool on = (s_draft.days & bit) != 0;
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
    lv_obj_t *l = lv_obj_get_child(b, 0);
    if (l) lv_obj_set_style_text_color(l, lv_color_hex(on ? 0xffffff : 0x6b7480),
                                       LV_PART_MAIN);
}

/* Snooze length is a device setting, not a per-alarm one — nobody wants a
 * different nine minutes depending on which alarm woke them. It sits in the
 * editor because that is where you think about it. */
static void snooze_len_cb(lv_event_t *e)
{
    static const int SNOOZE[6] = {5, 9, 10, 15, 20, 30};
    uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i < 6) svc_alarms_set_snooze_minutes(SNOOZE[i]);
}

static void vibrate_cb(lv_event_t *e)
{
    s_draft.vibrate = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
}

static void save_cb(lv_event_t *e)
{
    (void)e;
    s_draft.hour = (uint8_t)lv_roller_get_selected(s_hour_roller);
    s_draft.minute = (uint8_t)lv_roller_get_selected(s_min_roller);
    s_draft.enabled = true;
    const char *txt = s_label_ta ? lv_textarea_get_text(s_label_ta) : "";
    strlcpy(s_draft.label, txt ? txt : "", sizeof(s_draft.label));

    if (s_edit_index < 0) svc_alarms_add(&s_draft);
    else                  svc_alarms_set(s_edit_index, &s_draft);
    os_input_hide();
    os_view_pop();
}

static void delete_cb(lv_event_t *e)
{
    (void)e;
    if (s_edit_index >= 0) svc_alarms_remove(s_edit_index);
    os_input_hide();
    os_view_pop();
}

static lv_obj_t *section(lv_obj_t *parent, const char *title)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, title);
    lv_obj_set_style_text_color(l, lv_color_hex(0x8a949e), LV_PART_MAIN);
    return l;
}

static void build_editor(lv_obj_t *root)
{
    lv_obj_set_style_pad_all(root, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(root, 12, LV_PART_MAIN);
    /* os_core hands out view roots with scrolling OFF. The editor is taller
     * than the screen in landscape — rollers, seven day circles, a switch, a
     * label field and two buttons against ~390 px — so everything below the
     * days was simply unreachable. */
    lv_obj_add_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);

    /* Time. Two infinite rollers rather than a keypad: an alarm is set by
     * spinning to a time, not by typing one. */
    lv_obj_t *row = lv_obj_create(root);
    lv_obj_set_size(row, LV_PCT(100), 180);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    char hopts[24 * 4 + 1] = {0};
    for (int h = 0; h < 24; h++) {
        char b[8];
        snprintf(b, sizeof(b), "%02d%s", h, h < 23 ? "\n" : "");
        strlcat(hopts, b, sizeof(hopts));
    }
    char mopts[60 * 4 + 1] = {0};
    for (int m = 0; m < 60; m++) {
        char b[8];
        snprintf(b, sizeof(b), "%02d%s", m, m < 59 ? "\n" : "");
        strlcat(mopts, b, sizeof(mopts));
    }

    s_hour_roller = lv_roller_create(row);
    lv_roller_set_options(s_hour_roller, hopts, LV_ROLLER_MODE_INFINITE);
    lv_roller_set_visible_row_count(s_hour_roller, 3);
    lv_obj_set_style_text_font(s_hour_roller, &aether_display_48, LV_PART_SELECTED);
    lv_obj_align(s_hour_roller, LV_ALIGN_CENTER, -80, 0);
    lv_roller_set_selected(s_hour_roller, s_draft.hour, LV_ANIM_OFF);
    /* Spinning a roller is a drag, and LVGL turns a drag into a gesture that
     * bubbles to the screen — where the shell reads downward as "open the
     * control centre". Setting the time kept pulling the shade down. */
    lv_obj_remove_flag(s_hour_roller, LV_OBJ_FLAG_GESTURE_BUBBLE);

    s_min_roller = lv_roller_create(row);
    lv_roller_set_options(s_min_roller, mopts, LV_ROLLER_MODE_INFINITE);
    lv_roller_set_visible_row_count(s_min_roller, 3);
    lv_obj_set_style_text_font(s_min_roller, &aether_display_48, LV_PART_SELECTED);
    lv_obj_align(s_min_roller, LV_ALIGN_CENTER, 80, 0);
    lv_roller_set_selected(s_min_roller, s_draft.minute, LV_ANIM_OFF);
    lv_obj_remove_flag(s_min_roller, LV_OBJ_FLAG_GESTURE_BUBBLE);

    /* Repeat: seven circles, in the user's week order. */
    section(root, T(A_REPEAT));
    lv_obj_t *days = lv_obj_create(root);
    lv_obj_set_size(days, LV_PCT(100), 78);
    lv_obj_set_style_bg_opa(days, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(days, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(days, 0, LV_PART_MAIN);
    lv_obj_remove_flag(days, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(days, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(days, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    for (int s = 0; s < 7; s++) {
        bool on = (s_draft.days & (1u << slot_to_mask_bit(s))) != 0;
        lv_obj_t *b = lv_button_create(days);
        lv_obj_set_size(b, 62, 62);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(on ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(b, day_cb, LV_EVENT_CLICKED, (void *)(intptr_t)s);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, slot_name(s));
        lv_obj_set_style_text_color(l, lv_color_hex(on ? 0xffffff : 0x6b7480), LV_PART_MAIN);
        lv_obj_center(l);
        s_day_btn[s] = b;
    }

    lv_obj_t *vrow = lv_obj_create(root);
    lv_obj_set_size(vrow, LV_PCT(100), 56);
    lv_obj_set_style_bg_color(vrow, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(vrow, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(vrow, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(vrow, 10, LV_PART_MAIN);
    lv_obj_remove_flag(vrow, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *vlbl = lv_label_create(vrow);
    lv_label_set_text(vlbl, T(A_VIBRATE));
    lv_obj_align(vlbl, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *vsw = lv_switch_create(vrow);
    lv_obj_align(vsw, LV_ALIGN_RIGHT_MID, 0, 0);
    if (s_draft.vibrate) lv_obj_add_state(vsw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(vsw, vibrate_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *srow = lv_obj_create(root);
    lv_obj_set_size(srow, LV_PCT(100), 56);
    lv_obj_set_style_bg_color(srow, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(srow, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(srow, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(srow, 10, LV_PART_MAIN);
    lv_obj_remove_flag(srow, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *slbl = lv_label_create(srow);
    lv_label_set_text(slbl, T(A_SNOOZE));
    lv_obj_align(slbl, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *sdd = lv_dropdown_create(srow);
    lv_obj_set_width(sdd, 130);
    lv_obj_align(sdd, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_dropdown_set_options(sdd, "5 min\n9 min\n10 min\n15 min\n20 min\n30 min");
    static const int SNOOZE[6] = {5, 9, 10, 15, 20, 30};
    int cur = svc_alarms_snooze_minutes();
    for (int i = 0; i < 6; i++) if (SNOOZE[i] == cur) lv_dropdown_set_selected(sdd, i);
    lv_obj_add_event_cb(sdd, snooze_len_cb, LV_EVENT_VALUE_CHANGED, NULL);

    section(root, T(A_LABEL));
    s_label_ta = lv_textarea_create(root);
    lv_obj_set_width(s_label_ta, LV_PCT(100));
    lv_textarea_set_one_line(s_label_ta, true);
    lv_textarea_set_max_length(s_label_ta, ALARM_LABEL_MAX - 1);
    lv_textarea_set_text(s_label_ta, s_draft.label);
    os_input_bind(s_label_ta);

    lv_obj_t *save = lv_button_create(root);
    lv_obj_set_width(save, LV_PCT(100));
    lv_obj_set_style_bg_color(save, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_add_event_cb(save, save_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sl = lv_label_create(save);
    lv_label_set_text(sl, T(A_SAVE));
    lv_obj_center(sl);

    if (s_edit_index >= 0) {
        lv_obj_t *del = lv_button_create(root);
        lv_obj_set_width(del, LV_PCT(100));
        lv_obj_set_style_bg_color(del, lv_color_hex(0x2b1416), LV_PART_MAIN);
        lv_obj_add_event_cb(del, delete_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *dl = lv_label_create(del);
        lv_label_set_text(dl, T(A_DELETE));
        lv_obj_set_style_text_color(dl, lv_color_hex(0xe5484d), LV_PART_MAIN);
        lv_obj_center(dl);
    }
}

static void editor_destroy(void)
{
    os_input_hide();
    s_hour_roller = s_min_roller = s_label_ta = NULL;
    for (int i = 0; i < 7; i++) s_day_btn[i] = NULL;
}

static void open_editor(int index)
{
    s_edit_index = index;
    if (index < 0) {
        memset(&s_draft, 0, sizeof(s_draft));
        /* Start at the current time, not at an arbitrary 07:00: the rollers are
         * then already near wherever the user is heading, and "in ten minutes"
         * costs two flicks instead of a journey. */
        time_t t = time(NULL);
        struct tm lt;
        localtime_r(&t, &lt);
        s_draft.hour = (uint8_t)lt.tm_hour;
        s_draft.minute = (uint8_t)lt.tm_min;
        s_draft.enabled = true;
        s_draft.vibrate = true;
    } else if (!svc_alarms_get(index, &s_draft)) {
        return;
    }
    os_view_t v = {
        .title = T(index < 0 ? A_NEW : A_EDIT),
        .on_create = build_editor,
        .on_destroy = editor_destroy,
    };
    os_view_push(&v);
}

/* --- list --- */

static void new_cb(lv_event_t *e)
{
    (void)e;
    /* svc_alarms_add() returns -1 at the cap. Saying nothing would look like a
     * broken button. */
    if (svc_alarms_count() >= ALARM_MAX) {
        os_notify_post("alarms", OS_NOTE_WARN, T(A_NAME), T(A_FULL));
        return;
    }
    open_editor(-1);
}
static void row_cb(lv_event_t *e) { open_editor((int)(intptr_t)lv_event_get_user_data(e)); }

static void toggle_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_target(e);
    svc_alarms_set_enabled(i, lv_obj_has_state(sw, LV_STATE_CHECKED));
    if (s_list) os_list_refresh(s_list);
}

static void list_row(lv_obj_t *parent, int index, void *user)
{
    (void)user;
    alarm_t a;
    if (!svc_alarms_get(index, &a)) return;

    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_size(row, LV_PCT(100), 108);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 8, LV_PART_MAIN);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(row, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);

    /* The one that will actually ring next, so "next in 8 h" has something to
     * point at. Only meaningful among the enabled ones. */
    bool is_next = (index == svc_alarms_next_index());
    uint32_t fg = a.enabled ? (is_next ? 0x30d158 : 0xffffff) : 0x6b7480;

    char buf[24];
    fmt_time(&a, buf, sizeof(buf));
    lv_obj_t *t = lv_label_create(row);
    lv_label_set_text(t, buf);
    lv_obj_set_style_text_font(t, &aether_display_48, LV_PART_MAIN);
    lv_obj_set_style_text_color(t, lv_color_hex(fg), LV_PART_MAIN);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 0, -12);

    char days[64];
    fmt_days(&a, days, sizeof(days));
    lv_obj_t *d = lv_label_create(row);
    lv_label_set_text(d, days);
    lv_obj_set_style_text_color(d, lv_color_hex(a.enabled ? 0x8a949e : 0x545d68),
                                LV_PART_MAIN);
    lv_obj_align(d, LV_ALIGN_LEFT_MID, 0, 30);

    if (a.label[0]) {
        lv_obj_t *l = lv_label_create(row);
        lv_label_set_text(l, a.label);
        lv_obj_set_style_text_color(l, lv_color_hex(a.enabled ? 0x8a949e : 0x545d68),
                                    LV_PART_MAIN);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 210, -12);
    }

    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, -4, 0);
    if (a.enabled) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, toggle_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)index);
}

static void build_list(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);

    /* The limitation, stated rather than discovered. It stays on screen: this
     * is not a first-run tip, it is what the feature does and does not do. */
    lv_obj_t *warn = lv_obj_create(root);
    lv_obj_set_size(warn, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(warn, lv_color_hex(0x1c2128), LV_PART_MAIN);
    lv_obj_set_style_border_width(warn, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(warn, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(warn, 12, LV_PART_MAIN);
    lv_obj_remove_flag(warn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *wl = lv_label_create(warn);
    lv_label_set_text(wl, T(A_WARN));
    lv_label_set_long_mode(wl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(wl, LV_PCT(100));
    lv_obj_set_style_text_color(wl, lv_color_hex(0xf59f0b), LV_PART_MAIN);

    /* What the service already knows, said out loud. Without it the list is a
     * set of times and the user does the arithmetic. */
    int32_t due = svc_alarms_next_in();
    if (due > 0) {
        char nx[64];
        int h = (int)(due / 3600), m = (int)((due % 3600) / 60);
        if (h > 0) snprintf(nx, sizeof(nx), "%s %d h %d min", T(A_NEXT_IN), h, m);
        else       snprintf(nx, sizeof(nx), "%s %d min", T(A_NEXT_IN), m < 1 ? 1 : m);
        lv_obj_t *nl = lv_label_create(root);
        lv_label_set_text(nl, nx);
        lv_obj_set_style_text_color(nl, lv_color_hex(0x8a949e), LV_PART_MAIN);
        lv_obj_set_style_pad_left(nl, 14, LV_PART_MAIN);
        lv_obj_set_style_pad_top(nl, 8, LV_PART_MAIN);
    }

    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_set_size(bar, LV_PCT(100), 48);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bar, 6, LV_PART_MAIN);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *add = lv_button_create(bar);
    lv_obj_set_size(add, 44, 36);
    lv_obj_align(add, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_color(add, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(add, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(add, new_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *pl = lv_label_create(add);
    lv_label_set_text(pl, LV_SYMBOL_PLUS);
    lv_obj_set_style_text_color(pl, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_center(pl);

    int n = svc_alarms_count();
    if (n == 0) {
        lv_obj_t *empty = lv_label_create(root);
        lv_label_set_text(empty, T(A_NONE));
        lv_obj_set_style_text_color(empty, lv_color_hex(0x6b7480), LV_PART_MAIN);
        lv_obj_set_style_pad_all(empty, 24, LV_PART_MAIN);
        s_list = NULL;
        return;
    }

    s_list = os_list_create(root);
    lv_obj_set_flex_grow(s_list, 1);
    os_list_set(s_list, n, list_row, NULL);
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    build_list(root);
}

/* The editor is a pushed view, so coming back does NOT rebuild the root — the
 * new alarm would simply not be in the list. */
static void on_resume(void)
{
    if (!s_root) return;
    lv_obj_clean(s_root);
    s_list = NULL;
    build_list(s_root);
}

static void on_destroy(void)
{
    /* Deliberately NOT ring_close(): the takeover belongs to the service, not
     * to this app, and closing the app while an alarm rings must not silence
     * it. */
    s_root = NULL;
    s_list = NULL;
    editor_destroy();
}

static const os_app_t ALARMS_APP = {
    .id = "alarms",
    .name = alarms_name,
    .icon = AETHER_SYM_BELL,
    .color = 0xf59f0b,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_resume = on_resume,
};

void app_alarms_register(void)
{
    os_app_register(&ALARMS_APP);
    /* Installed at boot, not on open: when an alarm rings the app is almost
     * certainly closed, and something still has to take the screen. */
    svc_alarms_set_ring_cb(on_ring);
}
