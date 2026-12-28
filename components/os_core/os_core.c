#include "aether_font.h"
#include "aether_icons.h"
#include "os_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "board.h"
#include "nvs.h"
#include "os_ctrl.h"
#include "os_input.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_notify.h"
#include "os_palette.h"
#include "os_power.h"
#include "svc_gnss.h"
#include "svc_scan.h"
#include "svc_adsb.h"
#include "svc_net.h"
#include "os_update.h"
#include "svc_trackers.h"
#include "os_time.h"
#include "os_glyph.h"
#include "os_ui.h"
#include "os_fmt.h"
#include "os_label.h"
#include "vendor_db.h"

/* The status bar's own: Meshtastic, a radio at work, the external antenna. */
#define C_MESH    0x7048e8
#define C_RADIO   0x3fc1b0
#define C_ANTENNA 0x9b7bff

#define OS_MAX_VIEWS 6

/* Grown as apps register: there is no cap, because the card can hold any
 * number of apps (os_appload) and Home pages through however many there are. */
static const os_app_t **s_apps;
static int s_app_count;
static int s_app_cap;
static const os_app_t *s_current;

static lv_obj_t *s_content;
static lv_obj_t *s_back;
static lv_obj_t *s_home;
static lv_obj_t *s_navbar;
static void publish_bottom_inset(void);
static void statusbar_layout(bool wide);
static lv_obj_t *s_band;
static lv_obj_t *s_statusbar;
static lv_obj_t *s_sb_left;    /* clock + date */
static lv_obj_t *s_sb_right;   /* s_sb_icons + s_sb_power */
static lv_obj_t *s_sb_icons;   /* what is listening, and the unread dot */
static lv_obj_t *s_sb_power;   /* battery glyph and percentage */
static lv_obj_t *s_time;
static lv_obj_t *s_date;
static lv_obj_t *s_batt;
static lv_obj_t *s_batt_icon;
static lv_obj_t *s_mesh_icon;    /* the glyph and, over its corner, s_mesh_pause */
static lv_obj_t *s_mesh_glyph;
static lv_obj_t *s_mesh_pause;
/* Who holds a radio chip (os_svc.h, "who has which chip"): one icon a claim,
 * at most CHIP_ICONS of them, then "+N". */
#define CHIP_ICONS 4
static lv_obj_t *s_chip_icon[CHIP_ICONS];
static uint32_t s_chip_col[CHIP_ICONS];
static lv_obj_t *s_chip_more;
#ifndef AETHER_SIM
#include "sdkconfig.h"
#endif
/* The LoRa antenna on the MMCX socket. V1 alone has the selector (board.h,
 * the SKY13453), so the label exists only there. */
#if defined(AETHER_SIM) || (defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
                               !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2))
#define OS_CORE_ANT_SELECTOR 1
static lv_obj_t *s_ant_ext;
#endif
static lv_obj_t *s_rid_icon, *s_wifi_icon, *s_bt_icon, *s_gnss_icon, *s_serving_icon;
static bool s_serving;
static lv_obj_t *s_unread_dot;

typedef struct {
    lv_obj_t *root;
    void (*on_destroy)(void);
    bool (*on_back)(void);
} view_entry_t;

static view_entry_t s_stack[OS_MAX_VIEWS];
static int s_depth;

void os_app_register(const os_app_t *app)
{
    if (app == NULL) {
        return;
    }
    if (s_app_count == s_app_cap) {
        const int cap = s_app_cap ? s_app_cap * 2 : 64;
        const os_app_t **grown = realloc(s_apps, (size_t)cap * sizeof *grown);
        if (!grown) {
            printf("E os_core: no memory to register %s\n", app->id);
            return;
        }
        s_apps = grown;
        s_app_cap = cap;
    }
    s_apps[s_app_count++] = app;
}

int os_app_count(void)
{
    return s_app_count;
}

const os_app_t *os_app_at(int index)
{
    return (index >= 0 && index < s_app_count) ? s_apps[index] : NULL;
}

const char *os_app_name(const os_app_t *app)
{
    if (app->name_for) {
        return app->name_for(app);
    }
    return app->name ? app->name() : app->id;
}

const os_app_t *os_app_find(const char *id)
{
    for (int i = 0; i < s_app_count; i++) {
        if (strcmp(s_apps[i]->id, id) == 0) {
            return s_apps[i];
        }
    }
    return NULL;
}

bool os_app_hardware_present(const os_app_t *app)
{
    if (!app) {
        return false;
    }
    if (app->present_for) {
        return app->present_for(app);
    }
    if (app->present) {
        return app->present();
    }
    return !app->needs_keyboard || board_keyboard_present();
}

static lv_obj_t *make_view_root(bool opaque)
{
    lv_obj_t *root = lv_obj_create(s_content);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_radius(root, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    /* THE ROUNDED CORNERS, IN THE ONE PLACE EVERY APP ROOT IS MADE.
     *
     * Sideways the bars do not cover them -- Home hides the navigation bar
     * entirely -- so app content reaches the curve and loses its corner to it.
     * Every app would otherwise have to know that, which is the definition of
     * a thing that belongs in the shell. Only on the long axis, and only when
     * the display is turned: upright the bars still have it covered. */
    const int deg = os_ui_rotation_applied();
    if (deg == 90 || deg == 270) {
        lv_obj_set_style_pad_hor(root, OS_SAFE_CORNER, LV_PART_MAIN);
    }
    lv_obj_set_scrollable(root, false);
    if (opaque) {
        lv_obj_set_style_bg_color(root, lv_color_hex(os_ui_color_bg()), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    } else {
        lv_obj_set_style_bg_opa(root, LV_OPA_TRANSP, LV_PART_MAIN);
    }
    return root;
}

static void update_navbar(void)
{
    if (s_depth <= 0) {
        return;
    }
    bool home = (s_depth == 1 && s_current != NULL && strcmp(s_current->id, "launcher") == 0);
    if (home) {
        lv_obj_set_hidden(s_back, true);
    } else {
        lv_obj_set_hidden(s_back, false);
    }

    /* The whole bar goes on Home: back has nowhere to go and you are already
     * home. It returns its 96 px to the grid — UI-DESIGN §5.
     *
     * The STATUS bar stays, because the clock lives there and it is the shade's
     * tap target in both orientations. Only the navigation bar hides. */
    if (s_navbar == NULL) {
        return;
    }
    if (home) {
        lv_obj_set_hidden(s_navbar, true);
    } else {
        lv_obj_set_hidden(s_navbar, false);
    }
    publish_bottom_inset();
}

/* What a bottom sheet has to clear. Nothing sideways — the bar is a rail at the
 * side then — and nothing on Home, where it is hidden. os_modal cannot work
 * this out for itself without depending on the shell, so the shell says it. */
static void publish_bottom_inset(void)
{
    const bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    const bool showing = s_navbar != NULL && !lv_obj_is_hidden(s_navbar);
    os_modal_set_bottom_inset((!wide && showing) ? 96 : 0);
}

/* A sheet lives on the top layer, not in the view: it goes with the app whose
 * callbacks it would call. */
static void clear_stack(void)
{
    os_modal_close();
    for (int i = s_depth - 1; i >= 0; i--) {
        if (s_stack[i].on_destroy != NULL) {
            s_stack[i].on_destroy();
        }
        if (s_stack[i].root != NULL) {
            lv_obj_delete(s_stack[i].root);
        }
        s_stack[i].root = NULL;
        s_stack[i].on_destroy = NULL;
        s_stack[i].on_back = NULL;
    }
    s_depth = 0;
}

/* Portrait: a column, bar across the bottom, 96 px tall.
 * Landscape: a row, rail down one side, 96 px wide.
 *
 * Called on every size change rather than once at boot, because the simulator
 * and the device both rotate live. */
static void reflow_chrome(void)
{
    if (s_band == NULL || s_navbar == NULL) {
        return;
    }
    const bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);

    statusbar_layout(wide);
    lv_obj_set_flex_flow(s_band, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_flow(s_navbar, wide ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
    /* With the camera hole the rail's middle third is under the glass's hole
     * (landscape is 90° only, rail on the right), so home takes the lower
     * third and the middle stays empty. Portrait keeps the side by side keys. */
    lv_obj_set_flex_align(s_navbar,
        (wide && os_ui_camera_cutout()) ? LV_FLEX_ALIGN_SPACE_BETWEEN : LV_FLEX_ALIGN_START,
        LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* Thirds along whichever axis the rail runs. */
    lv_obj_set_size(s_back, wide ? LV_PCT(100) : LV_PCT(33), wide ? LV_PCT(33) : LV_PCT(100));
    lv_obj_set_size(s_home, wide ? LV_PCT(100) : LV_PCT(33), wide ? LV_PCT(33) : LV_PCT(100));

    if (wide) {
        lv_obj_set_size(s_navbar, 96, LV_PCT(100));
        lv_obj_set_style_border_side(s_navbar, LV_BORDER_SIDE_LEFT, LV_PART_MAIN);
        lv_obj_set_size(s_content, LV_SIZE_CONTENT, LV_PCT(100));
        /* The thirds centre home on their own, in both orientations and with
         * one rule: back first, home second, the last
         * third empty -- except under the camera hole, above. */
        lv_obj_set_ignore_layout(s_home, false);
    } else {
        lv_obj_set_size(s_navbar, LV_PCT(100), 96);
        lv_obj_set_style_border_side(s_navbar, LV_BORDER_SIDE_TOP, LV_PART_MAIN);
        lv_obj_set_size(s_content, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_ignore_layout(s_home, false);
    }
    lv_obj_set_flex_grow(s_content, 1);
    publish_bottom_inset();
    /* The control centre lives on lv_layer_top() and is built at open time, so
     * nothing here would otherwise reach it: rotating with it showing left it
     * in the previous orientation's geometry until it was closed and reopened
     * by hand. */
    os_notify_reflow_shade();
}

static void band_resize_cb(lv_event_t *e)
{
    (void)e;
    reflow_chrome();
}

static void back_event_cb(lv_event_t *e)
{
    (void)e;
    os_view_pop();
}

/* Home is a jump, not a pop: from three views deep inside Settings it goes
 * straight to the launcher rather than unwinding one screen per tap. */
static void home_event_cb(lv_event_t *e)
{
    (void)e;
    os_app_home();
}

/* One navigation key: 96 x 96, transparent so it takes the bar's colour, and
 * filled only while pressed. The whole square is the target — the glyph is
 * centred in it rather than being it. */
static lv_obj_t *nav_key(lv_obj_t *parent, const char *glyph, lv_event_cb_t cb)
{
    /* A THIRD OF THE BAR, NOT A 96 PX SQUARE.
     *
     * Two keys sat at one end as squares, which left most of the bar dead and
     * both icons crowded into a corner -- and this screen HAS rounded corners,
     * so a target near one is partly outside the glass.
     *
     * The bar is divided in three whether or not there are three keys: back
     * takes the first third, home the second, and the third stays empty against
     * the day something belongs there. Each key is the whole third, so the
     * touch area is a third of the bar rather than a 96 px island in it, and
     * the icon sits in the middle of its own third -- at one sixth and one half
     * of the width, both comfortably clear of the curve. */
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(33), LV_PCT(100));
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_BTN), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, glyph);
    /* OUR icon set, not LVGL's FontAwesome. Mixing the two is what put the two
     * keys 11 px out of line with each other — measured on a frame, the arrow
     * sat on its key's centre and the house sat below it, because FontAwesome
     * draws arrows on the em and its house on the baseline. Material Symbols
     * draws every glyph on one grid, which is why the launcher's tiles line up. */
    lv_obj_set_style_text_font(l, &aether_icons_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

void os_app_open(const char *id)
{
    const os_app_t *next = os_app_find(id);
    if (next == NULL) {
        return;
    }
    /* Apps stay shut while the resource they depend on is unavailable. */
    if (next->needs_sd && !board_sd_mounted()) {
        return;
    }
    if (next->needs_gps && !svc_gnss_enabled()) {
        return;
    }
    if (next->needs_internet) {
        net_status_t net;
        svc_net_get(&net);
        if (!net.connected) {
            return;
        }
    }
    if (next->needs_radio && !os_radio_usable(next->needs_radio)) {
        return;
    }
    if (!os_app_hardware_present(next)) {
        return;
    }

    os_input_set_view(NULL);
    clear_stack();
    /* Whatever the app that just closed was holding is not held any more,
     * whether or not it said so (os_svc.h, "who has which chip"). */
    os_chip_release_foreground();
    s_current = next;

    lv_obj_t *root = make_view_root(false);
    s_stack[0].root = root;
    s_stack[0].on_destroy = next->on_destroy;
    s_depth = 1;
    update_navbar();

    os_input_set_view(root);
    if (next->on_create != NULL) {
        next->on_create(root);
    }
}

void os_view_push(const os_view_t *view)
{
    if (view == NULL || s_depth >= OS_MAX_VIEWS) {
        return;
    }
    lv_obj_t *root = make_view_root(true);
    s_stack[s_depth].root = root;
    s_stack[s_depth].on_destroy = view->on_destroy;
    s_stack[s_depth].on_back = view->on_back;
    s_depth++;
    update_navbar();
    os_input_set_view(root);
    if (view->on_create != NULL) {
        view->on_create(root);
    }
}

void os_view_pop(void)
{
    if (s_depth <= 1) {
        /* The app gets first refusal, but only here -- see on_back's note. */
        if (s_current != NULL && s_current->on_back != NULL && s_current->on_back()) {
            return;
        }
        os_app_home();
        return;
    }
    int top = s_depth - 1;
    /* The callback may switch apps and destroy this stack. Do not touch the
     * old view after a handled return. */
    if (s_stack[top].on_back && s_stack[top].on_back()) {
        return;
    }
    os_input_set_view(NULL);
    if (s_stack[top].on_destroy != NULL) {
        s_stack[top].on_destroy();
    }
    if (s_stack[top].root != NULL) {
        lv_obj_delete(s_stack[top].root);
    }
    s_stack[top].root = NULL;
    s_stack[top].on_destroy = NULL;
    s_stack[top].on_back = NULL;
    s_depth = top;
    os_input_set_view(s_stack[top - 1].root);
    update_navbar();
    /* Back at the app's own root, which was never rebuilt — tell it, so a list
     * the detail view just changed is not left showing yesterday's contents. */
    if (s_depth == 1 && s_current != NULL && s_current->on_resume != NULL) {
        s_current->on_resume();
    }
}

int os_view_depth(void)
{
    return s_depth;
}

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

const char *os_app_current(void)
{
    return s_current ? s_current->id : "";
}

void os_app_home(void)
{
    const os_app_t *home = os_app_find("launcher");
    if (home && home->on_home) {
        home->on_home();
    }
    os_app_open("launcher");
}

void os_app_reload(void)
{
    if (s_current != NULL) {
        os_app_open(s_current->id);
    }
}

/* --- notification provider: resolve an app's look + open it --- */

static const char *notif_icon(const char *id)
{
    const os_app_t *a = os_app_find(id);
    return a ? a->icon : NULL;
}
static const void *notif_icon_img(const char *id)
{
    const os_app_t *a = os_app_find(id);
    return a ? a->icon_img : NULL;
}
static uint32_t notif_color(const char *id)
{
    const os_app_t *a = os_app_find(id);
    return (a && a->color) ? a->color : OS_C_LINE;
}
static const char *notif_name(const char *id)
{
    const os_app_t *a = os_app_find(id);
    return a ? os_app_name(a) : id;
}
static const os_notify_provider_t PROVIDER = {
    notif_icon,
    notif_color,
    notif_name,
    os_app_open,
    notif_icon_img,
};

/* --- the §2 touch exemption ---
 *
 * A user flag rather than a list inside the checker, because a list in the
 * checker is a place to add names to make a build go green, and this has to
 * read as a claim made where the control is built. User flag 0
 * (LV_OBJ_FLAG_USER_1) is otherwise unused in this OS. */
#define OS_TOUCH_EXEMPT_BIT 0

void os_touch_exempt(lv_obj_t *obj)
{
    if (obj) {
        lv_obj_set_user_flag(obj, OS_TOUCH_EXEMPT_BIT, true);
    }
}

bool os_touch_is_exempt(const lv_obj_t *obj)
{
    return obj && lv_obj_get_user_flag((lv_obj_t *)obj, OS_TOUCH_EXEMPT_BIT);
}

/* --- status bar --- */

static void statusbar_cb(lv_event_t *e)
{
    (void)e;
    /* An ignored horizontal swipe must not become a shade-toggle tap. */
    if (os_ui_was_drag()) {
        return;
    }
    os_notify_toggle_shade();
}

static void gesture_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    if (dir != LV_DIR_BOTTOM) {
        return;
    }

    /* THE DRAG WAS OPENING THE SHADE AND THE RELEASE WAS CLOSING IT.
     *
     * LVGL sends LV_EVENT_GESTURE while the finger moves and LV_EVENT_CLICKED
     * when it lifts on the same object -- and the status bar's click handler is
     * os_notify_toggle_shade(). So a swipe down opened the shade and then the
     * release toggled it shut, which is why it "opened and closed itself" most
     * of the time and only worked when the finger happened to land somewhere
     * else. lv_indev_wait_release() ends this press for LVGL's purposes: no
     * click, no scroll, nothing further until the finger comes up. */
    lv_indev_wait_release(indev);

    os_notify_open_shade();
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

static struct {
    void (*fn)(void);
    const char *who;
} s_ticks[OS_MAX_TICKS];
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
/* Set when the Wi-Fi switch goes on, cleared when the rejoin walk has actually
 * been asked for. See the bottom of gates_tick(). */
static bool s_autojoin_due;

/* After a change that may have taken away what the open app needs: send it
 * home when it did, or rebuild Home when that is the screen showing. */
static void gate_follow(bool lost, bool on_home)
{
    if (lost) {
        os_app_home();
    } else if (on_home) {
        os_app_reload();
    }
}
static bool app_lacks_hardware(void)
{
    return s_current != NULL && !os_app_hardware_present(s_current);
}
static bool app_lacks_radio(void)
{
    return s_current != NULL && s_current->needs_radio && !os_radio_usable(s_current->needs_radio);
}
/* THE ACCESSORY, ONCE A SECOND. board_keyboard_probe() brings one up the
 * moment it turns up and costs a GPIO read once it has; the rotation hold
 * follows from it, and does nothing when nothing has changed. This is the
 * tick that already watches the card and the radios for exactly this kind
 * of change, so the keyboard belongs on it rather than on a fifth timer.
 *
 * THE KEYBOARD-GATED APPS FOLLOW THE ACCESSORY. Unlike the rotation hold,
 * this changes what is ON Home: NFC (and whatever else rides the expansion)
 * appears when the keyboard is plugged in and vanishes when it is pulled, so
 * Home is rebuilt on the change and an app left open without its hardware
 * is sent back. */
static void keyboard_gate(bool on_home)
{
    static int kbd_was = -1;
    const bool kbd_now = board_keyboard_probe();
    os_ui_keyboard_landscape_apply(kbd_now);
    const int kbd_i = kbd_now ? 1 : 0;
    if (kbd_was != -1 && kbd_i != kbd_was) {
        /* A keyboard that has just come up has its backlight parked low; push
         * the remembered level at it, here rather than only in Settings, which
         * is rarely the screen that is open when one is plugged in. */
        if (kbd_now) {
            os_power_kbd_apply();
        }
        gate_follow(!kbd_now && app_lacks_hardware(), on_home);
    }
    kbd_was = kbd_i;
}
/* HARDWARE IDENTIFIED AFTER HOME WAS DRAWN. The LoRa chip is probed by
 * svc_mesh seconds into boot, and an app that rides on it (Espectro on the
 * LR2021) must appear then, not at the next unrelated reload. */
static void lora_gate(bool on_home)
{
    static int lora_was = -1;
    const int lora_now = (int)board_lora_kind();
    if (lora_was != -1 && lora_now != lora_was) {
        gate_follow(app_lacks_hardware(), on_home);
    }
    lora_was = lora_now;
}
static void net_gate(bool on_home)
{
    static int net_was = -1;
    net_status_t net;
    svc_net_get(&net);
    const int net_now = net.connected ? 1 : 0;
    if (net_was != -1 && net_now != net_was) {
        gate_follow(!net_now && s_current != NULL && s_current->needs_internet, on_home);
    }
    net_was = net_now;
}
/* A RADIO CAN GO UNUSABLE WITH ITS SWITCH STILL ON: the boot sync finding
 * the C6 on its factory firmware, seconds after Home was drawn. */
static void unusable_gate(bool on_home)
{
    static uint32_t unusable_was;
    const uint32_t unusable_now = os_radio_unusable();
    if (unusable_now != unusable_was) {
        gate_follow(app_lacks_radio(), on_home);
    }
    unusable_was = unusable_now;
}
/* All four radios at once. Watching only Remote ID was enough while it was
 * the only one; now switching Wi-Fi on turns Remote ID off underneath, and
 * a watcher that only looked at one flag would miss the app it just
 * stranded. */
static int32_t radios_on(void)
{
    return (os_radio_on(OS_RADIO_RID) ? OS_RADIO_RID : 0) | (os_radio_on(OS_RADIO_WIFI) ? OS_RADIO_WIFI : 0) |
           (os_radio_on(OS_RADIO_BT) ? OS_RADIO_BT : 0) | (os_radio_on(OS_RADIO_MESH) ? OS_RADIO_MESH : 0);
}
static void radios_changed(int32_t radio_now, int32_t radio_was, bool on_home)
{
    /* ONE RADIO, TWO REASONS TO HAVE IT ON.
     *
     * This asked only about Remote ID, three lines above a comment saying
     * "the BLE scanner survives Remote ID going off as long as Bluetooth
     * came up" -- which it did not: turning Remote ID off and Bluetooth on
     * stopped the receiver, and the BLE app went quiet with both its
     * toggles apparently in order.
     *
     * SCANNERS §8.1 is why one test serves all three: Remote ID,
     * the BLE scanner and the Wi-Fi survey listen to exactly the same air
     * and differ only in which frames survive the filter. Whichever toggle
     * is on, the same co-processor mode is what serves it -- and which
     * table a sighting is allowed to reach is decided in svc_scan, where
     * the toggles can be read one at a time.
     *
     * Stopping still clears the tables, so switching back on begins from
     * nothing rather than from what was overheard before you said no. */
    if (radio_now & (OS_RADIO_RID | OS_RADIO_BT | OS_RADIO_WIFI)) {
        svc_scan_start();
    } else {
        svc_scan_stop();
    }

    /* WI-FI CAME ON, SO THE NETWORKS THAT ASKED TO BE REJOINED GET THEIR
     * CHANCE -- here, and nowhere else in the OS.
     *
     * This is the one moment at which rejoining is not a surprise: the
     * person who moved this switch is the person deciding that this device
     * may be on a network, at the moment they decide it. Nothing else in
     * the OS may join one.
     *
     * INCLUDING THE FIRST TICK AFTER A BOOT, which is why radio_was == -1
     * is not excluded. A device left with the toggle on comes back with the
     * toggle on; treating that as "not switched on" would make the setting
     * mean "until you reboot", which nobody would guess and nobody wants.
     *
     * svc_net does the rest -- which networks, in what order, and when to
     * stop trying. Nothing about that belongs in a UI tick. */
    /* MINUS ONE IS "NOTHING YET", NOT "EVERYTHING WAS ON".
     *
     * radio_was starts at -1 as a first-tick sentinel, and -1 has every bit
     * set -- so !(radio_was & OS_RADIO_WIFI) was false on the one tick that
     * matters and rejoining never became due after a reboot. Toggling by
     * hand worked, which is exactly what made it look like the store or the
     * radio rather than an integer used two ways. */
    const int32_t was = (radio_was == -1) ? 0 : radio_was;
    if ((radio_now & OS_RADIO_WIFI) && !(was & OS_RADIO_WIFI)) {
        s_autojoin_due = true;
    }
    /* AND OFF MEANS OFF THE NETWORK: with Bluetooth still on, the
     * co-processor keeps its power, and without this the station would stay
     * associated behind a Wi-Fi toggle reading off.
     * (Airplane mode reaches the same call through os_svc's release.) */
    if (!(radio_now & OS_RADIO_WIFI) && (was & OS_RADIO_WIFI)) {
        svc_net_wifi_disconnect();
    }
    /* The boot sync waits for a co-processor radio when none was on. */
    if ((radio_now & OS_RADIO_C6) && !(was & OS_RADIO_C6)) {
        os_update_radio_on();
    }
    /* Home only if nothing the app accepts is left: the BLE scanner
     * survives Remote ID going off as long as Bluetooth came up. */
    if (radio_was != -1) {
        gate_follow(app_lacks_radio(), on_home);
    }
}
static void gates_tick(void)
{
    bool on_home = (s_current != NULL && strcmp(s_current->id, "launcher") == 0);
    /* No card-detect line, so poll. When the card comes or goes, rebuild Home
     * so the SD-gated apps and the banner follow. */
    static int sd_was = -1;
    static int gps_was = -1;
    static int32_t radio_was = -1;
    keyboard_gate(on_home);
    lora_gate(on_home);

    int sd_now = board_sd_poll() ? 1 : 0;
    int gps_now = svc_gnss_enabled() ? 1 : 0;
    net_gate(on_home);
    unusable_gate(on_home);
    os_update_poll();
    int32_t radio_now = radios_on();

    if (sd_was != -1 && sd_now != sd_was) {
        /* The vendor tables are on the card: a card in or out changes whether
         * a scanner can name a maker. */
        vendor_db_init();
        if (on_home) {
            os_app_reload();
        }
    }
    /* Switching GPS off while a GPS app is open sends you home, so the app
     * can't sit there with a receiver it is not allowed to use. */
    if (gps_was != -1 && gps_now != gps_was) {
        gate_follow(!gps_now && s_current != NULL && s_current->needs_gps, on_home);
    }
    if (radio_now != radio_was) {
        radios_changed(radio_now, radio_was, on_home);
    }
    /* HELD UNTIL THERE IS SOMETHING TO ASK. The switch going on is a one-frame
     * event and the Wi-Fi backend is installed a few lines after os_core_start()
     * -- so at boot the trigger could land before there was anything to trigger,
     * and the single chance was spent. Kept as a debt instead, paid on the first
     * tick where the backend exists. */
    if (s_autojoin_due && svc_net_wifi_available()) {
        s_autojoin_due = false;
        svc_net_wifi_autojoin();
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
 * app happens to be open; otherwise any consumer that is not an app would read
 * empty tables. */
static void scan_tick(void)
{
    if (!svc_scan_running()) {
        return;
    }

    svc_scan_poll(lv_tick_get());
    /* Drain every arrival, not just one: a pack can introduce several
     * aircraft inside a single poll, and reporting one of four is worse
     * than reporting none. */
    char key[64];
    while (s_aircraft_notifier && svc_scan_take_new_aircraft(key, sizeof key)) {
        s_aircraft_notifier(key);
    }

    /* The tracker watch rides the same scan — it transmits nothing and
     * needs no radio of its own. GNSS is what makes it mean anything: with
     * no fix it accumulates presence and never accuses, because "it was
     * near me for a while" is a waiting room, not a pursuit. */
    if (os_svc_enabled(OS_SVC_TRACKERS, OS_SVC_TRACKERS_DFLT)) {
        gnss_state_t g;
        svc_gnss_state(&g);
        /* The parser keeps its last state after the receiver stops, so the
         * fix must also be recent to be a position at all. */
        const trk_fix_t fix = {
            .valid = g.valid && svc_gnss_recent_fix(3000),
            .three_d = g.fix == GNSS_FIX_3D,
            .hdop = g.hdop,
            .sats_used = g.sats_used,
            .lat = g.lat,
            .lon = g.lon,
        };
        svc_trackers_update(svc_scan_devices(), &fix, lv_tick_get());
        uint8_t addr[6];
        while (s_tracker_notifier && svc_trackers_take_alert(addr)) {
            s_tracker_notifier(addr);
        }
    }
}

/* SETTING A LABEL INVALIDATES IT, WHETHER OR NOT THE TEXT CHANGED.
 *
 * lv_label_set_text() frees the old string, copies the new one and marks the
 * area dirty; it never compares. So a once-a-second tick that writes the same
 * "14:00" and the same "97%" redraws both every second for fifty-nine of every
 * sixty. Measured on the board: the clock and the battery were two of the five
 * rectangles being flushed every second on a screen where nothing was moving.
 *
 * Nobody would write it this way deliberately -- it is what you get when the
 * tick is the only place the value is known. */
static void set_text_if_changed(lv_obj_t *l, const char *txt)
{
    if (!l) {
        return;
    }
    const char *cur = lv_label_get_text(l);
    if (cur && strcmp(cur, txt) == 0) {
        return;
    }
    lv_label_set_text(l, txt);
}

/* One glyph in the status cluster, hidden until something says otherwise. */
static lv_obj_t *status_icon(lv_obj_t *parent, const char *glyph, uint32_t col)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, glyph);
    lv_obj_set_style_text_font(l, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(col), LV_PART_MAIN);
    lv_obj_set_hidden(l, true);
    return l;
}

/* Shown or hidden without touching it when it is already right: toggling a
 * flag invalidates, and these are evaluated once a second. */
static void icon_show(lv_obj_t *l, bool on)
{
    if (!l) {
        return;
    }
    const bool hidden = lv_obj_is_hidden(l);
    if (on == !hidden) {
        return;
    }
    if (on) {
        lv_obj_set_hidden(l, false);
    } else {
        lv_obj_set_hidden(l, true);
    }
}

void os_core_set_serving(bool on)
{
    s_serving = on;
    icon_show(s_serving_icon, on);
}

/* The Air traffic app's id: its LR2021 claim is drawn as the one air-traffic
 * icon (traffic_icon_refresh), not as a chip icon of its own. */
#define TRAFFIC_OWNER "traffic"

/* WHO HAS EACH CHIP, from the owner registry: the owning app's own icon, teal
 * while it receives, red while it transmits, and a dim amber for a background
 * claim that is waiting for an app to give the LR2021 back. */
static void chip_icons_refresh(void)
{
    os_chip_use_t all[OS_CHIP_USES_MAX];
    os_chip_use_t u[OS_CHIP_USES_MAX];
    const int na = os_chip_uses(all, OS_CHIP_USES_MAX);
    int n = 0;
    for (int i = 0; i < na; i++) {
        if (strcmp(all[i].owner, TRAFFIC_OWNER) != 0) {
            u[n++] = all[i];
        }
    }
    for (int i = 0; i < CHIP_ICONS; i++) {
        if (!s_chip_icon[i]) {
            continue;
        }
        if (i >= n) {
            icon_show(s_chip_icon[i], false);
            continue;
        }
        const os_app_t *app = os_app_find(u[i].owner);
        const bool waiting = u[i].background && u[i].chip == OS_CHIP_LORA && !board_lora_lent_to_background();
        uint32_t col;
        if (u[i].tx) {
            col = OS_C_BAD;
        } else if (waiting) {
            col = 0x8a6d1f;
        } else {
            col = C_RADIO;
        }
        os_glyph_set(s_chip_icon[i], app && app->icon ? app->icon : AETHER_SYM_SUBGHZ, app ? app->icon_img : NULL);
        if (col != s_chip_col[i]) {
            os_glyph_set_color(s_chip_icon[i], col);
            s_chip_col[i] = col;
        }
        icon_show(s_chip_icon[i], true);
    }
    if (s_chip_more) {
        if (n > CHIP_ICONS) {
            char b[16];
            snprintf(b, sizeof b, "+%d", n - CHIP_ICONS);
            set_text_if_changed(s_chip_more, b);
        }
        icon_show(s_chip_more, n > CHIP_ICONS);
    }
}

/* ONE ICON FOR AIR TRAFFIC, the app's own, as on its control-centre tile:
 * Remote ID on the co-processor and the LR2021's choice are two halves of one
 * app, and two glyphs for it -- a radar and the app's -- read as two things.
 * Teal while either half receives; the dim amber of a waiting claim only when
 * the LR2021 is all there is and an app has it. */
static void traffic_icon_refresh(void)
{
    if (!s_rid_icon) {
        return;
    }
    os_chip_use_t u[OS_CHIP_USES_MAX];
    const int n = os_chip_uses(u, OS_CHIP_USES_MAX);
    bool lr = false, lr_waiting = false;
    for (int i = 0; i < n; i++) {
        if (strcmp(u[i].owner, TRAFFIC_OWNER) != 0) {
            continue;
        }
        lr = true;
        lr_waiting = u[i].background && u[i].chip == OS_CHIP_LORA && !board_lora_lent_to_background();
    }
    const bool rid = os_radio_on(OS_RADIO_RID);
    static uint32_t shown;
    const uint32_t col = rid || !lr_waiting ? C_RADIO : 0x8a6d1f;
    if (col != shown) {
        lv_obj_set_style_text_color(s_rid_icon, lv_color_hex(col), LV_PART_MAIN);
        shown = col;
    }
    icon_show(s_rid_icon, rid || lr);
}

/* THE TWO KEYS THAT ARE NOT TEXT, and the seam that lets os_input hand them
 * over: it cannot call this file, because this file already requires it.
 *
 * The logo key is Home and the microphone key opens the Recorder, which are
 * the two the accessory has printed on it. Nothing else on the matrix means
 * anything to the OS -- the rest is somebody typing, and typing belongs to
 * whatever has focus. */
static void key_action(int key)
{
    if (key == BOARD_KEY_LOGO) {
        os_app_home();
        return;
    }
    /* os_app_open() refuses on its own if the Recorder is gated -- no
     * microphone, say -- which is the right answer to a key nobody can act on:
     * nothing happens and no screen changes underneath. */
    if (key == BOARD_KEY_RECORD) {
        os_app_open("recorder");
        return;
    }
    /* Esc with no field being edited is the back key: a modal first, as a
     * tap outside it would, then the view stack. */
    if (key == BOARD_KEY_ESC) {
        if (os_modal_is_open()) {
            os_modal_close();
        } else {
            os_view_pop();
        }
        return;
    }
}

/* ONE GLYPH PER POWER STATE, AND THE COLOUR ON TOP.
 *
 * The shape says where the power comes from and the colour says whether to
 * worry (colour alone cannot tell charging from "full on a cable"):
 *   on battery      bars for the level; green, amber below 35 %, red below 15
 *   charging        the bolt, blue
 *   full on cable   the plug, green: nothing left to put in
 *   cable, no pack  the plug, blue, and no percentage to show -- which is also
 *                   what the battery switch being off looks like (board.cpp)
 *   cable, settling the plug, blue, with the percentage: the few seconds
 *                   after a switch or a plug before the gauge says which
 * There is no "paused for temperature": the gauge's CHGINH reads its own die
 * and the charger ignores it, measured (board.cpp). 
 * On a cable is its own state and outranks the level, because a device at 15%
 * and charging is not in the trouble that 15% alone means. */
static void battery_glyph(const board_battery_t *bat, const char **glyph, uint32_t *col)
{
    if (!bat->present) {
        *glyph = AETHER_SYM_PLUG;
        *col = OS_C_LINK;
        return;
    }
    if (bat->charging) {
        *glyph = AETHER_SYM_BATT_CHG;
        *col = OS_C_LINK;
        return;
    }
    if (bat->external) {
        *glyph = AETHER_SYM_PLUG;
        *col = bat->full ? OS_C_GOOD : OS_C_LINK;
        return;
    }

    static const char *const bars[] = {
        AETHER_SYM_BATT_0,
        AETHER_SYM_BATT_1,
        AETHER_SYM_BATT_2,
        AETHER_SYM_BATT_3,
        AETHER_SYM_BATT_4,
        AETHER_SYM_BATT_5,
        AETHER_SYM_BATT_6,
    };
    int pct;
    if (bat->percent < 0) {
        pct = 0;
    } else if (bat->percent > 100) {
        pct = 100;
    } else {
        pct = bat->percent;
    }
    /* Rounded UP so a battery with anything left never draws empty, and the
     * outline is only full from 95 %. */
    int n = (pct * 6 + 94) / 95;
    *glyph = pct >= 95 ? AETHER_SYM_BATTERY : bars[n > 6 ? 6 : n];
    uint32_t color;
    if (pct < 15) {
        color = OS_C_BAD;
    } else if (pct < 35) {
        color = OS_C_WARN;
    } else {
        color = OS_C_GOOD;
    }
    *col = color;
}

static void status_tick(lv_timer_t *t)
{
    (void)t;
    char b[16];
    os_time_clock(b, sizeof(b));
    set_text_if_changed(s_time, b);

    if (s_date) {
        char date[32];
        os_time_date(date, sizeof(date));
        set_text_if_changed(s_date, date);
    }

    board_battery_t bat;
    const bool have_bat = board_battery_read(&bat);
    if (have_bat) {
        const char *glyph;
        uint32_t col;
        battery_glyph(&bat, &glyph, &col);
        if (bat.present) {
            os_fmt_percent(b, sizeof(b), bat.percent, 0);
        } else {
            b[0] = '\0';
        }
        set_text_if_changed(s_batt, b);

        /* The colour too: setting a style invalidates as readily as setting
         * text, and this one changes about four times in a discharge. */
        static uint32_t shown_col = 0xFFFFFFFF;
        if (s_batt_icon) {
            set_text_if_changed(s_batt_icon, glyph);
            if (col != shown_col) {
                lv_obj_set_style_text_color(s_batt_icon, lv_color_hex(col), LV_PART_MAIN);
                shown_col = col;
            }
            lv_obj_set_hidden(s_batt_icon, false);
        }
    }
    if (have_bat && bat.present) {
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
    } else if (!have_bat) {
        /* No gauge: say nothing rather than draw a full battery that is a
         * guess. */
        set_text_if_changed(s_batt, "");
        if (s_batt_icon) {
            lv_obj_set_hidden(s_batt_icon, true);
        }
    }

    /* THE TOGGLE IS THE AUTHORITY, NOT AIRPLANE MODE. Setting airplane mode
     * switches every radio off, so os_radio_on() already accounts for it --
     * and switching one back on by hand afterwards is allowed and remembered,
     * exactly as on a phone (os_svc.h). Asking "not flying AND on" would hide
     * a radio that is genuinely listening, which is the one thing these icons
     * exist to prevent. */
    traffic_icon_refresh();
    icon_show(s_wifi_icon, os_radio_on(OS_RADIO_WIFI));
    icon_show(s_bt_icon, os_radio_on(OS_RADIO_BT));

    /* THE RECEIVER, NOT THE SETTING. svc_gnss_running() is "powered right
     * now": the supervisor turns it on when an app asks and lets it go a while
     * after, so this appears while a fix is being worked for and goes out when
     * it stops -- which is the thing worth knowing, since that is when it is
     * drawing current. Enabled-but-idle shows nothing. */
    icon_show(s_gnss_icon, svc_gnss_running());
    icon_show(s_serving_icon, s_serving);

    /* Meshtastic, on or off -- and when on, listening or lent. A mesh node
     * whose radio is off looks exactly like one nobody is talking to, and so
     * does one whose LR2021 the Walkie has: switched on is not in use. Lent,
     * the glyph dims and a pause mark sits on its corner. */
    const bool mesh_on = os_radio_on(OS_RADIO_MESH);
    const bool mesh_lent = mesh_on && board_lora_lent();
    icon_show(s_mesh_icon, mesh_on);
    icon_show(s_mesh_pause, mesh_lent);
    static int mesh_lent_shown = -1;
    if (s_mesh_glyph && (int)mesh_lent != mesh_lent_shown) {
        lv_obj_set_style_text_color(
            s_mesh_glyph, lv_color_hex(mesh_lent ? 0x4a3a8a : C_MESH), LV_PART_MAIN);
        mesh_lent_shown = mesh_lent;
    }
    chip_icons_refresh();
    os_ctrl_chip_tick();
#ifdef OS_CORE_ANT_SELECTOR
    /* EXT FOR AS LONG AS THE SWITCH IS ON THE SOCKET, whatever is running:
     * the next thing to transmit on that radio -- Meshtastic, Sub-GHz, the
     * Walkie -- goes out through it. Drawn after the icons of what uses that
     * antenna, so it reads as theirs. */
    icon_show(s_ant_ext, board_lora_antenna() == BOARD_ANT_EXTERNAL);
#endif

    if (os_notify_unread() > 0) {
        lv_obj_set_hidden(s_unread_dot, false);
    } else {
        lv_obj_set_hidden(s_unread_dot, true);
    }

    /* Everything else periodic belongs to whoever registered it. */
    for (int i = 0; i < s_tick_n; i++) {
        s_ticks[i].fn();
    }
}

/* A transparent, unclickable group inside the status bar. Clickable would
 * swallow the tap that opens the shade: LVGL events do not bubble. */
static lv_obj_t *sb_cluster(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_size(o, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(o, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_row(o, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

/* The status bar in its two shapes (UI-DESIGN §4, "The camera hole").
 *
 * One line, 48 px: clock, date centred, cluster at the right end.
 * Ears, OS_CUTOUT_SAFE_TOP tall, portrait on a glass with the camera hole:
 * the hole sits in the middle of the bar, so nothing may be centred. The
 * left ear stacks the clock over the date, the right ear the battery over
 * the listening icons, and each ear stops OS_CUTOUT_CLEAR short of the ring.
 * The bar is taller rather than the content cut around the hole: every app
 * then starts below it without knowing it exists. */
static void statusbar_layout(bool wide)
{
    if (s_statusbar == NULL) {
        return;
    }
    const bool ears = !wide && os_ui_camera_cutout();

    lv_obj_set_height(s_statusbar, ears ? OS_CUTOUT_SAFE_TOP : OS_STATUSBAR_H);
    lv_obj_set_flex_align(s_statusbar, LV_FLEX_ALIGN_SPACE_BETWEEN,
        ears ? LV_FLEX_ALIGN_START : LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    if (ears) {
        const int32_t w = lv_display_get_horizontal_resolution(NULL);
        int32_t ear = OS_CUTOUT_CX - OS_CUTOUT_D / 2 - OS_CUTOUT_CLEAR - OS_CORNER_INSET;
        const int32_t other = w - OS_CUTOUT_CX - OS_CUTOUT_D / 2 - OS_CUTOUT_CLEAR - OS_CORNER_INSET;
        if (other < ear) {
            ear = other;
        }
        /* Two lines centred on the ring rather than on the bar: the clock
         * reads level with the camera, which is what the eye lines it up
         * against. */
        const int32_t lines = lv_font_get_line_height(lv_obj_get_style_text_font(s_time, LV_PART_MAIN)) +
                              aether_font_20.line_height;
        int32_t top = OS_CUTOUT_CY - lines / 2;
        if (top < 4) {
            top = 4;
        }
        lv_obj_set_style_pad_top(s_statusbar, top, LV_PART_MAIN);

        lv_obj_set_flex_grow(s_sb_left, 0);
        lv_obj_set_width(s_sb_left, ear);
        lv_obj_set_flex_flow(s_sb_left, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(s_sb_left, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_set_flex_grow(s_date, 0);
        lv_obj_set_width(s_date, LV_PCT(100));
        lv_obj_set_style_text_align(s_date, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
        os_label_cut(s_date);

        lv_obj_set_width(s_sb_right, ear);
        lv_obj_set_flex_flow(s_sb_right, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(s_sb_right, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
        /* Battery level with the clock, the icons under it. */
        lv_obj_move_to_index(s_sb_power, 0);
        lv_obj_set_height(
            s_sb_power, lv_font_get_line_height(lv_obj_get_style_text_font(s_time, LV_PART_MAIN)));
        lv_obj_set_style_max_width(s_sb_icons, ear, LV_PART_MAIN);
    } else {
        lv_obj_set_style_pad_top(s_statusbar, 0, LV_PART_MAIN);

        lv_obj_set_width(s_sb_left, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(s_sb_left, 1);
        lv_obj_set_flex_flow(s_sb_left, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(s_sb_left, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_width(s_date, 0);
        lv_obj_set_flex_grow(s_date, 1);
        lv_obj_set_style_text_align(s_date, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_label_set_long_mode(s_date, LV_LABEL_LONG_MODE_CLIP);

        lv_obj_set_width(s_sb_right, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(s_sb_right, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(s_sb_right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_move_to_index(s_sb_power, -1);
        lv_obj_set_height(s_sb_power, LV_SIZE_CONTENT);
        lv_obj_set_style_max_width(s_sb_icons, LV_COORD_MAX, LV_PART_MAIN);
    }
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
    lv_obj_set_scrollable(o, false);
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
    lv_obj_set_style_bg_color(scr, lv_color_hex(os_ui_color_bg()), LV_PART_MAIN);
    lv_obj_set_style_pad_all(scr, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(scr, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(scr, false);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(scr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_event_cb(scr, gesture_cb, LV_EVENT_GESTURE, NULL);

    /* Status bar: time (left) + title (centre) + unread dot and battery (right).
     *
     * OS_STATUSBAR_H (48 px), with the title — UI-DESIGN §4. It is the same
     * bar in both orientations and the clock never appears anywhere else. It
     * is READ, not operated, so its height is a type decision rather than a
     * touch one. */
    lv_obj_t *sb = bare_row(scr, OS_STATUSBAR_H, os_ui_color_bg());
    /* Clear the panel's rounded corners — see os_metrics.h. bare_row() gives
     * every row 12 px, which is right for a row inside the content area and
     * not for one that runs into the corner of the glass. */
    lv_obj_set_style_pad_hor(sb, OS_CORNER_INSET, LV_PART_MAIN);
    lv_obj_set_flex_flow(sb, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sb, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(sb, statusbar_cb, LV_EVENT_CLICKED, NULL);
    /* A DRAG FROM THE TOP, which is what people reach for and what the tap was
     * standing in for. The screen already had a downward-gesture handler, but
     * it sits on the root object and almost every container between here and
     * there is scrollable — the scroll claims the drag and the gesture never
     * bubbles up. The status bar is the top 48 px of the glass and is not
     * scrollable, so a drag that starts on it is seen. The tap still works. */
    lv_obj_add_event_cb(sb, gesture_cb, LV_EVENT_GESTURE, NULL);
    /* 40 px tall, and legally so: a downward swipe opens the same shade this
     * tap does, which is §2's exemption word for word. Declared rather than
     * described, so --audit-touch can read it. */
    os_touch_exempt(sb);

    s_statusbar = sb;
    s_sb_left = sb_cluster(sb);
    s_time = lv_label_create(s_sb_left);
    lv_obj_set_style_text_color(s_time, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_label_set_text(s_time, "--:--");

    s_date = lv_label_create(s_sb_left);
    lv_obj_set_width(s_date, 0);
    lv_obj_set_flex_grow(s_date, 1);
    lv_obj_set_style_text_font(s_date, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_date, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    lv_obj_set_style_text_align(s_date, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_label_set_long_mode(s_date, LV_LABEL_LONG_MODE_CLIP);
    lv_label_set_text(s_date, "");

    s_sb_right = sb_cluster(sb);
    s_sb_icons = sb_cluster(s_sb_right);
    s_sb_power = sb_cluster(s_sb_right);
    lv_obj_t *right = s_sb_icons;

    /* WHAT IS LISTENING.
     *
     * Every one of these answers a question you would otherwise have to open
     * Settings to ask, and each is shown only while it is TRUE -- an icon that
     * is always there is furniture, and stops being read. The receiver is the
     * clearest case: it is powered on demand and drains a battery while it is,
     * so "is the GPS on right now" is worth a glance and is not the same
     * question as "is GPS allowed".
     *
     * Order across the cluster: Air traffic, Wi-Fi, Bluetooth, GNSS, an app
     * that accepts connections, mesh, the chips in use (oldest claim first), the antenna (EXT, V1), unread,
     * battery icon, percentage. */
    s_rid_icon = status_icon(right, AETHER_SYM_ADSB, C_RADIO);   /* Air traffic */
    s_wifi_icon = status_icon(right, AETHER_SYM_WIFI_ON, OS_C_LINK);
    s_bt_icon = status_icon(right, AETHER_SYM_BT_ON, OS_C_LINK);
    s_gnss_icon = status_icon(right, AETHER_SYM_GPSINFO, OS_C_WARN);
    s_serving_icon = status_icon(right, AETHER_SYM_NODES, OS_C_WARN); /* an app lets others in */

    s_mesh_icon = lv_obj_create(right);
    lv_obj_remove_style_all(s_mesh_icon);
    lv_obj_set_size(s_mesh_icon, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_clickable(s_mesh_icon, false);
    lv_obj_set_overflow_visible(s_mesh_icon, true);
    lv_obj_set_hidden(s_mesh_icon, true);
    s_mesh_glyph = lv_label_create(s_mesh_icon);
    lv_label_set_text(s_mesh_glyph, AETHER_SYM_MESH);
    lv_obj_set_style_text_font(s_mesh_glyph, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_mesh_glyph, lv_color_hex(C_MESH), LV_PART_MAIN);
    /* Floating, so the mark overhangs the corner without widening the icon. */
    s_mesh_pause = lv_obj_create(s_mesh_icon);
    lv_obj_remove_style_all(s_mesh_pause);
    lv_obj_set_floating(s_mesh_pause, true);
    lv_obj_set_clickable(s_mesh_pause, false);
    lv_obj_set_size(s_mesh_pause, 12, 12);
    lv_obj_set_style_radius(s_mesh_pause, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_mesh_pause, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_mesh_pause, lv_color_hex(OS_C_WARN), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_mesh_pause, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_mesh_pause, lv_color_hex(os_ui_color_bg()), LV_PART_MAIN);
    lv_obj_align(s_mesh_pause, LV_ALIGN_BOTTOM_RIGHT, 4, 3);
    lv_obj_set_hidden(s_mesh_pause, true);

    for (int i = 0; i < CHIP_ICONS; i++) {
        s_chip_icon[i] = status_icon(right, AETHER_SYM_SUBGHZ, C_RADIO);
    }
    for (int i = 0; i < CHIP_ICONS; i++) {
        s_chip_col[i] = C_RADIO;
    }
    s_chip_more = lv_label_create(right);
    lv_obj_set_style_text_font(s_chip_more, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_chip_more, lv_color_hex(C_RADIO), LV_PART_MAIN);
    lv_obj_set_hidden(s_chip_more, true);

#ifdef OS_CORE_ANT_SELECTOR
    s_ant_ext = lv_label_create(right);
    lv_label_set_text(s_ant_ext, "EXT");
    lv_obj_set_style_text_font(s_ant_ext, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_ant_ext, lv_color_hex(C_ANTENNA), LV_PART_MAIN);
    lv_obj_set_hidden(s_ant_ext, true);
#endif

    s_unread_dot = lv_obj_create(right);
    lv_obj_set_size(s_unread_dot, 8, 8);
    lv_obj_set_style_radius(s_unread_dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_unread_dot, lv_color_hex(OS_C_BAD_FILL), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_unread_dot, 0, LV_PART_MAIN);
    lv_obj_set_hidden(s_unread_dot, true);

    s_batt_icon = lv_label_create(s_sb_power);
    lv_label_set_text(s_batt_icon, AETHER_SYM_BATTERY);
    lv_obj_set_style_text_font(s_batt_icon, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_batt_icon, lv_color_hex(OS_C_GOOD), LV_PART_MAIN);

    s_batt = lv_label_create(s_sb_power);
    lv_obj_set_style_text_color(s_batt, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_label_set_text(s_batt, "");

    /* Everything below the status bar lives in one band, and ROTATION ONLY
     * RE-FLOWS THAT BAND: a column in portrait so the bar sits under the app, a
     * row in landscape so the rail sits beside it.
     *
     * The rail is not a nicety. Putting the 96 px bar at the bottom in
     * landscape spends height, and height is the scarce axis when the screen is
     * on its side — Camera, Gallery and the Stopwatch would each have 153 px of
     * content below an unscrollable fold. A rail spends width, which is the
     * axis with room. */
    s_band = lv_obj_create(scr);
    lv_obj_set_width(s_band, LV_PCT(100));
    lv_obj_set_flex_grow(s_band, 1);
    lv_obj_set_style_radius(s_band, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_band, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_band, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_band, 0, LV_PART_MAIN);
    /* Content meets the navigation bar in both flows; the theme's flex gap
     * otherwise leaves a strip beside full-bleed apps such as Maps. */
    lv_obj_set_style_pad_gap(s_band, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_band, false);

    /* Content fills the band. Created BEFORE the bar so back and home come
     * after it in both flows — the order survives rotation instead of the
     * chrome rearranging itself. */
    s_content = lv_obj_create(s_band);
    lv_obj_set_flex_grow(s_content, 1);
    lv_obj_set_style_radius(s_content, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_content, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_content, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_content, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_content, false);

    /* Navigation bar: back and home, 96 x 96 each, at the BOTTOM — UI-DESIGN
     * §4. Nothing else goes here.
     *
     * There is no recents because there is no multitasking to switch between:
     * os_app_open() replaces. Home is a dedicated control, so the way back to
     * the launcher is always visible.
     *
     * 96 px is 48 dp on this 2x panel, and the keys run to the bezel: a target
     * that stops short of it leaves the corner where the digitiser is least
     * reliable and the thumb is already off the glass. */
    s_navbar = bare_row(s_band, 96, os_ui_color_bg());
    lv_obj_set_style_border_side(s_navbar, LV_BORDER_SIDE_TOP, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_navbar, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_navbar, 1, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_navbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_navbar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    /* No padding and no gap: the keys are 96 px squares that must reach the
     * edge of the screen. The theme's own padding would inset them by 11 px and
     * put 11 more between them — a target that stops before the glass does, at
     * the corner where the thumb is already off the panel. */
    lv_obj_set_style_pad_all(s_navbar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_gap(s_navbar, 0, LV_PART_MAIN);

    s_back = nav_key(s_navbar, AETHER_SYM_BACK, back_event_cb);
    s_home = nav_key(s_navbar, AETHER_SYM_HOME, home_event_cb);

    lv_obj_add_event_cb(scr, band_resize_cb, LV_EVENT_SIZE_CHANGED, NULL);
    reflow_chrome();

    os_notify_set_provider(&PROVIDER);
    os_notify_set_header_builder(os_ctrl_build);  /* control center in the shade */
    os_input_init();
    os_app_open("launcher");

    os_core_add_tick(gates_tick, "gates");
    os_core_add_tick(scan_tick, "scan");
    /* THE JOIN STATE MACHINE NEEDS A CLOCK THAT IS NOT A SCREEN'S: a join
     * outlives the screen that started it -- every rejoin does, and every join
     * somebody navigates away from -- so svc_net_poll() runs here. */
    os_core_add_tick(svc_net_poll, "net");
    lv_timer_create(status_tick, 1000, NULL);
    os_input_set_key_action_cb(key_action);
    status_tick(NULL);

    os_ui_unlock();
}
