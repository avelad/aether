#include "os_core.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "board.h"
#include "nvs.h"
#include "os_ctrl.h"
#include "os_input.h"
#include "os_notify.h"
#include "svc_gnss.h"
#include "svc_scan.h"
#include "svc_trackers.h"
#include "os_time.h"
#include "os_ui.h"

#define OS_MAX_APPS  32
#define OS_MAX_VIEWS 6

static const os_app_t *s_apps[OS_MAX_APPS];
static int             s_app_count;
static const os_app_t *s_current;

static lv_obj_t *s_content;
static lv_obj_t *s_title;
static lv_obj_t *s_back;
static lv_obj_t *s_time;
static lv_obj_t *s_batt;
static lv_obj_t *s_unread_dot;

typedef struct {
    lv_obj_t *root;
    void (*on_destroy)(void);
    char title[40];
} view_entry_t;

static view_entry_t s_stack[OS_MAX_VIEWS];
static int          s_depth;

void os_app_register(const os_app_t *app)
{
    if (app != NULL && s_app_count < OS_MAX_APPS) s_apps[s_app_count++] = app;
}

int os_app_count(void) { return s_app_count; }

const os_app_t *os_app_at(int index)
{
    return (index >= 0 && index < s_app_count) ? s_apps[index] : NULL;
}

const os_app_t *os_app_find(const char *id)
{
    for (int i = 0; i < s_app_count; i++) {
        if (strcmp(s_apps[i]->id, id) == 0) return s_apps[i];
    }
    return NULL;
}

static lv_obj_t *make_view_root(bool opaque)
{
    lv_obj_t *root = lv_obj_create(s_content);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_radius(root, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    if (opaque) {
        lv_obj_set_style_bg_color(root, lv_color_hex(0x0e1116), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    } else {
        lv_obj_set_style_bg_opa(root, LV_OPA_TRANSP, LV_PART_MAIN);
    }
    return root;
}

static void update_navbar(void)
{
    if (s_depth <= 0) return;
    lv_label_set_text(s_title, s_stack[s_depth - 1].title);
    bool home = (s_depth == 1 && s_current != NULL &&
                 strcmp(s_current->id, "launcher") == 0);
    if (home) lv_obj_add_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    else      lv_obj_remove_flag(s_back, LV_OBJ_FLAG_HIDDEN);

    /* The whole bar goes on Home: there is nothing to go back to and the
     * launcher already says what it is. It reclaims 48 px for the grid. */
    lv_obj_t *bar = lv_obj_get_parent(s_title);
    if (home) lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
    else      lv_obj_remove_flag(bar, LV_OBJ_FLAG_HIDDEN);
}

static void clear_stack(void)
{
    for (int i = s_depth - 1; i >= 0; i--) {
        if (s_stack[i].on_destroy != NULL) s_stack[i].on_destroy();
        if (s_stack[i].root != NULL) lv_obj_delete(s_stack[i].root);
        s_stack[i].root = NULL;
        s_stack[i].on_destroy = NULL;
    }
    s_depth = 0;
}

static void back_event_cb(lv_event_t *e) { (void)e; os_view_pop(); }

void os_app_open(const char *id)
{
    const os_app_t *next = os_app_find(id);
    if (next == NULL) return;
    /* Apps stay shut while the resource they depend on is unavailable. */
    if (next->needs_sd && !board_sd_mounted()) return;
    if (next->needs_gps && !svc_gnss_enabled()) return;
    if (next->needs_radio && !os_radio_any(next->needs_radio)) return;

    clear_stack();
    s_current = next;

    lv_obj_t *root = make_view_root(false);
    s_stack[0].root = root;
    s_stack[0].on_destroy = next->on_destroy;
    strlcpy(s_stack[0].title, next->name(), sizeof(s_stack[0].title));
    s_depth = 1;
    update_navbar();

    if (next->on_create != NULL) next->on_create(root);
}

void os_view_push(const os_view_t *view)
{
    if (view == NULL || s_depth >= OS_MAX_VIEWS) return;
    lv_obj_t *root = make_view_root(true);
    s_stack[s_depth].root = root;
    s_stack[s_depth].on_destroy = view->on_destroy;
    strlcpy(s_stack[s_depth].title, view->title ? view->title : "",
            sizeof(s_stack[s_depth].title));
    s_depth++;
    update_navbar();
    if (view->on_create != NULL) view->on_create(root);
}

void os_view_pop(void)
{
    if (s_depth <= 1) { os_app_home(); return; }
    int top = s_depth - 1;
    if (s_stack[top].on_destroy != NULL) s_stack[top].on_destroy();
    if (s_stack[top].root != NULL) lv_obj_delete(s_stack[top].root);
    s_stack[top].root = NULL;
    s_stack[top].on_destroy = NULL;
    s_depth = top;
    update_navbar();
    /* Back at the app's own root, which was never rebuilt — tell it, so a list
     * the detail view just changed is not left showing yesterday's contents. */
    if (s_depth == 1 && s_current != NULL && s_current->on_resume != NULL)
        s_current->on_resume();
}

/* Rename the view that is on top.
 *
 * The title is copied at push time, which is right for a view about one fixed
 * thing and wrong for one whose subject changes underneath it: Music's
 * now-playing screen kept the nav bar on whatever track it was opened with,
 * so skipping to the next song left the old name sitting above the new cover. */
void os_view_set_title(const char *title)
{
    if (s_depth <= 0) return;
    char *slot = s_stack[s_depth - 1].title;
    if (strcmp(slot, title ? title : "") == 0) return;
    strlcpy(slot, title ? title : "", sizeof(s_stack[s_depth - 1].title));
    update_navbar();
}

int os_view_depth(void) { return s_depth; }

static void (*s_aircraft_notifier)(const char *key);
static void (*s_tracker_notifier)(const uint8_t addr[6]);
void os_core_set_tracker_notifier(void (*fn)(const uint8_t addr[6]))
{
    s_tracker_notifier = fn;
}

void os_core_set_aircraft_notifier(void (*fn)(const char *key))
{
    s_aircraft_notifier = fn;
}

const char *os_app_current(void) { return s_current ? s_current->id : ""; }

void os_app_home(void) { os_app_open("launcher"); }

void os_app_reload(void)
{
    if (s_current != NULL) os_app_open(s_current->id);
}

/* --- notification provider: resolve an app's look + open it --- */

static const char *notif_icon(const char *id)
{
    const os_app_t *a = os_app_find(id);
    return a ? a->icon : NULL;
}
static uint32_t notif_color(const char *id)
{
    const os_app_t *a = os_app_find(id);
    return (a && a->color) ? a->color : 0x30363d;
}
static const char *notif_name(const char *id)
{
    const os_app_t *a = os_app_find(id);
    return a ? a->name() : id;
}
static const os_notify_provider_t PROVIDER = {
    notif_icon, notif_color, notif_name, os_app_open,
};

/* --- status bar --- */

static void statusbar_cb(lv_event_t *e) { (void)e; os_notify_toggle_shade(); }

static void gesture_cb(lv_event_t *e)
{
    (void)e;
    lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
    if (dir == LV_DIR_BOTTOM)     os_notify_open_shade();  /* pull the shade */
    else if (dir == LV_DIR_RIGHT) os_view_pop();           /* edge-back      */
}

/* --- periodic work ------------------------------------------------------
 *
 * status_tick had grown into every recurring concern in the OS: the clock, the
 * battery, the unread dot, the card poll, the GPS poll, the radio transitions,
 * the scanner poll, the new-aircraft notification and the tracker watch. Each
 * new service added another `if`, in a function whose name promised the status
 * bar.
 *
 * A service registers what it needs doing instead, and the chain that grew
 * becomes a list that reads. Order is registration order, and nothing here may
 * assume otherwise: two ticks that must run in sequence are one tick. */
#define OS_MAX_TICKS 8

static struct { void (*fn)(void); const char *who; } s_ticks[OS_MAX_TICKS];
static int s_tick_n;

void os_core_add_tick(void (*fn)(void), const char *who)
{
    if (fn && s_tick_n < OS_MAX_TICKS) {
        s_ticks[s_tick_n].fn = fn;
        s_ticks[s_tick_n].who = who ? who : "?";
        s_tick_n++;
    }
}

/* Resources coming and going: the card, the receiver, the four radios. When one
 * changes, Home is rebuilt so its gated tiles follow, and an app that has just
 * lost what it needs is sent there. */
static void gates_tick(void)
{
    bool on_home = (s_current != NULL && strcmp(s_current->id, "launcher") == 0);
    /* No card-detect line, so poll. When the card comes or goes, rebuild Home
     * so the SD-gated apps and the banner follow. */
    static int sd_was = -1, gps_was = -1;
    static int32_t radio_was = -1;
    int sd_now = board_sd_poll() ? 1 : 0;
    int gps_now = svc_gnss_enabled() ? 1 : 0;

    /* All four radios at once. Watching only Remote ID was enough while it was
     * the only one; now switching Wi-Fi on turns Remote ID off underneath, and
     * a watcher that only looked at one flag would miss the app it just
     * stranded. */
    int32_t radio_now = (os_radio_on(OS_RADIO_RID)  ? OS_RADIO_RID  : 0)
                      | (os_radio_on(OS_RADIO_WIFI) ? OS_RADIO_WIFI : 0)
                      | (os_radio_on(OS_RADIO_BT)   ? OS_RADIO_BT   : 0)
                      | (os_radio_on(OS_RADIO_MESH) ? OS_RADIO_MESH : 0);

    if (sd_was != -1 && sd_now != sd_was && on_home) os_app_reload();
    /* Switching GPS off while a GPS app is open sends you home, so the app
     * can't sit there with a receiver it is no longer allowed to use. */
    if (gps_was != -1 && gps_now != gps_was) {
        if (!gps_now && s_current != NULL && s_current->needs_gps) os_app_home();
        else if (on_home) os_app_reload();
    }
    if (radio_now != radio_was) {
        /* Remote ID's service really does stop: the toggle is off, so nothing
         * may keep listening. svc_scan_start() clears the tables, so switching
         * back on begins from nothing rather than from what was overheard
         * before you said no. */
        if (radio_now & OS_RADIO_RID) svc_scan_start();
        else                          svc_scan_stop();
        if (radio_was != -1) {
            /* Home only if nothing the app accepts is left: the BLE scanner
             * survives Remote ID going off as long as Bluetooth came up. */
            if (s_current != NULL && s_current->needs_radio &&
                !os_radio_any(s_current->needs_radio)) os_app_home();
            else if (on_home) os_app_reload();
        }
    }
    sd_was = sd_now;
    gps_was = gps_now;
    radio_was = radio_now;

    /* Drive the scanner from here, not from whichever app happens to be open.
     * Starting it was already centralised, but the POLL was still an app's
     * side effect — four apps called svc_scan_poll() from their own timers and
     * nothing else did, so any other consumer read empty tables. Settings' new
     * Wi-Fi screen was the first to notice: the scanner was running and had
     * heard twelve networks, and the screen showed none.
     *
     * The apps still poll on their own faster tick for a list that moves; this
     * is what makes the tables true when none of them is on screen. */
}

/* The scanner is a service, so it is driven from here rather than by whichever
 * app happens to be open — four apps used to poll it from their own timers and
 * nothing else did, so any other consumer read empty tables. */
static void scan_tick(void)
{
    if (!svc_scan_running()) return;


    svc_scan_poll(lv_tick_get());
    /* Drain every arrival, not just one: a pack can introduce several
     * aircraft inside a single poll, and reporting one of four is worse
     * than reporting none. */
    char key[64];
    while (s_aircraft_notifier && svc_scan_take_new_aircraft(key, sizeof key))
        s_aircraft_notifier(key);

    /* The tracker watch rides the same scan — it transmits nothing and
     * needs no radio of its own. GNSS is what makes it mean anything: with
     * no fix it accumulates presence and never accuses, because "it was
     * near me for a while" is a waiting room, not a pursuit. */
    if (os_svc_enabled(OS_SVC_TRACKERS, OS_SVC_TRACKERS_DFLT)) {
        gnss_state_t g;
        svc_gnss_state(&g);
        svc_trackers_update(svc_scan_devices(), g.valid, g.lat, g.lon,
                            lv_tick_get());
        uint8_t addr[6];
        while (s_tracker_notifier && svc_trackers_take_alert(addr))
            s_tracker_notifier(addr);
    }
}

static void status_tick(lv_timer_t *t)
{
    (void)t;
    char b[16];
    os_time_clock(b, sizeof(b));
    lv_label_set_text(s_time, b);

    board_battery_t bat;
    if (board_battery_read(&bat) && bat.present) {
        snprintf(b, sizeof(b), "%d%%", bat.percent);
        lv_label_set_text(s_batt, b);
        /* Record when it reaches full (for Settings "last charged"), on the
         * 0->1 transition and only once the clock looks set. */
        static int was_full = -1;
        time_t now = time(NULL);
        if (bat.full && was_full == 0 && now > 1700000000) {
            nvs_handle_t h;
            if (nvs_open("battery", NVS_READWRITE, &h) == ESP_OK) {
                nvs_set_i64(h, "lastfull", (int64_t)now);
                nvs_commit(h);
                nvs_close(h);
            }
        }
        was_full = bat.full ? 1 : 0;
    } else {
        lv_label_set_text(s_batt, LV_SYMBOL_BATTERY_FULL);
    }

    if (os_notify_unread() > 0) lv_obj_remove_flag(s_unread_dot, LV_OBJ_FLAG_HIDDEN);
    else                        lv_obj_add_flag(s_unread_dot, LV_OBJ_FLAG_HIDDEN);

    /* Everything else periodic belongs to whoever registered it. */
    for (int i = 0; i < s_tick_n; i++) s_ticks[i].fn();
}

static lv_obj_t *bare_row(lv_obj_t *parent, int h, uint32_t bg)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_size(o, LV_PCT(100), h);
    lv_obj_set_style_radius(o, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_pad_hor(o, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(o, 0, LV_PART_MAIN);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

void os_core_start(void)
{
    os_ui_lock();

    /* The splash and the first-boot wizard built themselves on this same
     * screen; without clearing it their logo and spinner stay above the shell
     * forever. Their padding and alignment have to go too, or the status bar
     * starts 22 px in and centred. */
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0e1116), LV_PART_MAIN);
    lv_obj_set_style_pad_all(scr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(scr, 0, LV_PART_MAIN);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(scr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_add_event_cb(scr, gesture_cb, LV_EVENT_GESTURE, NULL);

    /* Status bar: time (left) + unread dot + battery (right). */
    lv_obj_t *sb = bare_row(scr, 28, 0x0b0e12);
    lv_obj_set_flex_flow(sb, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sb, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(sb, statusbar_cb, LV_EVENT_CLICKED, NULL);

    s_time = lv_label_create(sb);
    lv_obj_set_style_text_color(s_time, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_label_set_text(s_time, "--:--");

    lv_obj_t *right = lv_obj_create(sb);
    lv_obj_set_size(right, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(right, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(right, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(right, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(right, 6, LV_PART_MAIN);
    lv_obj_remove_flag(right, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(right, LV_OBJ_FLAG_SCROLLABLE);

    s_unread_dot = lv_obj_create(right);
    lv_obj_set_size(s_unread_dot, 8, 8);
    lv_obj_set_style_radius(s_unread_dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_unread_dot, lv_color_hex(0xe5484d), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_unread_dot, 0, LV_PART_MAIN);
    lv_obj_add_flag(s_unread_dot, LV_OBJ_FLAG_HIDDEN);

    s_batt = lv_label_create(right);
    lv_obj_set_style_text_color(s_batt, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_label_set_text(s_batt, LV_SYMBOL_BATTERY_FULL);

    /* Nav bar: back (left) + title (centre). */
    lv_obj_t *bar = bare_row(scr, 48, 0x161b22);
    /* Sits on the bar rather than on top of it: the theme's default filled
     * accent button shouted louder than the title it sits beside. Transparent
     * so it takes the bar's own colour, with a hairline to keep it a target,
     * and the pressed state is the only time it fills in. */
    s_back = lv_button_create(bar);
    lv_obj_align(s_back, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_bg_opa(s_back, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_back, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_back, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(s_back, 8, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_back, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_back, lv_color_hex(0x30363d), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(s_back, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_add_event_cb(s_back, back_event_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back_lbl = lv_label_create(s_back);
    lv_label_set_text(back_lbl, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(0xc9d1d9), LV_PART_MAIN);
    lv_obj_center(back_lbl);

    s_title = lv_label_create(bar);
    lv_obj_set_style_text_color(s_title, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_center(s_title);

    /* Content fills the rest. */
    s_content = lv_obj_create(scr);
    lv_obj_set_width(s_content, LV_PCT(100));
    lv_obj_set_flex_grow(s_content, 1);
    lv_obj_set_style_radius(s_content, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_content, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_content, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_content, 0, LV_PART_MAIN);
    lv_obj_remove_flag(s_content, LV_OBJ_FLAG_SCROLLABLE);

    os_notify_set_provider(&PROVIDER);
    os_notify_set_header_builder(os_ctrl_build);  /* control center in the shade */
    os_input_init();
    os_app_open("launcher");

    os_core_add_tick(gates_tick, "gates");
    os_core_add_tick(scan_tick, "scan");
    lv_timer_create(status_tick, 1000, NULL);
    status_tick(NULL);

    os_ui_unlock();
}
