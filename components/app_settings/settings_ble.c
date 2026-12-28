/*
 * Bluetooth management, on Settings › Bluetooth (FILE-SERVICE.md §2):
 *
 *   - "Connect a computer or phone" opens a screen that makes the device
 *     visible for SVC_PERIPH_VISIBLE_S, and only while it is open; it shows
 *     the pairing code, then the session and any copy in progress.
 *   - "Remembered devices" lists the peers that paired, by the name they gave
 *     when they connected, each with Forget, and Forget all under them.
 *
 * Every state comes from svc_periph; the screen redraws when its counter
 * moves, and the countdown once a second. Both follow the Bluetooth switch,
 * which can move while the screen is open (the control centre): off ends the
 * session, on makes the device visible.
 */
#include <stdio.h>
#include <string.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "os_confirm.h"
#include "os_core.h"
#include "os_palette.h"
#include "os_svc.h"
#include "os_filesvc.h"
#include "os_loading.h"
#include "os_power.h"
#include "settings_internal.h"
#include "svc_periph.h"

#define TICK_MS 250

/* Bluetooth just switched on refuses to advertise until the co-processor's
 * stack is up; for this long a refusal is asked again, not shown. */
#define SETTLE_MS 6000


/* --- the connection screen --------------------------------------------- */

static lv_timer_t *s_tick;
static lv_obj_t *s_icon, *s_title, *s_big, *s_body, *s_foot, *s_bar, *s_again;
static uint32_t s_seen_gen = UINT32_MAX;
static bool s_bt_on;       /* the switch, as of the last tick */
static uint32_t s_open_at; /* when this screen last asked to be visible */

static bool settling(void)
{
    return lv_tick_elaps(s_open_at) < SETTLE_MS;
}

static void open_now(void)
{
    s_open_at = lv_tick_get();
    svc_periph_open();
}

static void set(lv_obj_t *l, const char *text)
{
    if (!text || !text[0]) {
        lv_obj_set_hidden(l, true);
        return;
    }
    lv_obj_set_hidden(l, false);
    if (strcmp(lv_label_get_text(l), text) != 0) {
        lv_label_set_text(l, text);
    }
}

static void draw(void)
{
    svc_periph_state_t st;
    svc_periph_get(&st);
    const rid_link_periph_t *p = &st.p;
    char big[32] = "";
    char foot[160] = "";
    char title[96];
    const char *body = NULL;
    uint32_t icon_colour = OS_C_LINK;
    bool again = false;
    int pct = -1;

    if (!s_bt_on) {
        snprintf(title, sizeof title, "%s", settings_d(D_BLE_OFF));
        body = settings_d(D_BLE_OFF_BODY);
        icon_colour = OS_C_DIM;
    } else if (st.unsupported) {
        snprintf(title, sizeof title, "%s", settings_d(D_BLE_NOREPLY));
        body = settings_d(D_BLE_NOREPLY_BODY);
        icon_colour = OS_C_DIM;
        again = true;
    } else {
        switch (p->state) {
        case RID_LINK_PERIPH_ADVERTISING: {
            snprintf(title, sizeof title, settings_d(D_BLE_VISIBLE), svc_periph_name());
            body = settings_d(D_BLE_VISIBLE_BODY);
            const uint32_t left = st.left_s;
            snprintf(big, sizeof big, "%u:%02u", (unsigned)(left / 60), (unsigned)(left % 60));
            snprintf(foot, sizeof foot, "%s", settings_d(D_BLE_LEFT));
            break;
        }
        case RID_LINK_PERIPH_CONNECTED:
            snprintf(title, sizeof title, "%s", settings_d(D_BLE_CONNECTING));
            break;
        case RID_LINK_PERIPH_PASSKEY:
            snprintf(title, sizeof title, "%s", settings_d(D_BLE_CODE));
            snprintf(big, sizeof big, "%03u %03u", (unsigned)(p->passkey / 1000), (unsigned)(p->passkey % 1000));
            body = settings_d(D_BLE_CODE_BODY);
            break;
        case RID_LINK_PERIPH_SECURE: {
            if (p->name[0]) {
                snprintf(title, sizeof title, settings_d(D_BLE_CONNECTED_TO), p->name);
            } else {
                snprintf(title, sizeof title, "%s", settings_d(D_BLE_CONNECTED));
            }
            body = settings_d(D_BLE_CONNECTED_BODY);
            os_filesvc_transfer_t t;
            if (os_filesvc_transfer(&t) && t.bluetooth) {
                pct = (int)((uint64_t)t.done * 100 / t.size);
                snprintf(foot, sizeof foot, settings_d(D_BLE_RECEIVING), t.path);
            }
            break;
        }
        default:
            if (p->why == RID_LINK_PERIPH_WHY_TIMEOUT) {
                snprintf(title, sizeof title, "%s", settings_d(D_BLE_EXPIRED));
                body = settings_d(D_BLE_EXPIRED_BODY);
                icon_colour = OS_C_DIM;
                again = true;
            } else if (p->why == RID_LINK_PERIPH_WHY_PAIRING) {
                snprintf(title, sizeof title, "%s", settings_d(D_BLE_FAILED));
                body = settings_d(D_BLE_FAILED_BODY);
                icon_colour = OS_C_BAD;
                again = true;
            } else if (p->why == RID_LINK_PERIPH_WHY_RADIO && !settling()) {
                snprintf(title, sizeof title, "%s", settings_d(D_BLE_BUSY));
                body = settings_d(D_BLE_BUSY_BODY);
                icon_colour = OS_C_DIM;
                again = true;
            } else {
                snprintf(title, sizeof title, "%s", settings_d(D_BLE_CONNECTING));
            }
            break;
        }
    }
    lv_obj_set_style_text_color(s_icon, lv_color_hex(icon_colour), LV_PART_MAIN);
    set(s_title, title);
    set(s_big, big);
    set(s_body, body);
    set(s_foot, foot);
    lv_obj_set_hidden(s_bar, pct < 0);
    if (pct >= 0) {
        lv_bar_set_value(s_bar, pct, LV_ANIM_OFF);
    }
    lv_obj_set_hidden(s_again, !again);
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    svc_periph_state_t st;
    const uint32_t gen = svc_periph_get(&st);
    const bool bt_on = os_radio_on(OS_RADIO_BT);
    if (bt_on != s_bt_on) {
        s_bt_on = bt_on;
        if (bt_on) {
            open_now();
        } else {
            svc_periph_close();
        }
    } else if (bt_on && gen != s_seen_gen && st.p.state == RID_LINK_PERIPH_OFF) {
        if (st.p.why == RID_LINK_PERIPH_WHY_GONE) {
            /* The peer left while the screen is open: visible again, so the
             * page can reconnect (a reload, a second device) without the
             * person doing a thing. */
            open_now();
        } else if (st.p.why == RID_LINK_PERIPH_WHY_RADIO && settling()) {
            svc_periph_open(); /* not open_now(): the time to settle is not renewed */
        }
    }
    s_seen_gen = gen;
    draw();
}

static void again_cb(lv_event_t *e)
{
    (void)e;
    open_now();
}

static lv_obj_t *centred(lv_obj_t *parent, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_label_set_text(l, "");
    return l;
}

static void connect_create(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root, settings_d(D_BLE_TITLE));
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_ver(c, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 16, LV_PART_MAIN);
    s_icon = centred(c, &aether_icons_40, OS_C_LINK);
    lv_label_set_text(s_icon, AETHER_SYM_BT_ON);
    s_title = centred(c, &aether_font_32, OS_C_TEXT);
    s_big = centred(c, &aether_display_64, OS_C_LINK); /* digits, space and colon */
    s_body = centred(c, &aether_font_26, OS_C_DIM);
    s_bar = lv_bar_create(c);
    lv_obj_set_size(s_bar, LV_PCT(100), 12);
    lv_bar_set_range(s_bar, 0, 100);
    s_foot = centred(c, &aether_font_20, OS_C_DIM);
    s_again = lv_button_create(c);
    lv_obj_add_event_cb(s_again, again_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *al = lv_label_create(s_again);
    lv_label_set_text(al, settings_d(D_BLE_AGAIN));
    lv_obj_set_width(s_again, LV_PCT(100));
    settings_style_button(s_again);

    /* THE SCREEN STAYS ON while this is open, visible or connected: a screen
     * that times out locks, and a lock ends the session's access (and hides
     * the code and the countdown the person is reading). */
    os_power_wake_lock();
    s_bt_on = os_radio_on(OS_RADIO_BT);
    open_now();
    s_seen_gen = UINT32_MAX;
    draw();
    s_tick = lv_timer_create(tick_cb, TICK_MS, NULL);
}

static void connect_destroy(void)
{
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    /* Leaving the screen is the end of being visible, and of the session. */
    svc_periph_close();
    os_power_wake_unlock();
}

static void open_connect(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.on_create = connect_create, .on_destroy = connect_destroy};
    os_view_push(&v);
}

/* --- remembered devices ------------------------------------------------- */

static lv_obj_t *s_list;     /* the card the rows go in */
static lv_obj_t *s_all;      /* Forget all */
static lv_timer_t *s_list_tick;
static uint32_t s_list_gen = UINT32_MAX;
static svc_periph_bond_t s_shown[RID_LINK_BOND_MAX];

static void fmt_addr(char *out, size_t cap, const rid_link_bond_t *b)
{
    snprintf(out, cap, "%02X:%02X:%02X:%02X:%02X:%02X", b->addr[0], b->addr[1], b->addr[2], b->addr[3],
        b->addr[4], b->addr[5]);
}

static void forget_yes(void *arg)
{
    svc_periph_forget(arg);
}

static void forget_cb(lv_event_t *e)
{
    /* A copy: the rows are drawn again whenever a device comes or goes. */
    static svc_periph_bond_t asked;
    asked = s_shown[(intptr_t)lv_event_get_user_data(e)];
    os_confirm(&(os_confirm_t){.question = settings_d(D_BLE_FORGET_ASK),
        .name = asked.name[0] ? asked.name : settings_d(D_BLE_UNNAMED),
        .detail = settings_d(D_BLE_FORGET_SUB),
        .verb = OS_CONFIRM_FORGET,
        .yes = forget_yes,
        .arg = &asked.b});
}

static void forget_all_cb(lv_event_t *e)
{
    (void)e;
    os_confirm(&(os_confirm_t){.question = settings_d(D_BLE_FORGET_ALL_ASK),
        .detail = settings_d(D_BLE_FORGET_SUB),
        .verb = OS_CONFIRM_FORGET,
        .yes = forget_yes});
}

static void list_draw(void)
{
    const int n = svc_periph_bonds(s_shown, RID_LINK_BOND_MAX);
    lv_obj_clean(s_list);
    if (n < 0) {
        os_loading_row(s_list, settings_d(D_BLE_LOADING), NULL, OS_C_BLUE);
    } else if (!n) {
        lv_obj_t *r = settings_row(s_list, settings_d(D_BLE_NONE));
        lv_obj_set_style_text_color(lv_obj_get_child(r, 0), lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    }
    for (int i = 0; i < n; i++) {
        char addr[24];
        fmt_addr(addr, sizeof addr, &s_shown[i].b);
        /* The name it gave, with the address under it to tell two alike apart;
         * a device that gave none is "Unnamed device" over its address. */
        lv_obj_t *r = settings_stacked(s_list, s_shown[i].name[0] ? s_shown[i].name : settings_d(D_BLE_UNNAMED));
        lv_obj_t *a = lv_label_create(r);
        lv_obj_set_style_text_color(a, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
        lv_obj_set_style_text_font(a, &aether_font_20, LV_PART_MAIN);
        lv_label_set_text(a, addr);
        lv_obj_t *b = lv_button_create(r);
        lv_obj_set_ignore_layout(b, true);
        lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(b, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(b, lv_color_hex(OS_C_OFF), LV_PART_MAIN);
        lv_obj_add_event_cb(b, forget_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *bl = lv_label_create(b);
        lv_label_set_text(bl, settings_d(D_BLE_FORGET));
        settings_style_button(b);
        /* A pill as wide as its word: the shared style wraps the label to the
         * button's width, which a content-sized button does not have. */
        lv_obj_set_width(bl, LV_SIZE_CONTENT);
        lv_label_set_long_mode(bl, LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_width(b, LV_SIZE_CONTENT);
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, 0, 0);
    }
    lv_obj_set_hidden(s_all, n <= 0);
}

static void list_tick(lv_timer_t *t)
{
    (void)t;
    svc_periph_state_t st;
    const uint32_t gen = svc_periph_get(&st);
    if (gen != s_list_gen) {
        s_list_gen = gen;
        list_draw();
    }
}

static void list_gone(lv_event_t *e)
{
    (void)e;
    if (s_list_tick) {
        lv_timer_delete(s_list_tick);
        s_list_tick = NULL;
    }
    s_list = s_all = NULL;
}

void settings_ble_section(lv_obj_t *root)
{
    lv_obj_t *c = settings_card(root);
    lv_obj_t *r = settings_row(c, settings_d(D_BLE_CONNECT));
    lv_obj_set_clickable(r, true);
    lv_obj_add_event_cb(r, open_connect, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ch = lv_label_create(r);
    lv_label_set_text(ch, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_color(ch, lv_color_hex(OS_C_FAINT), LV_PART_MAIN);
    lv_obj_set_ignore_layout(ch, true);
    lv_obj_align(ch, LV_ALIGN_RIGHT_MID, 0, 0);
    settings_hint(root, settings_d(D_BLE_CONNECT_NOTE));

    settings_group_head(root, settings_d(D_BLE_REMEMBERED));
    s_list = settings_card(root);
    s_all = lv_button_create(settings_page_parent(root));
    lv_obj_set_width(s_all, LV_PCT(100));
    lv_obj_set_style_bg_opa(s_all, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_all, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_all, forget_all_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *al = lv_label_create(s_all);
    lv_label_set_text(al, settings_d(D_BLE_FORGET_ALL));
    lv_obj_set_style_text_color(al, lv_color_hex(OS_C_BAD), LV_PART_MAIN);
    lv_obj_center(al);
    settings_hint(root, settings_d(D_BLE_FORGET_NOTE));

    svc_periph_bonds_refresh();
    s_list_gen = UINT32_MAX;
    list_draw();
    s_list_tick = lv_timer_create(list_tick, TICK_MS, NULL);
    lv_obj_add_event_cb(s_list, list_gone, LV_EVENT_DELETE, NULL);
}
