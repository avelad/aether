/* UI flows use pointer taps, production views and an isolated card. Invitation
 * vectors are literal ChannelSet protobuf fixtures, not encoder round trips. */
#include "app_settings.h"
#include "os_codeinfo.h"
#include "os_clipboard.h"
#include "aether_emoji.h"
#include "../components/app_settings/settings_internal.h" /* Test-only string ids. */
#include "app_settings_i18n_D.inc"
#include "app_meshtastic_i18n_M.inc"
#include "app_meshtastic_i18n_N.inc"
#include "app_meshtastic_i18n_G.inc"
#include "os_codeinfo_i18n_T.inc"
#include "mesh_presets.h"
#include "mesh_profiles.h"

static lv_obj_t *mesh_ui_button(lv_obj_t *o, const char *text)
{
    if (lv_obj_is_hidden(o)) {
        return NULL;
    }
    if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), text)) {
        for (lv_obj_t *p = lv_obj_get_parent(o); p; p = lv_obj_get_parent(p)) {
            if (lv_obj_check_type(p, &lv_button_class) ||
                (lv_obj_is_clickable(p) && lv_obj_get_event_count(p) > 0 && lv_obj_get_height(p) <= 120)) {
                return p;
            }
        }
    }
    for (int i = (int)lv_obj_get_child_count(o) - 1; i >= 0; i--) {
        lv_obj_t *b = mesh_ui_button(lv_obj_get_child(o, i), text);
        if (b) {
            return b;
        }
    }
    return NULL;
}
static bool mesh_ui_click(const char *text)
{
    lv_obj_t *b = mesh_ui_button(lv_layer_top(), text);
    if (!b) {
        b = mesh_ui_button(lv_screen_active(), text);
    }
    if (!b || !lv_obj_is_clickable(b) || lv_obj_has_state(b, LV_STATE_DISABLED)) {
        return false;
    }
    lv_obj_scroll_to_view_recursive(b, LV_ANIM_OFF);
    settle(20);
    lv_area_t a;
    lv_obj_get_coords(b, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 80);
    return true;
}
static lv_obj_t *mesh_ui_dropdown(lv_obj_t *o)
{
    if (lv_obj_is_hidden(o)) {
        return NULL;
    }
    if (lv_obj_check_type(o, &lv_dropdown_class)) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) {
        lv_obj_t *dd = mesh_ui_dropdown(lv_obj_get_child(o, i));
        if (dd) {
            return dd;
        }
    }
    return NULL;
}
static lv_obj_t *mesh_ui_labeled_dropdown(const char *label)
{
    lv_obj_t *text = find_by_text(lv_screen_active(), label);
    if (!text) {
        return NULL;
    }
    lv_obj_t *row = lv_obj_get_parent(text);
    for (uint32_t i = 0; i < lv_obj_get_child_count(row); i++) {
        lv_obj_t *child = lv_obj_get_child(row, i);
        if (lv_obj_check_type(child, &lv_dropdown_class)) {
            return child;
        }
    }
    return NULL;
}
static int mesh_ui_dropdown_option(const lv_obj_t *dropdown, const char *wanted)
{
    if (!dropdown || !wanted) {
        return -1;
    }
    const char *options = lv_dropdown_get_options(dropdown);
    if (!options) {
        return -1;
    }
    size_t wanted_len = strlen(wanted);
    int index = 0;
    for (const char *start = options; *start;) {
        const char *end = strchr(start, '\n');
        const size_t len = end ? (size_t)(end - start) : strlen(start);
        if (len == wanted_len && memcmp(start, wanted, len) == 0) {
            return index;
        }
        index++;
        if (!end) {
            break;
        }
        start = end + 1;
    }
    return -1;
}
static void mesh_ui_shot(const char *name, int lang, int wide)
{
    const char *dir = getenv("AETHER_MESH_UI_SHOTS");
    if (!dir) {
        return;
    }
    char path[512];
    snprintf(path, sizeof path, "%s/%s-%d-%s.bmp", dir, name, lang, wide ? "landscape" : "portrait");
    settle(40);
    lv_obj_invalidate(lv_screen_active());
    lv_obj_invalidate(lv_layer_top());
    lv_refr_now(NULL);
    os_ui_sim_screenshot(path);
}
static bool mesh_ui_inside(lv_obj_t *o)
{
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    return a.x1 >= 0 && a.y1 >= 0 && a.x2 < lv_display_get_horizontal_resolution(NULL) &&
           a.y2 < lv_display_get_vertical_resolution(NULL);
}
static lv_obj_t *mesh_ui_textarea(lv_obj_t *o)
{
    if (lv_obj_is_hidden(o)) {
        return NULL;
    }
    if (lv_obj_check_type(o, &lv_textarea_class)) {
        return o;
    }
    for (int i = (int)lv_obj_get_child_count(o) - 1; i >= 0; i--) {
        lv_obj_t *t = mesh_ui_textarea(lv_obj_get_child(o, i));
        if (t) {
            return t;
        }
    }
    return NULL;
}
static lv_obj_t *mesh_ui_keyboard(lv_obj_t *o)
{
    if (lv_obj_is_hidden(o)) {
        return NULL;
    }
    if (lv_obj_check_type(o, &lv_keyboard_class)) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *kb = mesh_ui_keyboard(lv_obj_get_child(o, i));
        if (kb) {
            return kb;
        }
    }
    return NULL;
}
static bool mesh_ui_key(const char *text)
{
    lv_obj_t *kb = mesh_ui_keyboard(lv_layer_top());
    if (!kb) {
        return false;
    }
    for (uint32_t i = 0; i < 100; i++) {
        const char *t = lv_buttonmatrix_get_button_text(kb, i);
        if (!t) {
            break;
        }
        if (strcmp(t, text)) {
            continue;
        }
        lv_buttonmatrix_set_selected_button(kb, i);
        lv_obj_send_event(kb, LV_EVENT_PRESSED, NULL);
        settle(10);
        return true;
    }
    return false;
}
static void mesh_ui_seed(void)
{
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, 0x6b259ffd);
    mesh_channel_t *ch = &cfg.channels[1];
    snprintf(ch->name, sizeof ch->name, "Montaña");
    ch->enabled = true;
    ch->psk_len = 32;
    memset(ch->psk, 0x42, 32);
    mesh_config_reprepare(&cfg);
    step("UI fixture saves two channels", mesh_config_save(&cfg));
}

/* Reach the last channel card of a preview with a finger drag, for the same
 * reason: the channel list once ignored every drag and hid a fourth channel. */
static bool mesh_ui_swipe_to_card(const char *last)
{
    lv_obj_t *label = find_by_text(lv_screen_active(), last);
    if (!label) {
        return false;
    }
    lv_obj_t *card = lv_obj_get_parent(label), *list = lv_obj_get_parent(card);
    lv_area_t r, c;
    lv_obj_get_coords(list, &r);
    for (int attempt = 0; attempt < 6; attempt++) {
        lv_obj_get_coords(card, &c);
        if (c.y1 >= r.y1 && c.y2 <= r.y2) {
            return true;
        }
        const int x = (r.x1 + r.x2) / 2, y = r.y2 - 30;
        os_ui_sim_touch(x, y, true);
        settle(12);
        for (int i = 1; i <= 24; i++) {
            os_ui_sim_touch(x, y - (r.y2 - r.y1 - 60) * i / 24, true);
            settle(3);
        }
        os_ui_sim_touch(x, r.y1 + 30, false);
        settle(100);
    }
    lv_obj_get_coords(card, &c);
    return c.y1 >= r.y1 && c.y2 <= r.y2;
}

static bool mesh_preview_inside(lv_obj_t *label, lv_obj_t *card)
{
    lv_area_t text, bounds;
    lv_obj_get_coords(label, &text);
    lv_obj_get_content_coords(card, &bounds);
    return text.x1 >= bounds.x1 && text.x2 <= bounds.x2 && text.y1 >= bounds.y1 && text.y2 <= bounds.y2;
}

/* Literal expectations describe the selected two-line preview design. The
 * original message must remain intact, including empty lines and Unicode. */
static int run_mesh_preview_test(void)
{
    static const struct {
        const char *name, *text, *visible;
    } cases[] = {
        {"short", "hola", "hola"},
        {"two", "Primera línea\nSegunda línea", "Primera línea\nSegunda línea"},
        {"multi", "Primera línea\nSegunda línea\nTercera línea\nCuarta línea\nQuinta línea\nSexta línea",
            "Primera línea\nSegunda línea..."},
        {"blank", "Primera línea\n\nTercera línea", "Primera línea\n..."},
        {"leading", "\nSegunda línea\nTercera línea", "\nSegunda línea..."},
        {"unicode", "áéíóú 😊\nEspañol 🇪🇸\nOculto", "áéíóú 😊\nEspañol 🇪🇸..."},
        {"crlf", "Primera línea\r\nSegunda línea\r\nTercera línea", "Primera línea\nSegunda línea..."},
        {"wrap",
            "Este mensaje largo contiene bastante texto para que se ajuste automáticamente al ancho "
            "disponible. Este mensaje largo contiene bastante texto para que se ajuste automáticamente al "
            "ancho disponible.",
            NULL},
    };
    for (int f = 0; f < 3000 && !os_app_count(); ++f) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    mesh_ui_seed();
    const uint32_t peer = 0x55667788;
    mesh_nodedb_heard(peer, (uint32_t)time(NULL), -70, 5, 1);
    mesh_nodedb_set_user(peer, "Ana", "ANA", 0);
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        os_i18n_set_lang(lang);
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(30);
            int32_t short_h[3][2] = {{0}};
            for (int kind = 0; kind < 3; kind++) {
                const mesh_conv_t conv = {.dm = kind != 0, .channel = 1, .node = peer};
                for (int muted = 0; muted < 2; muted++) {
                    svc_mesh_alert_set_muted(&conv, muted);
                    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
                        os_app_home();
                        mesh_msgs_clear();
                        if (kind == 2) {
                            mesh_msgs_add_tx(&conv, 0x12345678, (uint32_t)time(NULL), cases[i].text);
                        } else {
                            mesh_msgs_add_rx(&conv, peer, 0x12345678, (uint32_t)time(NULL), 1, cases[i].text);
                        }
                        os_app_open("meshtastic");
                        settle(50);
                        /* heading -> its line -> the row's middle -> the row */
                        lv_obj_t *heading = find_by_text(lv_screen_active(), kind ? "Ana" : "Montaña");
                        lv_obj_t *mid = heading ? lv_obj_get_parent(lv_obj_get_parent(heading)) : NULL;
                        lv_obj_t *card = mid ? lv_obj_get_parent(mid) : NULL;
                        lv_obj_t *line2 = mid ? lv_obj_get_child(mid, -1) : NULL;
                        /* Our own message leads with its delivery glyph. */
                        lv_obj_t *preview = line2 ? lv_obj_get_child(line2, kind == 2 ? 1 : 0) : NULL;
                        char check[128];
                        snprintf(check, sizeof check, "preview %s lang=%d wide=%d kind=%d muted=%d",
                            cases[i].name, lang, wide, kind, muted);
                        /* At most two caption lines, a one-line heading, all inside the
                         * row, and the row never under the comfortable 112 px target. */
                        bool fits = preview && lv_obj_check_type(preview, &lv_label_class) &&
                                    lv_obj_get_height(preview) <= 2 * aether_font_20.line_height + 8 &&
                                    lv_obj_get_height(heading) <= aether_font_26.line_height + 2 &&
                                    mesh_preview_inside(heading, card) && mesh_preview_inside(preview, card);
                        fits &= card && lv_obj_get_height(card) >= 112;
                        if (card && i == 0) {
                            short_h[kind][muted] = lv_obj_get_height(card);
                        }
                        /* A second line makes the row taller than the one-line row. */
                        if (card && i == 1) {
                            fits &= lv_obj_get_height(card) > short_h[kind][muted];
                        }
                        if (muted && card) {
                            lv_obj_t *caption = find_by_text(card, M_STR[lang][M_ALERT_MUTED]);
                            fits &= caption && mesh_preview_inside(caption, card);
                        }
                        if (fits && cases[i].visible) {
                            char expected[MESH_TEXT_MAX + 16];
                            snprintf(
                                expected, sizeof expected, "%s%s", kind ? "" : "Ana: ", cases[i].visible);
                            fits &= !strcmp(lv_label_get_text(preview), expected);
                        } else if (fits && !wide) {
                            fits &= strstr(lv_label_get_text(preview), "...") != NULL;
                        }
                        const mesh_hist_t *original = mesh_msgs_find(&conv, 0x12345678);
                        fits &= original && !strcmp(original->text, cases[i].text);
                        step(check, fits);
                        if (!fits && preview && lv_obj_check_type(preview, &lv_label_class)) {
                            printf("E preview: height=%d text=\"%s\"\n", (int)lv_obj_get_height(preview),
                                lv_label_get_text(preview));
                        }
                        if (i == 2) {
                            char name[64];
                            snprintf(name, sizeof name, "preview-%d-%d", kind, muted);
                            mesh_ui_shot(name, lang, wide);
                        }
                        if (i == 2 && !muted && heading) {
                            lv_area_t a;
                            lv_obj_get_coords(heading, &a);
                            tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 100);
                            step("preview heading tap opens the unchanged complete message",
                                os_view_depth() == 2 && find_by_text(lv_screen_active(), cases[i].text));
                        }
                    }
                }
                svc_mesh_alert_set_muted(&conv, false);
            }
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
    for (int wide = 0; wide < 2; wide++) {
        os_app_home();
        mesh_msgs_clear();
        for (int i = 0; i < 24; i++) {
            const mesh_conv_t conv = {.dm = true, .node = 0x66000000u + i};
            mesh_msgs_add_rx(&conv, conv.node, i + 1, (uint32_t)time(NULL), 1,
                i % 2 ? "Primera línea\nSegunda línea\nOculto" : "hola");
        }
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(30);
        os_app_open("meshtastic");
        settle(60);
        /* heading -> line -> middle -> row -> the Directs card */
        lv_obj_t *heading = find_by_text(lv_screen_active(), "!66000017");
        lv_obj_t *front = heading ? lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(heading))) : NULL;
        lv_obj_t *card = front ? lv_obj_get_parent(lv_obj_get_parent(front)) : NULL;
        /* 24 rows with a 2 px hairline between each pair: 47 children. */
        bool packed = card && lv_obj_get_child_count(card) == 47;
        lv_area_t previous = {0};
        int32_t one = 0, two = 0;
        for (int i = 0; packed && i < 24; i++) {
            lv_obj_t *row = lv_obj_get_child(card, i * 2);
            lv_area_t a;
            lv_obj_get_coords(row, &a);
            const int32_t h = lv_obj_get_height(row);
            /* Newest first: row 0 is message 23, an odd one, two lines. */
            if (i % 2 == 0) {
                if (!two) {
                    two = h;
                }
                packed &= h == two;
            } else {
                if (!one) {
                    one = h;
                }
                packed &= h == one;
            }
            if (i) {
                packed &= a.y1 == previous.y2 + 1 + 2;
            }
            previous = a;
        }
        packed &= one >= 112 && two > one;
        step("mixed one- and two-line rows have adaptive heights and a 2 px hairline", packed);
        lv_obj_t *last = find_by_text(lv_screen_active(), "!66000000");
        if (last) {
            lv_obj_scroll_to_view_recursive(last, LV_ANIM_OFF);
            settle(120);
            lv_area_t a;
            lv_obj_get_coords(last, &a);
            tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 100);
        }
        step("last of 24 adaptive cards remains reachable and tappable",
            last && os_view_depth() == 2 && find_by_text(lv_screen_active(), "hola"));
    }
    printf("mesh previews: %s\n", s_story_fail ? "FAILED" : "all checks passed");
    return s_story_fail ? 1 : 0;
}

/* --- the thread: a timeline that changes at its ends ----------------------
 *
 * Every expectation here is something a reader would see: where a bubble sits on
 * the screen before and after, whether the corner button is there and what it
 * counts, which line is at the top. Nothing reads the app's own bookkeeping. */
/* The last match: the conversation card under the thread can quote the same text. */
static lv_obj_t *mesh_thread_find(lv_obj_t *o, const char *text)
{
    for (int i = (int)lv_obj_get_child_count(o) - 1; i >= 0; i--) {
        lv_obj_t *r = mesh_thread_find(lv_obj_get_child(o, i), text);
        if (r) {
            return r;
        }
    }
    if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), text)) {
        return o;
    }
    return NULL;
}
static lv_obj_t *mesh_thread_feed(const char *text)
{
    lv_obj_t *l = mesh_thread_find(lv_screen_active(), text);
    for (lv_obj_t *p = l; p; p = lv_obj_get_parent(p)) {
        if (lv_obj_is_scrollable(p) && lv_obj_get_scroll_dir(p) == LV_DIR_VER &&
            lv_obj_get_style_flex_flow(p, LV_PART_MAIN) == LV_FLEX_FLOW_COLUMN && lv_obj_get_parent(p) &&
            lv_obj_get_child_count(p) > 3) {
            return p;
        }
    }
    return NULL;
}
static lv_obj_t *mesh_thread_jump(lv_obj_t *feed)
{
    for (uint32_t i = 0; feed && i < lv_obj_get_child_count(feed); i++) {
        lv_obj_t *c = lv_obj_get_child(feed, (int32_t)i);
        if (lv_obj_is_floating(c)) {
            return c;
        }
    }
    return NULL;
}
/* The Chats count on the rail of the view the feed sits in, or NULL without one:
 * the rail is the view's first child, its Chats item the first in it, and the
 * badge the second thing on that item's pill after the glyph. */
static const char *mesh_thread_rail_badge(lv_obj_t *feed)
{
    for (lv_obj_t *v = feed; v; v = lv_obj_get_parent(v)) {
        if (lv_obj_get_child_count(v) < 2) {
            continue;
        }
        lv_obj_t *rail = lv_obj_get_child(v, 0);
        if (lv_obj_get_child_count(rail) != 4 ||
            lv_obj_get_style_border_side(rail, LV_PART_MAIN) != LV_BORDER_SIDE_RIGHT) {
            continue;
        }
        lv_obj_t *item = lv_obj_get_child(rail, 0);
        lv_obj_t *pill = lv_obj_get_child_count(item) ? lv_obj_get_child(item, 0) : NULL;
        if (!pill) {
            continue;
        }
        return lv_obj_get_child_count(pill) > 1 ? lv_label_get_text(lv_obj_get_child(pill, 1)) : NULL;
    }
    return NULL;
}
static const char *mesh_thread_badge(lv_obj_t *jump)
{
    for (uint32_t i = 0; jump && i < lv_obj_get_child_count(jump); i++) {
        lv_obj_t *c = lv_obj_get_child(jump, (int32_t)i);
        if (lv_obj_check_type(c, &lv_label_class)) {
            return lv_obj_is_hidden(c) ? NULL : lv_label_get_text(c);
        }
    }
    return NULL;
}
/* The first message bubble whose top is inside the feed's viewport. */
static lv_obj_t *mesh_thread_visible_row(lv_obj_t *feed, int32_t *y)
{
    lv_area_t f;
    lv_obj_get_coords(feed, &f);
    for (uint32_t i = 1; i < lv_obj_get_child_count(feed); i++) {
        lv_obj_t *c = lv_obj_get_child(feed, (int32_t)i);
        if (lv_obj_is_floating(c) || lv_obj_check_type(c, &lv_label_class)) {
            continue;
        }
        lv_area_t a;
        lv_obj_get_coords(c, &a);
        if (a.y1 >= f.y1 && a.y1 < f.y2 - 40) {
            *y = a.y1;
            return c;
        }
    }
    return NULL;
}
static bool mesh_thread_in_view(lv_obj_t *feed, const char *text)
{
    lv_obj_t *l = mesh_thread_find(feed, text);
    if (!l) {
        return false;
    }
    lv_area_t f, a;
    lv_obj_get_coords(feed, &f);
    lv_obj_get_coords(l, &a);
    return a.y1 >= f.y1 && a.y2 <= f.y2;
}
/* A finger drag down the feed: the content moves down, toward older messages.
 * Started well below the top edge, which belongs to the system shade. */
static void mesh_thread_drag(lv_obj_t *feed, int screens_eighths)
{
    lv_area_t f;
    lv_obj_get_coords(feed, &f);
    const int x = (f.x1 + f.x2) / 2, h = f.y2 - f.y1;
    const int y0 = f.y1 + h / 4, dy = h / 2;
    const int passes = (h * screens_eighths / 8 + dy - 1) / dy;
    for (int pass = 0; pass < passes; pass++) {
        os_ui_sim_touch(x, y0, true);
        settle(10);
        for (int i = 1; i <= 20; i++) {
            os_ui_sim_touch(x, y0 + dy * i / 20, true);
            settle(3);
        }
        settle(20); /* stop before letting go: no throw */
        os_ui_sim_touch(x, y0 + dy, false);
        settle(60);
    }
}
/* Until the scroll has stopped: a measurement taken while a throw is still
 * running compares two different moments, not the app before and after. */
static void mesh_thread_still(lv_obj_t *feed)
{
    int32_t last = lv_obj_get_scroll_y(feed);
    for (int same = 0, i = 0; same < 10 && i < 600; i++) {
        settle(1);
        const int32_t y = lv_obj_get_scroll_y(feed);
        same = (y == last) ? same + 1 : 0;
        last = y;
    }
}
static void mesh_thread_shot_now(const char *name, int lang, int wide)
{
    const char *dir = getenv("AETHER_MESH_UI_SHOTS");
    if (!dir) {
        return;
    }
    char path[512];
    snprintf(path, sizeof path, "%s/%s-%d-%s.bmp", dir, name, lang, wide ? "landscape" : "portrait");
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL); /* no timers: catches a passing state */
    os_ui_sim_screenshot(path);
}

static void run_mesh_thread_test(void)
{
    static const char *const OTHERS[] = {"Buenas, ¿alguien en el valle?", "Subo mañana temprano",
        "¿Alguien ha subido hoy por la cara norte?", "Yo, hay nieve a partir de los 2100",
        "Crampones sí o sí, y salid antes de las 8", "Confirmo, la canal está dura por la mañana",
        "El parte da viento fuerte desde las 15:00, ojo en la arista"};
    static const char *const MINE[] = {
        "Aquí, en el aparcamiento", "Gracias. ¿Hielo en la canal?", "Perfecto, quedamos en el refugio"};
    const int lang = OS_LANG_ES;
    os_i18n_set_lang(lang);
    const uint32_t ana = 0x55667788, luis = 0x1234abcd;
    mesh_nodedb_heard(ana, (uint32_t)time(NULL), -70, 5, 1);
    mesh_nodedb_set_user(ana, "Ana", "ANA", 0);
    mesh_nodedb_heard(luis, (uint32_t)time(NULL), -80, 5, 2);
    mesh_nodedb_set_user(luis, "Luis", "LUI", 0);
    const mesh_conv_t mont = {.channel = 1}, other = {.channel = 0};

    for (int wide = 0; wide < 2; wide++) {
        os_app_home();
        mesh_ui_seed();
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(50);
        mesh_msgs_clear();
        const uint32_t base = (uint32_t)time(NULL) - 6 * 3600;
        uint32_t id = 0x7000, t = base, pending = 0;
        char text[120];
        for (int i = 0; i < 120; i++, t += 60) {
            if (i % 4 == 3) {
                snprintf(text, sizeof text, "%s (%d)", MINE[i % 3], i);
                mesh_msgs_add_tx(&mont, ++id, t, text);
                if (i < 115) {
                    mesh_msgs_ack(id);
                } else {
                    pending = id;
                }
            } else {
                snprintf(text, sizeof text, "%s (%d)", OTHERS[i % 7], i);
                mesh_msgs_add_rx(&mont, i % 2 ? ana : luis, ++id, t, 1, text);
            }
        }
        mesh_msgs_mark_read(&mont, t);
        mesh_msgs_save();

        os_notify_post_ref("meshtastic", OS_NOTE_INFO, "Montaña", "Message", "c1");
        os_notify_activate(0);
        settle(400);
        lv_obj_t *feed = mesh_thread_feed("Perfecto, quedamos en el refugio (119)");
        step("thread: opens with the newest message",
            feed && mesh_thread_in_view(feed, "Perfecto, quedamos en el refugio (119)"));
        if (!feed) {
            continue;
        }
        lv_obj_t *jump = mesh_thread_jump(feed);
        step("thread: opens at the bottom, without the down button",
            lv_obj_get_scroll_bottom(feed) <= 24 && jump && lv_obj_is_hidden(jump));
        step("thread: opens a window, not all 120",
            find_by_text(feed, "Buenas, ¿alguien en el valle? (0)") == NULL);

        /* A1: more than a screen up, by finger. */
        mesh_thread_drag(feed, 14);
        step("thread: a screen up shows the down button without a count",
            !lv_obj_is_hidden(jump) && mesh_thread_badge(jump) == NULL);
        mesh_ui_shot("thread-far", lang, wide);

        /* Another chat moving must not touch this one. */
        mesh_thread_still(feed);
        int32_t y0 = 0, y1 = 0;
        lv_obj_t *row = mesh_thread_visible_row(feed, &y0);
        mesh_msgs_add_rx(&other, ana, 0x9001, t + 10, 1, "En el otro canal");
        settle(450);
        lv_area_t a = {0};
        if (row && lv_obj_is_valid(row)) {
            lv_obj_get_coords(row, &a);
        }
        step("thread: a message on another channel leaves the thread exactly as it was",
            row && lv_obj_is_valid(row) && a.y1 == y0);

        /* A2: three arrive here while reading higher up. */
        row = mesh_thread_visible_row(feed, &y0);
        for (int k = 0; k < 3; k++) {
            snprintf(text, sizeof text, "Nuevo %d mientras lees", k + 1);
            mesh_msgs_add_rx(&mont, ana, 0x9100 + k, t + 20 + k, 1, text);
        }
        settle(450);
        y1 = -1;
        if (row && lv_obj_is_valid(row)) {
            lv_obj_get_coords(row, &a);
            y1 = a.y1;
        }
        step("thread: new messages do not move what is being read", y1 == y0);
        const char *badge = mesh_thread_badge(jump);
        step("thread: the down button counts them", badge && !strcmp(badge, "3"));
        mesh_ui_shot("thread-new", lang, wide);

        /* An acknowledgement redraws one bubble in place. */
        mesh_msgs_ack(pending);
        settle(450);
        y1 = -1;
        if (row && lv_obj_is_valid(row)) {
            lv_obj_get_coords(row, &a);
            y1 = a.y1;
        }
        step("thread: an acknowledgement does not move what is being read", y1 == y0);
        step("thread: and the count survives it", (badge = mesh_thread_badge(jump)) && !strcmp(badge, "3"));

        /* One press reaches the newest message, even with unread below. */
        lv_obj_get_coords(jump, &a);
        tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 400);
        jump = mesh_thread_jump(feed);
        step("thread: one counted-button tap reaches the end",
            mesh_thread_in_view(feed, "Nuevo 3 mientras lees") && lv_obj_get_scroll_bottom(feed) <= 24 &&
                lv_obj_is_hidden(jump));
        step("thread: jumping to the end clears all unread", mesh_msgs_unread(&mont) == 0);

        /* At the bottom, a new message scrolls in instead of being counted. */
        mesh_msgs_add_rx(&mont, luis, 0x9200, t + 40, 1, "Llega con la vista abajo");
        settle(500);
        step("thread: at the bottom a new message comes into view, uncounted",
            mesh_thread_in_view(feed, "Llega con la vista abajo") && lv_obj_is_hidden(jump));

        /* B: the top loads older ones above, and nothing visible moves. */
        bool steady = true;
        int loads = 0;
        lv_obj_t *head = lv_obj_get_child(feed, 0);
        for (int pass = 0; pass < 12 && strcmp(lv_label_get_text(head), M_STR[lang][M_CONV_START]); pass++) {
            lv_obj_scroll_to_y(feed, 0, LV_ANIM_OFF);
            lv_obj_update_layout(feed);
            row = mesh_thread_visible_row(feed, &y0);
            if (pass == 1) {
                mesh_thread_shot_now("thread-loading", lang, wide);
            }
            settle(30);
            loads++;
            if (row && lv_obj_is_valid(row)) {
                lv_obj_get_coords(row, &a);
                if (a.y1 != y0) {
                    steady = false;
                }
            } else {
                steady = false;
            }
        }
        step("thread: loading older keeps the bubble being read where it was", steady && loads > 1);
        step("thread: the top reaches the start of the conversation",
            !strcmp(lv_label_get_text(head), M_STR[lang][M_CONV_START]) &&
                find_by_text(feed, "Buenas, ¿alguien en el valle? (0)") != NULL);
        lv_obj_scroll_to_y(feed, 0, LV_ANIM_OFF);
        settle(20);
        mesh_ui_shot("thread-start", lang, wide);
        audit_all_layers("mesh-thread", OS_LANG_LABELS[lang]);

        /* Far up a long thread, the button starts again from the newest page. */
        lv_obj_scroll_to_y(feed, 0, LV_ANIM_OFF);
        settle(20);
        lv_obj_get_coords(jump, &a);
        tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 400);
        jump = mesh_thread_jump(feed);
        step("thread: from the very top the button lands at the newest, with a short window again",
            mesh_thread_in_view(feed, "Llega con la vista abajo") &&
                find_by_text(feed, "Buenas, ¿alguien en el valle? (0)") == NULL);

        /* C: opening with more unread than fit opens at the divider. */
        os_app_home();
        settle(50);
        for (int k = 0; k < 14; k++) {
            snprintf(text, sizeof text, "%s [sin leer %d]", OTHERS[k % 7], k + 1);
            mesh_msgs_add_rx(&mont, k % 2 ? ana : luis, 0x9300 + k, t + 100 + k * 30, 1, text);
        }
        os_notify_post_ref("meshtastic", OS_NOTE_INFO, "Montaña", "Message", "c1");
        /* Landscape exercises accessory focus in physical-only mode; portrait
         * exercises the same reading position without the accessory. */
        const os_kb_mode_t kb_prev = os_input_kb_mode();
        const char *kb_env = getenv("AETHER_KEYBOARD");
        char kb_env_saved[8] = "";
        if (kb_env) {
            snprintf(kb_env_saved, sizeof kb_env_saved, "%s", kb_env);
        }
        setenv("AETHER_KEYBOARD", wide ? "1" : "0", 1);
        os_input_set_kb_mode(OS_KB_PHYSICAL);
        os_ui_keyboard_landscape_apply(wide != 0);
        settle(50);
        os_notify_activate(0);
        settle(400);
        feed = mesh_thread_feed("Buenas, ¿alguien en el valle? [sin leer 1]");
        jump = mesh_thread_jump(feed);
        lv_obj_t *div = feed ? find_by_text(feed, M_STR[lang][M_NEWLINE]) : NULL;
        lv_area_t f = {0};
        if (feed) {
            lv_obj_get_coords(feed, &f);
        }
        if (div) {
            lv_obj_get_coords(div, &a);
        }
        step("thread: unread that do not fit open at the divider, at the top",
            div && a.y1 >= f.y1 && a.y1 <= f.y1 + 16 &&
                mesh_thread_in_view(feed, "Buenas, ¿alguien en el valle? [sin leer 1]"));
        step("thread: and the button counts the unread still below",
            jump && !lv_obj_is_hidden(jump) && mesh_thread_badge(jump) != NULL);
        mesh_ui_shot("thread-unread", lang, wide);
        const int initial_unread = mesh_msgs_unread(&mont);
        step("thread: opening only reads visible messages", initial_unread > 0 && initial_unread < 14);
        step("thread: badge matches persisted unread",
            mesh_thread_badge(jump) && atoi(mesh_thread_badge(jump)) == initial_unread);
        char eighth[128];
        snprintf(eighth, sizeof eighth, "%s [sin leer 8]", OTHERS[0]);
        lv_obj_t *eighth_row = mesh_thread_find(feed, eighth);
        while (eighth_row && lv_obj_get_parent(eighth_row) != feed) {
            eighth_row = lv_obj_get_parent(eighth_row);
        }
        lv_area_t eighth_area = {0}, viewport = {0};
        if (eighth_row) {
            lv_obj_get_coords(eighth_row, &eighth_area);
        }
        lv_obj_get_content_coords(feed, &viewport);
        lv_obj_scroll_to_y(feed, lv_obj_get_scroll_y(feed) + eighth_area.y2 - viewport.y2, LV_ANIM_ON);
        settle(400);
        const int remaining = mesh_msgs_unread(&mont);
        step("thread: eight of fourteen leaves six unread", remaining == 6);
        step("thread: smooth scrolling reduces unread", remaining > 0 && remaining < initial_unread);
        step("thread: smooth scroll badge matches unread",
            mesh_thread_badge(jump) && atoi(mesh_thread_badge(jump)) == remaining);
        mesh_ui_shot("thread-partial", lang, wide);
        os_app_home();
        step("thread: leaving preserves unread", mesh_msgs_unread(&mont) == remaining);
        os_notify_post_ref("meshtastic", OS_NOTE_INFO, "Montaña", "Message", "c1");
        os_notify_activate(0);
        settle(400);
        char first_remaining[128];
        snprintf(first_remaining, sizeof first_remaining, "%s [sin leer %d]", OTHERS[(14 - remaining) % 7],
            15 - remaining);
        feed = mesh_thread_feed(first_remaining);
        jump = mesh_thread_jump(feed);
        step("thread: reopening resumes at first remaining message",
            feed && mesh_thread_in_view(feed, first_remaining));
        lv_obj_scroll_to_y(feed, lv_obj_get_scroll_y(feed) + lv_obj_get_scroll_bottom(feed), LV_ANIM_ON);
        settle(400);
        step("thread: reaching bottom reads the rest", mesh_msgs_unread(&mont) == 0);
        os_input_set_kb_mode(kb_prev);
        os_ui_keyboard_landscape_apply(false);
        if (kb_env) {
            setenv("AETHER_KEYBOARD", kb_env_saved, 1);
        } else {
            unsetenv("AETHER_KEYBOARD");
        }
        {
            /* What is still unread elsewhere stays counted; what was read does not. */
            const mesh_conv_t primary = {.channel = 0};
            char want[8];
            snprintf(want, sizeof want, "%d", mesh_msgs_unread(&primary));
            const char *rb = mesh_thread_rail_badge(feed);
            step("thread: and the rail's Chats count went down with them", rb && !strcmp(rb, want));
            mesh_msgs_add_rx(&primary, luis, 0x9400, t + 700, 1, "Otro canal");
            settle(1500);
            snprintf(want, sizeof want, "%d", mesh_msgs_unread(&primary));
            rb = mesh_thread_rail_badge(feed);
            step("thread: a message for another chat reaches the rail while it is open",
                rb && !strcmp(rb, want));
        }
        os_app_home();
    }
    /* Literal fixture counts cross the two- and three-digit boundary. */
    for (int wide = 0; wide < 2; wide++) {
        os_app_home();
        mesh_ui_seed();
        mesh_msgs_clear();
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(50);
        const uint32_t start = (uint32_t)time(NULL) - 1000;
        for (int i = 0; i < 120; i++) {
            char message[64];
            snprintf(message, sizeof message, "Pendiente %d", i + 1);
            mesh_msgs_add_rx(&mont, ana, 0xa000 + i, start + i, 1, message);
        }
        mesh_msgs_add_rx(&other, luis, 0xb000, start, 1, "Otro pendiente");
        os_app_open("meshtastic");
        settle(100);
        lv_obj_t *chats = find_by_text(lv_screen_active(), M_STR[lang][M_SEC_CHATS]);
        if (!wide && chats) {
            lv_area_t label, button;
            lv_obj_get_coords(chats, &label);
            lv_obj_get_coords(lv_obj_get_parent(chats), &button);
            step("unread: Chats stays centered with a three-digit badge",
                abs(label.x1 + label.x2 - button.x1 - button.x2) <= 2);
            lv_obj_t *count = find_by_text(lv_obj_get_parent(chats), "121");
            lv_area_t badge = {0}, segment;
            if (count) {
                lv_obj_get_coords(count, &badge);
            }
            lv_obj_get_coords(lv_obj_get_parent(lv_obj_get_parent(chats)), &segment);
            step("unread: the badge fits above the caption without clipping",
                count && badge.y2 < label.y1 && badge.y1 >= segment.y1 && badge.x1 >= segment.x1 &&
                    badge.x2 <= segment.x2);
        }
        step("unread: Chats shows the full total of 121", find_visible(lv_screen_active(), "121") != NULL);
        step("unread: conversation shows all 120 pending messages",
            find_visible(lv_screen_active(), "120") != NULL);
        mesh_ui_shot("unread-counts", lang, wide);
        step("unread: open the 120-message conversation", mesh_ui_click("Montaña"));
        lv_obj_t *feed = mesh_thread_feed("Pendiente 120");
        lv_obj_t *jump = mesh_thread_jump(feed);
        const char *badge = mesh_thread_badge(jump);
        step("unread: the down button shows more than 99", badge && atoi(badge) > 99);
        mesh_ui_shot("unread-counts-thread", lang, wide);
        if (jump) {
            lv_area_t a;
            lv_obj_get_coords(jump, &a);
            tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 400);
            /* A long window can be replaced during the jump. */
            jump = mesh_thread_jump(feed);
        }
        step("unread: one tap skips all 120 to the newest message",
            feed && mesh_thread_in_view(feed, "Pendiente 120") && lv_obj_get_scroll_bottom(feed) <= 24 &&
                jump && lv_obj_is_hidden(jump));
        step("unread: the skipped conversation is read", mesh_msgs_unread(&mont) == 0);
        os_app_home();
    }
}

/* Removing a channel from its information screen: the primary never offers
 * it, a secondary does, and confirming clears the slot and its history the
 * way Settings does -- the same svc_mesh_channel_remove() underneath. */
static bool mesh_info_row_centered(const char *label)
{
    lv_obj_t *text = find_by_text(lv_screen_active(), label);
    if (!text) {
        return false;
    }
    lv_obj_t *row = lv_obj_get_parent(lv_obj_get_parent(text));
    lv_area_t bounds;
    lv_obj_get_coords(row, &bounds);
    for (uint32_t i = 0; i < lv_obj_get_child_count(row); i++) {
        lv_area_t child;
        lv_obj_get_coords(lv_obj_get_child(row, i), &child);
        /* Centres may differ by half a pixel when heights have different parity. */
        if (abs((child.y1 + child.y2) - (bounds.y1 + bounds.y2)) > 1) {
            return false;
        }
    }
    return true;
}

static void run_mesh_channel_remove_test(void)
{
    const uint32_t peer = 0x55667788;
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int wide = 0; wide < 2; wide++) {
            os_i18n_set_lang(lang);
            os_app_home();
            mesh_ui_seed();
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(50);
            const mesh_conv_t mont = {.channel = 1}, primary = {.channel = 0};
            mesh_msgs_clear();
            mesh_msgs_add_rx(&mont, peer, 0x4401, (uint32_t)time(NULL), 1, "Goodbye channel");
            mesh_msgs_add_rx(&primary, peer, 0x4402, (uint32_t)time(NULL), 1, "Primary stays");
            mesh_msgs_save();

            /* The primary: its information has no way to remove it. */
            os_notify_post_ref("meshtastic", OS_NOTE_INFO, "LongFast", "Message", "c0");
            os_notify_activate(0);
            settle(400);
            /* The header heads the open view; the list below it carries the same
         * name, so the tap goes where the header is drawn -- low in it, under
         * the notification banner that opening from a notice leaves on top. */
            const int hx = lv_display_get_horizontal_resolution(NULL) / 2;
            const int hy = (os_ui_cutout_top() ? os_ui_cutout_top() : 48) + 92;
            tap(hx, hy, 150);
            step("primary channel information opens", os_view_depth() == 3);
            step("the primary channel cannot be removed",
                mesh_ui_button(lv_screen_active(), M_STR[lang][M_CH_REMOVE]) == NULL);
            lv_obj_t *mode_label = find_by_text(lv_screen_active(), N_STR[lang][N_AEAD]);
            lv_obj_t *mode_row = mode_label ? lv_obj_get_parent(lv_obj_get_parent(mode_label)) : NULL;
            lv_obj_t *mode = mode_row ? lv_obj_get_child(mode_row, -1) : NULL;
            step("existing channel exposes authenticated mode",
                mode && lv_obj_check_type(mode, &lv_switch_class));
            for (int enabled = 1; enabled >= 0; enabled--) {
                if (mode) {
                    lv_obj_scroll_to_view_recursive(mode, LV_ANIM_OFF);
                    settle(50);
                    lv_area_t area;
                    lv_obj_get_coords(mode, &area);
                    tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2, 80);
                }
                mesh_config_t current;
                mesh_config_load(&current);
                step("existing channel mode follows the touched switch",
                    current.channels[0].use_aead == (enabled != 0));
            }
            audit_all_layers("mesh-authenticated-channel", OS_LANG_LABELS[lang]);

            os_app_home();
            settle(30);

            os_notify_post_ref("meshtastic", OS_NOTE_INFO, "Montaña", "Message", "c1");
            os_notify_activate(0);
            settle(400);
            tap(hx, hy, 150);
            step("secondary channel information opens", os_view_depth() == 3);
            lv_obj_t *rm = mesh_ui_button(lv_screen_active(), M_STR[lang][M_CH_REMOVE]);
            step("a secondary channel offers removal", rm != NULL);
            const int rows[] = {M_CH_ALERTS, M_CH_SHARE, M_CH_SETTINGS, M_CH_CLEAR, M_CH_REMOVE};
            for (unsigned i = 0; i < sizeof rows / sizeof rows[0]; i++) {
                step("channel info: icons, text and controls are vertically centred",
                    mesh_info_row_centered(M_STR[lang][rows[i]]));
            }
            mesh_ui_shot("channel-info", lang, wide);
            step("removal asks first", mesh_ui_click(M_STR[lang][M_CH_REMOVE]));
            char named[64];
            snprintf(named, sizeof named, M_STR[lang][M_CH_REMOVE_NAMED], "Montaña");
            mesh_ui_shot("channel-remove", lang, wide);
            step("cancel keeps the channel", mesh_ui_click(M_STR[lang][M_WP_CANCEL]));
            mesh_config_t cfg;
            mesh_config_load(&cfg);
            step("after cancel the slot and its history are intact",
                cfg.channels[1].enabled && mesh_msgs_find(&mont, 0x4401) != NULL);
            mesh_ui_click(M_STR[lang][M_CH_REMOVE]);
            step("the named button removes it", mesh_ui_click(named));
            settle(120);
            mesh_config_load(&cfg);
            step("the slot is cleared and the primary kept",
                !cfg.channels[1].enabled && cfg.channels[0].enabled);
            step("its history went and the primary's stayed",
                !mesh_msgs_find(&mont, 0x4401) && mesh_msgs_find(&primary, 0x4402));
            step("back at the chat list, without the channel",
                os_view_depth() == 1 && !find_by_text(lv_screen_active(), "Montaña"));
            os_app_home();
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    settle(30);
}

/* A RADIO PROFILE SWITCH KEEPS WHAT IT LEAVES. Channels and their history
 * from LongFast stay under LongFast after moving to MediumFast -- listed apart,
 * readable, not writable, still named "LongFast" -- and moving back brings
 * them back. The switch is made the way Settings makes it: a config save. */
/* The preview leads with the sender's name, which other suites may have set. */
static bool mesh_ui_label_with(lv_obj_t *o, const char *needle)
{
    if (lv_obj_is_hidden(o)) {
        return false;
    }
    if (lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), needle)) {
        return true;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        if (mesh_ui_label_with(lv_obj_get_child(o, i), needle)) {
            return true;
        }
    }
    return false;
}

/* A list swallows a tap that lands within SCROLL_TAP_SETTLE_MS of a scroll:
 * bring the row into view, let the list settle, then tap it. */
static bool mesh_ui_click_settled(const char *text)
{
    lv_obj_t *b = mesh_ui_button(lv_screen_active(), text);
    if (b) {
        lv_obj_scroll_to_view_recursive(b, LV_ANIM_OFF);
        settle(80);
    }
    return mesh_ui_click(text);
}

static void mesh_profile_set(const char *preset)
{
    mesh_config_t cfg;
    mesh_config_load(&cfg);
    snprintf(cfg.preset, sizeof cfg.preset, "%s", preset);
    cfg.community_profile[0] = '\0';
    cfg.use_preset = true;
    cfg.bandwidth_hz = cfg.spread_factor = cfg.coding_rate = 0;
    cfg.slot = 0;
    cfg.override_freq_hz = 0;
    mesh_config_reprepare(&cfg);
    mesh_config_save(&cfg);
}

static void run_mesh_profile_test(void)
{
    const uint32_t peer = 0x55667788;
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int wide = 0; wide < 2; wide++) {
            os_i18n_set_lang(lang);
            os_app_home();
            mesh_profiles_clear();
            mesh_profiles_save();
            mesh_ui_seed();
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(50);
            mesh_config_t cfg;
            mesh_config_load(&cfg);
            const uint32_t longfast = mesh_config_profile_id(&cfg);
            const uint32_t now = (uint32_t)time(NULL);
            const mesh_conv_t primary = {.channel = 0}, dm = {.dm = true, .node = peer};
            mesh_msgs_clear();
            mesh_msgs_add_rx(&primary, peer, 0x5501, now - 60, 1, "Kept on LongFast");
            mesh_msgs_add_rx(&dm, peer, 0x5502, now - 50, 1, "Direct on LongFast");
            mesh_node_t *n = mesh_nodedb_heard(peer, now - 50, -70, 5, 1);
            if (n) {
                n->heard_profile = longfast;
            }

            mesh_profile_set("MediumFast");
            mesh_config_load(&cfg);
            step("profiles: MediumFast starts with the default channel alone",
                cfg.channels[0].enabled && !cfg.channels[1].enabled &&
                    !strcmp(mesh_channel_effective_name(&cfg.channels[0]), "MediumFast"));
            step("profiles: LongFast's channels are kept", mesh_profiles_find(longfast) != NULL);
            mesh_msgs_add_rx(&dm, peer, 0x5503, now - 10, 1, "Direct on MediumFast");
            mesh_msgs_save();

            os_app_open("meshtastic");
            settle(80);
            step("profiles: the live default channel is MediumFast",
                find_by_text(lv_screen_active(), "MediumFast") != NULL);
            step("profiles: LongFast's message is not under MediumFast",
                find_by_text(lv_screen_active(), "Kept on LongFast") == NULL);
            step("profiles: no kept channel among the live ones",
                find_by_text(lv_screen_active(), "Montaña") == NULL);
            step("profiles: the kept profiles have their heading",
                find_by_text(lv_screen_active(), M_STR[lang][M_KEPT_PROFILES]) != NULL);
            char heard[64];
            snprintf(heard, sizeof heard, M_STR[lang][M_HEARD_ON], "LongFast");
            step("profiles: the direct chat says where its peer was heard",
                find_by_text(lv_screen_active(), heard) != NULL);
            mesh_ui_shot("profiles-chats", lang, wide);
            audit_all_layers("mesh-profiles", OS_LANG_LABELS[lang]);

            step("profiles: the kept profile opens", mesh_ui_click_settled("LongFast \302\267 EU_868"));
            settle(40);
            step("profiles: its view is one level down", os_view_depth() == 2);
            step("profiles: the kept default channel is still called LongFast",
                find_by_text(lv_screen_active(), "LongFast") != NULL);
            step("profiles: and Montaña is there with it",
                find_by_text(lv_screen_active(), "Montaña") != NULL);
            char sw[64];
            snprintf(sw, sizeof sw, M_STR[lang][M_KEPT_SWITCH], "LongFast");
            step("profiles: the way back is offered", mesh_ui_button(lv_screen_active(), sw) != NULL);
            mesh_ui_shot("profiles-kept", lang, wide);
            audit_all_layers("mesh-profiles-kept", OS_LANG_LABELS[lang]);

            step("profiles: a kept channel opens", mesh_ui_click_settled("LongFast"));
            settle(80);
            step("profiles: its thread shows what was said",
                find_by_text(lv_screen_active(), "Kept on LongFast") != NULL);
            step("profiles: nothing to write in", mesh_ui_textarea(lv_screen_active()) == NULL);
            lv_obj_t *back = mesh_ui_button(lv_screen_active(), sw);
            step("profiles: the switch sits in reach", back && mesh_ui_inside(back));
            mesh_ui_shot("profiles-thread", lang, wide);
            audit_all_layers("mesh-profiles-thread", OS_LANG_LABELS[lang]);
            os_view_pop();
            settle(20);
            os_view_pop();
            settle(40);

            /* The row is three lines tall, past mesh_ui_click()'s button height:
         * tap the clickable row that holds the preview. */
            lv_obj_t *preview = find_by_text(lv_screen_active(), "Direct on MediumFast");
            lv_obj_t *dm_row = preview;
            while (dm_row && !(lv_obj_is_clickable(dm_row) && lv_obj_get_event_count(dm_row) > 0)) {
                dm_row = lv_obj_get_parent(dm_row);
            }
            if (dm_row) {
                lv_obj_scroll_to_view_recursive(dm_row, LV_ANIM_OFF);
                settle(80);
                lv_area_t a;
                lv_obj_get_coords(dm_row, &a);
                tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 80);
            }
            step("profiles: the direct chat opens", dm_row != NULL && os_view_depth() == 2);
            settle(80);
            char on[64];
            snprintf(on, sizeof on, M_STR[lang][M_ON_PROFILE], "MediumFast");
            step("profiles: the direct thread marks where the radio changed",
                find_by_text(lv_screen_active(), on) != NULL);
            mesh_ui_shot("profiles-direct", lang, wide);
            audit_all_layers("mesh-profiles-direct", OS_LANG_LABELS[lang]);
            os_view_pop();
            settle(40);

            step("profiles: back to the kept profile", mesh_ui_click_settled("LongFast \302\267 EU_868"));
            settle(40);
            step("profiles: switching back", mesh_ui_click_settled(sw));
            settle(120);
            mesh_config_load(&cfg);
            step("profiles: LongFast is live again with Montaña",
                mesh_config_profile_id(&cfg) == longfast && cfg.channels[1].enabled &&
                    !strcmp(cfg.channels[1].name, "Montaña"));
            step("profiles: back at the chats", os_view_depth() == 1);
            mesh_ui_shot("profiles-back", lang, wide);
            step("profiles: LongFast's message is live again",
                mesh_ui_label_with(lv_screen_active(), "Kept on LongFast"));
            step("profiles: a silent MediumFast left nothing to keep",
                find_by_text(lv_screen_active(), M_STR[lang][M_KEPT_PROFILES]) == NULL);
            os_app_home();
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    settle(30);
}

/* NOTIFICATIONS AGAINST WHAT IS ON SCREEN. A conversation being read is not
 * notified; one left open behind a dark or locked screen is, and the notice
 * stays until somebody unlocks and actually sees the thread. Reported on V1:
 * the lock screen lit up with the notice and it vanished before unlocking,
 * because the open thread kept marking messages read with nobody looking. */
static bool mesh_note_has(const char *ref)
{
    os_note_view_t note;
    for (int i = 0; os_notify_at(i, &note); i++) {
        if (!strcmp(note.app_id, "meshtastic") && !strcmp(note.ref, ref)) {
            return true;
        }
    }
    return false;
}

static void run_mesh_notify_test(void)
{
    os_i18n_set_lang(OS_LANG_EN);
    const uint32_t peer = 0x55667788;
    const mesh_conv_t mont = {.channel = 1};
    const int timeout = os_power_screen_timeout();
    os_power_set_screen_timeout(0);
    os_app_home();
    mesh_ui_seed();
    os_ui_set_rotation_mode(0);
    settle(40);
    mesh_msgs_clear();
    mesh_msgs_add_rx(&mont, peer, 0x5501, (uint32_t)time(NULL) - 60, 1, "Earlier");
    mesh_msgs_save();
    os_notify_post_ref("meshtastic", OS_NOTE_INFO, "Montaña", "Message", "c1");
    os_notify_activate(0);
    settle(400);
    step("notify: the channel's thread is open and read",
        os_view_depth() == 2 && mesh_msgs_unread(&mont) == 0);

    /* 1. Read in front of us: no notice, and it is read. */
    mesh_msgs_add_rx(&mont, peer, 0x5502, (uint32_t)time(NULL), 1, "While reading");
    svc_mesh_refresh_notifications();
    /* At once, before the thread's next tick: a notice that it posts and the
     * thread then drops has already been seen and heard. */
    step("notify: a message in the open conversation is not notified", !mesh_note_has("c1"));
    settle(450);
    step("notify: and it is read, being on screen", mesh_msgs_unread(&mont) == 0);

    /* 2. The panel goes dark on its timeout with the thread still open. */
    /* The harness holds a wake lock so nothing sleeps under it; let go. */
    os_power_wake_unlock();
    os_power_set_screen_timeout(1);
    for (int i = 0; i < 400 && os_power_screen_is_on(); i++) {
        settle(5);
    }
    step("notify: the screen times out", !os_power_screen_is_on());
    settle(450);
    mesh_msgs_add_rx(&mont, peer, 0x5503, (uint32_t)time(NULL), 1, "While dark");
    svc_mesh_refresh_notifications();
    settle(800);
    step("notify: with the screen off it is notified", mesh_note_has("c1"));
    step("notify: and stays unread", mesh_msgs_unread(&mont) == 1);

    /* 3. It wakes on the lock screen; the notice must survive being shown. */
    os_power_set_screen_timeout(0);
    os_power_wake();
    os_power_wake_lock();
    settle(200);
    if (!os_lock_is_locked()) {
        os_lock_lock();
    }
    settle(1500);
    step("notify: on the lock screen the notice stays", mesh_note_has("c1") && mesh_msgs_unread(&mont) == 1);

    /* 4. Unlocked, the thread is in front again: read, and the notice goes. */
    os_lock_unlock();
    settle(1500);
    step("notify: once unlocked the thread marks it read", mesh_msgs_unread(&mont) == 0);
    step("notify: and drops the notice", !mesh_note_has("c1"));

    os_power_set_screen_timeout(timeout);
    os_app_home();
    settle(40);
}

static lv_obj_t *mesh_config_field(const char *label)
{
    lv_obj_t *l = find_by_text(lv_screen_active(), label);
    if (!l) {
        return NULL;
    }
    lv_obj_t *parent = lv_obj_get_parent(l);
    for (uint32_t i = 0; i < lv_obj_get_child_count(parent); i++) {
        lv_obj_t *child = lv_obj_get_child(parent, i);
        if (lv_obj_check_type(child, &lv_textarea_class)) {
            return child;
        }
    }
    return NULL;
}

/* Read the independently known fixture bytes without reloading the live model.
 * mesh_msgs_load() clears that model before opening the file; the supervisor
 * can save concurrently, so using load here can destroy the test's own fixture. */
static bool mesh_saved_removal(void)
{
    char saved[4096];
    for (int attempt = 0; attempt < 20; attempt++) {
        FILE *file = fopen(MESH_MSGS_PATH, "r");
        if (file) {
            const size_t n = fread(saved, 1, sizeof saved - 1, file);
            saved[n] = '\0';
            fclose(file);
            if (!strstr(saved, "12345678 ") && strstr(saved, "Primary survives") &&
                strstr(saved, "Direct survives")) {
                return true;
            }
        }
        settle(5);
    }
    return false;
}

static void run_mesh_config_test(void)
{
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int wide = 0; wide < 2; wide++) {
            os_app_home();
            os_i18n_set_lang((os_lang_t)lang);
            os_ui_set_keyboard_landscape(false);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            mesh_config_t cfg;
            mesh_test_config_defaults(&cfg, 0x6b259ffd);
            step("community-profile fixture applies SFNarrow", mesh_config_apply_community(&cfg, "SFNarrow"));
            cfg.override_freq_hz = 869618000u;
            mesh_config_reprepare(&cfg);
            snprintf(cfg.long_name, sizeof cfg.long_name, "My test node");
            snprintf(cfg.short_name, sizeof cfg.short_name, "SELF");
            snprintf(cfg.status, sizeof cfg.status, "On the trail");
            mesh_config_save(&cfg);
            os_app_open("meshtastic");
            settle(80);
            mesh_ui_shot("config-chats", lang, wide);
            step("the fourth section opens my node",
                mesh_ui_click(N_STR[lang][N_MY_NODE]) && os_view_depth() == 1);
            mesh_ui_shot("config-own", lang, wide);
            lv_obj_t *radio_settings = mesh_ui_button(lv_screen_active(), M_STR[lang][M_CH_SETTINGS]);
            step("own-node settings action fits without scrolling",
                radio_settings && mesh_ui_inside(radio_settings));
            step("My node shows the community profile and selected region",
                find_by_text(lv_screen_active(), "SFNarrow · EU_868") != NULL);
            audit_all_layers("mesh-own", OS_LANG_LABELS[lang]);
            step("one explicit edit action opens the editor",
                mesh_ui_click(N_STR[lang][N_EDIT_NODE]) && os_view_depth() == 2);
            lv_obj_t *ln = mesh_config_field(N_STR[lang][N_LONG]);
            lv_obj_t *sn = mesh_config_field(N_STR[lang][N_SHORT]);
            lv_obj_t *st = mesh_config_field(N_STR[lang][N_STATUS]);
            step("the identity editor has all three fields", ln && sn && st);
            if (ln && sn && st) {
                lv_textarea_set_text(ln, "12345678901234567890123ñ");
                step("long names stop at 24 bytes without cutting UTF-8",
                    !strcmp(lv_textarea_get_text(ln), "12345678901234567890123"));
                lv_textarea_set_text(ln, "12345678901234567890🧭");
                step("a complete four-byte emoji fits at the 24-byte boundary",
                    strlen(lv_textarea_get_text(ln)) == 24);
                lv_textarea_set_text(ln, "Álvaro on air");
                lv_textarea_set_text(sn, "P4");
                lv_textarea_set_text(st, "Cumbre alcanzada");
                mesh_config_t before;
                mesh_config_load(&before);
                step("typing leaves the saved identity untouched",
                    !strcmp(before.long_name, "My test node") && !strcmp(before.status, "On the trail"));
                lv_obj_t *save_action = mesh_ui_button(lv_screen_active(), N_STR[lang][N_SAVE]);
                lv_obj_t *cancel_action = mesh_ui_button(lv_screen_active(), N_STR[lang][N_CANCEL]);
                step("identity Save and Cancel fit without scrolling", save_action && cancel_action &&
                                                                           mesh_ui_inside(save_action) &&
                                                                           mesh_ui_inside(cancel_action));
                mesh_ui_shot("config-editor", lang, wide);
                audit_all_layers("mesh-own-editor", OS_LANG_LABELS[lang]);
                step("cancel returns to own node",
                    mesh_ui_click(N_STR[lang][N_CANCEL]) && os_view_depth() == 1);
                mesh_config_load(&before);
                step("cancel keeps the original identity",
                    !strcmp(before.long_name, "My test node") && !strcmp(before.status, "On the trail"));
                mesh_ui_click(N_STR[lang][N_EDIT_NODE]);
                ln = mesh_config_field(N_STR[lang][N_LONG]);
                sn = mesh_config_field(N_STR[lang][N_SHORT]);
                st = mesh_config_field(N_STR[lang][N_STATUS]);
                lv_textarea_set_text(ln, "Álvaro on air");
                lv_textarea_set_text(sn, "x");
                step("one-byte short names are refused",
                    mesh_ui_click(N_STR[lang][N_SAVE]) && os_view_depth() == 2 &&
                        find_by_text(lv_screen_active(), N_STR[lang][N_NAME_BAD]));
                lv_textarea_set_text(sn, "P4");
                lv_textarea_set_text(st, "Cumbre alcanzada");
                lv_obj_t *policy_label = find_by_text(lv_screen_active(), N_STR[lang][N_SIGNATURES]);
                lv_obj_t *policy_row =
                    policy_label ? lv_obj_get_parent(lv_obj_get_parent(policy_label)) : NULL;
                lv_obj_t *policy = policy_row ? lv_obj_get_child(policy_row, -1) : NULL;
                step("signature policy control exists",
                    policy && lv_obj_check_type(policy, &lv_dropdown_class));
                if (policy) {
                    lv_dropdown_set_selected(policy, MESH_SIGNATURE_BALANCED);
                }
                step("save returns to my node", mesh_ui_click(N_STR[lang][N_SAVE]) && os_view_depth() == 1);
                mesh_config_load(&before);
                step("save persists signature policy", before.signature_policy == MESH_SIGNATURE_BALANCED);
                step("save persists exact names and status", !strcmp(before.long_name, "Álvaro on air") &&
                                                                 !strcmp(before.short_name, "P4") &&
                                                                 !strcmp(before.status, "Cumbre alcanzada"));
                step("identity edits preserve radio and channels",
                    !strcmp(before.preset, cfg.preset) && before.channels[0].enabled &&
                        before.channels[0].psk[0] == 1 && !before.position_enabled);
                step("the node profile refreshes after save",
                    find_by_text(lv_screen_active(), "Álvaro on air") &&
                        find_by_text(lv_screen_active(), "Cumbre alcanzada"));
                mesh_ui_click(N_STR[lang][N_EDIT_NODE]);
                st = mesh_config_field(N_STR[lang][N_STATUS]);
                lv_textarea_set_text(st, "");
                mesh_ui_click(N_STR[lang][N_SAVE]);
                mesh_config_load(&before);
                step("an empty status clears it", !before.status[0]);
                mesh_ui_click(N_STR[lang][N_EDIT_NODE]);
                st = mesh_config_field(N_STR[lang][N_STATUS]);
                char eighty[81], over[85];
                for (int i = 0; i < 40; i++) {
                    memcpy(eighty + i * 2, "ñ", 2);
                }
                eighty[80] = '\0';
                snprintf(over, sizeof over, "%s🧭", eighty);
                lv_textarea_set_text(st, over);
                step("status budget keeps 80 bytes on a UTF-8 boundary",
                    !strcmp(lv_textarea_get_text(st), eighty));
                os_ui_set_rotation_mode(wide ? 0 : 90);
                settle(60);
                step("rotation keeps the unsaved status", !strcmp(lv_textarea_get_text(st), eighty));
                mesh_ui_click(N_STR[lang][N_CANCEL]);
                os_ui_set_rotation_mode(wide ? 90 : 0);
                settle(60);
                mesh_config_load(&before);
                step("cancel after rotation still discards the draft", !before.status[0]);
            }
            os_app_home();
            os_app_open("settings");
            app_settings_open_section("Meshtastic");
            settle(50);
            step("settings retains radio and moves position to my node",
                find_by_text(lv_screen_active(), D_STR[lang][D_MESH_RADIO]) &&
                    !find_by_text(lv_screen_active(), N_STR[lang][N_LOCATION]));
            step("settings omits identity, channels and duplicate alerts",
                !find_by_text(lv_screen_active(), D_STR[lang][D_MESH_IDENTITY]) &&
                    !find_by_text(lv_screen_active(), D_STR[lang][D_MESH_CHANS]) &&
                    !find_by_text(lv_screen_active(), D_STR[lang][D_MESH_ALERTS]));
            step("standard and community choices share one profile selector",
                find_by_text(lv_screen_active(), D_STR[lang][D_MESH_COMMUNITY]) == NULL);
            lv_obj_t *profile_dd = mesh_ui_labeled_dropdown(D_STR[lang][D_MESH_PRESET]);
            char selected_profile[80] = {0}, expected_profile[80];
            snprintf(expected_profile, sizeof expected_profile, "SFNarrow · %s",
                D_STR[lang][D_MESH_COMMUNITY_TAG]);
            if (profile_dd) {
                lv_dropdown_get_selected_str(profile_dd, selected_profile, sizeof selected_profile);
            }
            step("the profile selector names SFNarrow, not its modem placeholder",
                profile_dd && !strcmp(selected_profile, expected_profile));
            step("settings explains that band choice depends on the device",
                find_by_text(lv_screen_active(), D_STR[lang][D_MESH_RF_NOTE]) != NULL);
            step("power shows the board's conducted limit",
                find_by_text(lv_screen_active(), "22 dBm") != NULL);
            lv_obj_t *region_dd = mesh_ui_dropdown(lv_screen_active());
            const bool lr2021 = board_lora_kind() == BOARD_LORA_LR2021;
            const bool has_ant_selector =
                find_by_text(lv_screen_active(), D_STR[lang][D_MESH_ANT_EXT]) != NULL;
            if (lr2021 && has_ant_selector && board_lora_antenna() == BOARD_ANT_INTERNAL) {
                const char *before = region_dd ? lv_dropdown_get_options(region_dd) : "";
                step("V1 LR2021 offers 2.4 GHz on its internal antenna too",
                    before && strstr(before, "LORA_24") && board_lora_supports_region(13));
            }
            char selected_region[32] = {0};
            if (region_dd) {
                lv_dropdown_get_selected_str(region_dd, selected_region, sizeof selected_region);
            }
            bool opened_regions = region_dd && !strcmp(selected_region, "EU_868");
            if (opened_regions) {
                lv_dropdown_open(region_dd);
            }
            settle(30);
            const char *region_options = region_dd ? lv_dropdown_get_options(region_dd) : "";
            bool has_24 = region_options && strstr(region_options, "LORA_24");
            step("2.4 GHz region follows LR2021 antenna capability",
                opened_regions && (has_24 == board_lora_supports_region(13)) && (!lr2021 || has_24));
            mesh_ui_shot("config-regions", lang, wide);
            if (board_lora_supports_region(2) && board_lora_supports_region(3)) {
                step("433 and 868 regions are offered for user selection",
                    region_options && strstr(region_options, "EU_433") && strstr(region_options, "EU_868"));
            }
            if (opened_regions) {
                lv_dropdown_close(region_dd);
            }
            char sfnarrow_option[80], medium24_option[80];
            snprintf(
                sfnarrow_option, sizeof sfnarrow_option, "SFNarrow · %s", D_STR[lang][D_MESH_COMMUNITY_TAG]);
            snprintf(
                medium24_option, sizeof medium24_option, "Medium24 · %s", D_STR[lang][D_MESH_COMMUNITY_TAG]);
            const int sfnarrow_index = mesh_ui_dropdown_option(profile_dd, sfnarrow_option);
            const int medium24_index = mesh_ui_dropdown_option(profile_dd, medium24_option);
            step("only the selected region's community profile appears",
                sfnarrow_index >= 0 && medium24_index < 0);
            if (lang == OS_LANG_EN && !wide && board_lora_supports_region(13) && sfnarrow_index >= 0) {
                mesh_config_t selected;
                mesh_config_load(&selected);
                step("opening SFNarrow keeps its imported explicit frequency",
                    selected.region == MESH_REGION_EU_868 && selected.override_freq_hz == 869618000u &&
                        mesh_config_frequency_hz(&selected) == 869618000u);

                const int lora24_index = mesh_ui_dropdown_option(region_dd, "LORA_24");
                if (lora24_index >= 0) {
                    lv_dropdown_set_selected(region_dd, (uint32_t)lora24_index);
                    lv_obj_send_event(region_dd, LV_EVENT_VALUE_CHANGED, NULL);
                }
                profile_dd = mesh_ui_labeled_dropdown(D_STR[lang][D_MESH_PRESET]);
                const int medium24_in_lora24 = mesh_ui_dropdown_option(profile_dd, medium24_option);
                const int sfnarrow_in_lora24 = mesh_ui_dropdown_option(profile_dd, sfnarrow_option);
                char active_region[32] = {0};
                if (region_dd) {
                    lv_dropdown_get_selected_str(region_dd, active_region, sizeof active_region);
                }
                step("Medium24 appears only after selecting LORA_24",
                    lora24_index >= 0 && medium24_in_lora24 >= 0 && sfnarrow_in_lora24 < 0 &&
                        !strcmp(active_region, "LORA_24"));
                if (lora24_index >= 0 && medium24_in_lora24 >= 0) {
                    lv_dropdown_set_selected(profile_dd, (uint32_t)medium24_in_lora24);
                    lv_obj_send_event(profile_dd, LV_EVENT_VALUE_CHANGED, NULL);
                }
                mesh_config_load(&selected);
                step("selecting Medium24 applies its own region and channel",
                    lora24_index >= 0 && medium24_in_lora24 >= 0 && selected.region == MESH_REGION_LORA_24 &&
                        !strcmp(selected.community_profile, "Medium24") &&
                        !strcmp(mesh_config_display_name(&selected), "Medium24") &&
                        mesh_config_frequency_hz(&selected) == 2482000000u);

                const int eu868_index = mesh_ui_dropdown_option(region_dd, "EU_868");
                if (eu868_index >= 0) {
                    lv_dropdown_set_selected(region_dd, (uint32_t)eu868_index);
                    lv_obj_send_event(region_dd, LV_EVENT_VALUE_CHANGED, NULL);
                }

                const int eu433_index = mesh_ui_dropdown_option(region_dd, "EU_433");
                if (eu433_index >= 0) {
                    lv_dropdown_set_selected(region_dd, (uint32_t)eu433_index);
                    lv_obj_send_event(region_dd, LV_EVENT_VALUE_CHANGED, NULL);
                }
                profile_dd = mesh_ui_labeled_dropdown(D_STR[lang][D_MESH_PRESET]);
                const int sfnarrow_in_eu433 = mesh_ui_dropdown_option(profile_dd, sfnarrow_option);
                const int medium24_in_eu433 = mesh_ui_dropdown_option(profile_dd, medium24_option);
                step("neither community profile appears in EU_433",
                    eu433_index >= 0 && sfnarrow_in_eu433 < 0 && medium24_in_eu433 < 0);

                if (eu868_index >= 0) {
                    lv_dropdown_set_selected(region_dd, (uint32_t)eu868_index);
                    lv_obj_send_event(region_dd, LV_EVENT_VALUE_CHANGED, NULL);
                }
                profile_dd = mesh_ui_labeled_dropdown(D_STR[lang][D_MESH_PRESET]);
                const int restore_sfnarrow = mesh_ui_dropdown_option(profile_dd, sfnarrow_option);
                const int medium24_in_eu868 = mesh_ui_dropdown_option(profile_dd, medium24_option);
                if (eu868_index >= 0 && restore_sfnarrow >= 0) {
                    lv_dropdown_set_selected(profile_dd, (uint32_t)restore_sfnarrow);
                    lv_obj_send_event(profile_dd, LV_EVENT_VALUE_CHANGED, NULL);
                }
                mesh_config_load(&selected);
                step("switching back selects the named SFNarrow profile",
                    eu868_index >= 0 && restore_sfnarrow >= 0 && medium24_in_eu868 < 0 &&
                        selected.region == MESH_REGION_EU_868 &&
                        !strcmp(selected.community_profile, "SFNarrow") &&
                        mesh_config_frequency_hz(&selected) == 869618750u &&
                        !strcmp(mesh_config_display_name(&selected), "SFNarrow"));
            }
            mesh_ui_shot("config-settings", lang, wide);
            audit_all_layers("mesh-settings", OS_LANG_LABELS[lang]);
            os_app_home();
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
    mesh_ui_seed();
}

/* Channel keys are independent of the node's fixed identity fixture. */
static void run_mesh_key_input_test(void)
{
    static const char literal[] = "QUJDREVGR0hJSktMTU5PUA==";
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int wide = 0; wide < 2; wide++) {
            os_app_home();
            os_i18n_set_lang((os_lang_t)lang);
            os_ui_set_keyboard_landscape(false);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            mesh_config_t cfg;
            mesh_test_config_defaults(&cfg, 0x6b259ffd);
            cfg.has_pkc_key = true;
            memset(cfg.pkc_private, 0xa5, sizeof cfg.pkc_private);
            mesh_config_save(&cfg);
            os_app_open("meshtastic");
            settle(60);
            lv_obj_t *add = mesh_ui_button(lv_screen_active(), N_STR[lang][N_ADD]);
            step("compact add action fits and retains its touch target",
                add && mesh_ui_inside(add) && lv_obj_get_width(add) < 280 && lv_obj_get_height(add) >= 88);
            mesh_ui_shot("keys-chats", lang, wide);
            step("compact add action opens channel actions", mesh_ui_click(N_STR[lang][N_ADD]));
            step("create opens key form", mesh_ui_click(N_STR[lang][N_CHAN_CREATE]));
            mesh_ui_shot("keys-default", lang, wide);
            step("default explains the actual AQ== key",
                find_by_text(lv_screen_active(), N_STR[lang][N_CHAN_DEFAULT_NOTE]) != NULL);
            step("key selector opens", mesh_ui_click(N_STR[lang][N_CHAN_DEFAULT]));
            mesh_ui_shot("keys-options", lang, wide);
            audit_all_layers("mesh-key-options", OS_LANG_LABELS[lang]);
            step("manual key can be chosen", mesh_ui_click(N_STR[lang][N_CHAN_ENTER]));
            lv_obj_t *name = mesh_config_field(N_STR[lang][N_CHAN_NAME]);
            lv_obj_t *key = mesh_config_field(N_STR[lang][N_CHAN_KEY_VALUE]);
            step("manual key field is visible", name && key && !lv_obj_is_hidden(lv_obj_get_parent(key)));
            if (!name || !key) {
                os_app_home();
                continue;
            }
            lv_textarea_set_text(name, "Manual");
            lv_textarea_set_text(key, "notakey");
            mesh_ui_click(N_STR[lang][N_CHAN_SAVE]);
            mesh_config_load(&cfg);
            step("invalid key reports an error without adding a channel",
                os_view_depth() == 3 && !cfg.channels[1].enabled &&
                    find_by_text(lv_screen_active(), N_STR[lang][N_CHAN_KEY_ERROR]));
            os_clipboard_set(literal);
            step("paste key action", mesh_ui_click(N_STR[lang][N_CHAN_PASTE_KEY]));
            step("pasting preserves literal Base64 case", !strcmp(lv_textarea_get_text(key), literal));
            os_ui_set_rotation_mode(wide ? 0 : 90);
            settle(40);
            step("rotation preserves the channel draft",
                !strcmp(lv_textarea_get_text(key), literal) && !strcmp(lv_textarea_get_text(name), "Manual"));
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(40);
            mesh_ui_shot("keys-manual", lang, wide);
            audit_all_layers("mesh-key-manual", OS_LANG_LABELS[lang]);
            lv_obj_t *aead_label = find_by_text(lv_screen_active(), N_STR[lang][N_AEAD]);
            lv_obj_t *aead_row = aead_label ? lv_obj_get_parent(lv_obj_get_parent(aead_label)) : NULL;
            lv_obj_t *aead = aead_row ? lv_obj_get_child(aead_row, -1) : NULL;
            if (aead) {
                lv_obj_scroll_to_view_recursive(aead, LV_ANIM_OFF);
                settle(80);
                lv_area_t area;
                lv_obj_get_coords(aead, &area);
                tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2, 50);
            }
            step("authenticated-channel switch responds to touch",
                aead && lv_obj_has_state(aead, LV_STATE_CHECKED));
            step("manual key saves", mesh_ui_click(N_STR[lang][N_CHAN_SAVE]) && os_view_depth() == 1);
            mesh_config_load(&cfg);
            step("authenticated channel mode persists", cfg.channels[1].use_aead);
            step("manual key stores independent known bytes",
                cfg.channels[1].enabled && cfg.channels[1].psk_len == 16 &&
                    !memcmp(cfg.channels[1].psk, "ABCDEFGHIJKLMNOP", 16));
            step("channel creation preserves node identity", cfg.has_pkc_key && cfg.pkc_private[0] == 0xa5 &&
                                                                 cfg.pkc_private[31] == 0xa5 &&
                                                                 cfg.node_num == 0x6b259ffd);
            mesh_ui_click(N_STR[lang][N_ADD]);
            mesh_ui_click(N_STR[lang][N_CHAN_CREATE]);
            name = mesh_config_field(N_STR[lang][N_CHAN_NAME]);
            lv_textarea_set_text(name, "Generated");
            mesh_ui_click(N_STR[lang][N_CHAN_DEFAULT]);
            mesh_ui_click(N_STR[lang][N_CHAN_GENERATE]);
            key = mesh_config_field(N_STR[lang][N_CHAN_KEY_VALUE]);
            uint8_t first[32], second[32];
            step("generated key is visible as AES-256",
                key && mesh_config_psk_parse(lv_textarea_get_text(key), first) == 32);
            step("regenerate key action", mesh_ui_click(N_STR[lang][N_CHAN_REGENERATE]));
            step("regeneration changes only the draft",
                mesh_config_psk_parse(lv_textarea_get_text(key), second) == 32 && memcmp(first, second, 32));
            mesh_ui_shot("keys-generated", lang, wide);
            mesh_ui_click(N_STR[lang][N_CHAN_SAVE]);
            mesh_config_load(&cfg);
            step("save keeps the exact displayed key", cfg.channels[2].enabled &&
                                                           cfg.channels[2].psk_len == 32 &&
                                                           !memcmp(cfg.channels[2].psk, second, 32));
            for (int clear = 0; clear < 2; clear++) {
                mesh_ui_click(N_STR[lang][N_ADD]);
                mesh_ui_click(N_STR[lang][N_CHAN_CREATE]);
                name = mesh_config_field(N_STR[lang][N_CHAN_NAME]);
                lv_textarea_set_text(name, clear ? "Clear" : "Default");
                if (clear) {
                    mesh_ui_click(N_STR[lang][N_CHAN_DEFAULT]);
                    mesh_ui_click(N_STR[lang][N_CHAN_CLEAR]);
                }
                mesh_ui_click(N_STR[lang][N_CHAN_SAVE]);
                mesh_config_load(&cfg);
                step("default and no-encryption have distinct keys",
                    clear ? cfg.channels[4].enabled && cfg.channels[4].psk_len == 0
                          : cfg.channels[3].enabled && cfg.channels[3].psk_len == 1 &&
                                cfg.channels[3].psk[0] == 1);
            }
            mesh_ui_click("Default");
            mesh_ui_click("Default");
            step("default channel uses the default-key label",
                find_by_text(lv_screen_active(), M_STR[lang][M_SEC_DEFAULT]) != NULL);
            os_app_home();
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
}

static lv_obj_t *mesh_telemetry_switch_for(const char *label)
{
    lv_obj_t *l = find_by_text(lv_screen_active(), label);
    lv_obj_t *row = l ? lv_obj_get_parent(lv_obj_get_parent(l)) : NULL;
    lv_obj_t *sw = row ? lv_obj_get_child(row, -1) : NULL;
    return sw && lv_obj_check_type(sw, &lv_switch_class) ? sw : NULL;
}

/* A wrapped telemetry row may exceed the generic helper's 120 px cap. Tap
 * its real label after scrolling the row, including the longer translations. */
static bool mesh_telemetry_tap(const char *label)
{
    lv_obj_t *sw = mesh_telemetry_switch_for(label);
    if (!sw || lv_obj_has_state(sw, LV_STATE_DISABLED)) {
        return false;
    }
    lv_obj_scroll_to_view_recursive(lv_obj_get_parent(sw), LV_ANIM_OFF);
    settle(30);
    lv_obj_t *text = find_by_text(lv_screen_active(), label);
    lv_area_t area;
    lv_obj_get_coords(text, &area);
    tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2, 80);
    return true;
}

static void run_mesh_telemetry_ui_test(void)
{
    const int labels[] = {
        N_TELEM_BATTERY, N_TELEM_VOLTAGE, N_TELEM_CHANNEL, N_TELEM_AIRTIME, N_TELEM_UPTIME, N_TELEM_CURRENT};
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (int wide = 0; wide < 2; wide++) {
            os_app_home();
            os_i18n_set_lang((os_lang_t)lang);
            os_ui_set_keyboard_landscape(false);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            mesh_config_t cfg;
            mesh_test_config_defaults(&cfg, 0x6b259ffd);
            mesh_config_save(&cfg);
            os_app_open("meshtastic");
            settle(60);
            step("telemetry entry is in My node",
                mesh_ui_click(N_STR[lang][N_MY_NODE]) && mesh_ui_click(N_STR[lang][N_TELEMETRY]));
            mesh_ui_shot("telemetry-off", lang, wide);
            audit_all_layers("mesh-telemetry-off", OS_LANG_LABELS[lang]);
            lv_obj_t *master = mesh_telemetry_switch_for(N_STR[lang][N_TELEM_SHARE]);
            step("telemetry starts disabled", master && !lv_obj_has_state(master, LV_STATE_CHECKED));
            for (unsigned i = 0; i < 6; i++) {
                lv_obj_t *sw = mesh_telemetry_switch_for(N_STR[lang][labels[i]]);
                step("individual choices are disabled under the master switch",
                    sw && lv_obj_has_state(sw, LV_STATE_DISABLED));
            }
            step("master label responds to a real tap", mesh_ui_click(N_STR[lang][N_TELEM_SHARE]));
            mesh_config_load(&cfg);
            step("enabling persists five device fields and no current report",
                cfg.telemetry_enabled && cfg.telemetry_fields == 31 && cfg.telemetry_interval_s == 1800);
            lv_obj_t *dd = mesh_ui_dropdown(lv_screen_active());
            step("telemetry interval is enabled", dd && !lv_obj_has_state(dd, LV_STATE_DISABLED));
            if (dd) {
                lv_obj_scroll_to_view_recursive(dd, LV_ANIM_OFF);
                settle(30);
                lv_dropdown_open(dd);
                settle(30);
                mesh_ui_shot("telemetry-interval", lang, wide);
                audit_all_layers("mesh-telemetry-interval", OS_LANG_LABELS[lang]);
                lv_dropdown_close(dd);
                lv_dropdown_set_selected(dd, 7);
                lv_obj_send_event(dd, LV_EVENT_VALUE_CHANGED, NULL);
            }
            mesh_config_load(&cfg);
            step("24-hour interval saves without changing location or radio",
                cfg.telemetry_interval_s == 86400 && !cfg.position_enabled &&
                    !strcmp(cfg.preset, "LongFast"));
            if (lang == OS_LANG_EN && !wide) {
                step("save-failure fixture blocks only the temporary config file",
                    mkdir(MESH_CONFIG_PATH ".tmp", 0755) == 0);
                mesh_ui_click(N_STR[lang][N_TELEM_SHARE]);
                mesh_config_load(&cfg);
                step("failed save restores the switch and preserves the stored preference",
                    cfg.telemetry_enabled && lv_obj_has_state(master, LV_STATE_CHECKED) &&
                        find_by_text(lv_screen_active(), N_STR[lang][N_TELEM_SAVE_ERROR]));
                step("save-failure fixture is removed", remove(MESH_CONFIG_PATH ".tmp") == 0);
            }
            for (unsigned i = 0; i < 6; i++) {
                const uint8_t before = cfg.telemetry_fields;
                step("each field label toggles by touch", mesh_telemetry_tap(N_STR[lang][labels[i]]));
                mesh_config_load(&cfg);
                step("the field alone changes in persistent selection",
                    cfg.telemetry_fields == (before ^ (1u << i)));
            }
            step("only current remains selected", cfg.telemetry_fields == 32);
            mesh_ui_shot("telemetry-current", lang, wide);
            audit_all_layers("mesh-telemetry-current", OS_LANG_LABELS[lang]);
            mesh_telemetry_tap(N_STR[lang][N_TELEM_CURRENT]);
            step("empty selection explains why nothing sends",
                find_by_text(lv_screen_active(), N_STR[lang][N_TELEM_EMPTY_NOTE]) != NULL);
            mesh_telemetry_tap(N_STR[lang][N_TELEM_UPTIME]);
            os_ui_set_rotation_mode(wide ? 0 : 90);
            settle(50);
            mesh_config_load(&cfg);
            step("rotation preserves the persisted telemetry selection",
                cfg.telemetry_fields == 16 && cfg.telemetry_interval_s == 86400);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(50);
            mesh_ui_click(N_STR[lang][N_TELEM_SHARE]);
            mesh_config_load(&cfg);
            step("switching off retains interval and individual choices",
                !cfg.telemetry_enabled && cfg.telemetry_fields == 16 && cfg.telemetry_interval_s == 86400);
            os_view_pop();
            settle(30);
            step("My node summary reflects the saved master state",
                find_by_text(lv_screen_active(), N_STR[lang][N_TELEM_OFF]) != NULL);
            mesh_ui_click(N_STR[lang][N_TELEMETRY]);
            lv_obj_t *uptime = mesh_telemetry_switch_for(N_STR[lang][N_TELEM_UPTIME]);
            step("reopening restores the disabled selected uptime switch",
                uptime && lv_obj_has_state(uptime, LV_STATE_CHECKED) &&
                    lv_obj_has_state(uptime, LV_STATE_DISABLED));
            os_app_home();
            const uint32_t peer = 0x12345678;
            mesh_nodedb_heard(peer, (uint32_t)time(NULL), -75, 4, 0);
            mesh_nodedb_set_user(peer, "Telemetry peer", "TLM", 43);
            const mesh_device_metrics_t device = {.has_uptime = true, .uptime_seconds = 86400};
            const mesh_power_metrics_t power = {.has_current = true, .current_ma = 300};
            mesh_nodedb_set_metrics(peer, &device);
            mesh_nodedb_set_power(peer, &power);
            os_app_open("meshtastic");
            settle(50);
            step("peer telemetry is reachable from Nodes",
                mesh_ui_click(M_STR[lang][M_NODES]) && mesh_ui_click("Telemetry peer"));
            lv_obj_t *current = find_by_text(lv_screen_active(), N_STR[lang][N_POWER_CURRENT]);
            step("node detail displays received uptime and mA current",
                current && find_by_text(lv_screen_active(), N_STR[lang][N_TELEM_UPTIME]) &&
                    find_by_text(lv_screen_active(), "300 mA"));
            if (current) {
                lv_obj_scroll_to_view_recursive(lv_obj_get_parent(current), LV_ANIM_OFF);
            }
            mesh_ui_shot("telemetry-peer", lang, wide);
            audit_all_layers("mesh-telemetry-peer", OS_LANG_LABELS[lang]);
            os_app_home();
        }
    }
    os_i18n_set_lang(OS_LANG_EN);
}

#include "meshtastic_geofence_ui_tests.inc"

#include "meshtastic_air_ui_tests.inc"
#include "meshtastic_remote_ui_tests.inc"
#include "meshtastic_beacon_ui_tests.inc"
#include "meshtastic_position_ui_tests.inc"

#include "meshtastic_conformance_ui_tests.inc"
#include "meshtastic_discovery_ui_tests.inc"

static int run_mesh_ui_test(void)
{
    if (getenv("AETHER_MESH_UI_DISCOVERY_ONLY")) {
        for (int f = 0; f < 3000 && !os_app_count(); f++) {
            settle(1);
        }
        if (!os_app_count()) {
            return 1;
        }
        harness_unlock();
        run_mesh_discovery_ui_test();
        step("discovery screens have no missing glyphs", s_audit_bad == 0 && s_theme_bad == 0);
        printf("mesh discovery UI: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_MESH_UI_POSITION_ONLY")) {
        for (int f = 0; f < 3000 && !os_app_count(); f++) {
            settle(1);
        }
        if (!os_app_count()) {
            return 1;
        }
        harness_unlock();
        run_mesh_position_ui_test();
        step("position screens have no missing glyphs", s_audit_bad == 0 && s_theme_bad == 0);
        printf("mesh position UI: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_MESH_UI_BEACON_ONLY")) {
        for (int f = 0; f < 3000 && !os_app_count(); f++) {
            settle(1);
        }
        if (!os_app_count()) {
            return 1;
        }
        harness_unlock();
        run_mesh_beacon_ui_test();
        step("beacon screens have no missing glyphs", s_audit_bad == 0 && s_theme_bad == 0);
        printf("mesh beacon UI: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_MESH_UI_REMOTE_ONLY")) {
        for (int f = 0; f < 3000 && !os_app_count(); f++) {
            settle(1);
        }
        if (!os_app_count()) {
            return 1;
        }
        harness_unlock();
        run_mesh_remote_ui_test();
        step("remote screens have no missing glyphs", s_audit_bad == 0 && s_theme_bad == 0);
        printf("mesh remote UI: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_MESH_UI_AIR_ONLY")) {
        for (int f = 0; f < 3000 && !os_app_count(); f++) {
            settle(1);
        }
        if (!os_app_count()) {
            return 1;
        }
        harness_unlock();
        run_mesh_air_ui_test();
        step("air screens have no missing glyphs", s_audit_bad == 0 && s_theme_bad == 0);
        printf("mesh channel access UI: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_MESH_UI_GEOFENCE_ONLY")) {
        for (int f = 0; f < 3000 && !os_app_count(); f++) {
            settle(1);
        }
        if (!os_app_count()) {
            return 1;
        }
        harness_unlock();
        run_mesh_geofence_ui_test();
        step("geofence screens have no missing glyphs", s_audit_bad == 0 && s_theme_bad == 0);
        printf("mesh geofence UI: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_MESH_UI_TELEMETRY_ONLY")) {
        for (int f = 0; f < 3000 && !os_app_count(); ++f) {
            settle(1);
        }
        if (!os_app_count()) {
            return 1;
        }
        harness_unlock();
        run_mesh_telemetry_ui_test();
        step("telemetry screens have no missing glyphs", s_audit_bad == 0 && s_theme_bad == 0);
        printf("mesh telemetry UI: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_MESH_UI_CONFIG_ONLY") || getenv("AETHER_MESH_UI_KEYS_ONLY")) {
        for (int f = 0; f < 3000 && !os_app_count(); ++f) {
            settle(1);
        }
        if (!os_app_count()) {
            return 1;
        }
        harness_unlock();
        s_story_fail = 0;
        if (!getenv("AETHER_MESH_UI_KEYS_ONLY")) {
            run_mesh_config_test();
        }
        run_mesh_key_input_test();
        step("configuration screens have no missing glyphs", s_audit_bad == 0 && s_theme_bad == 0);
        printf("mesh configuration: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_MESH_UI_CONFORMANCE_ONLY")) {
        for (int f = 0; f < 3000 && !os_app_count(); ++f) {
            settle(1);
        }
        if (!os_app_count()) {
            return 1;
        }
        harness_unlock();
        s_story_fail = 0;
        run_mesh_conformance_ui_test();
        step("composer has no missing glyphs", s_audit_bad == 0 && s_theme_bad == 0);
        printf("mesh composer conformance: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_MESH_UI_THREAD_ONLY")) {
        for (int f = 0; f < 3000 && !os_app_count(); ++f) {
            settle(1);
        }
        if (!os_app_count()) {
            return 1;
        }
        harness_unlock();
        run_mesh_thread_test();
        step("thread views have no missing glyphs", s_audit_bad == 0 && s_theme_bad == 0);
        printf("mesh thread: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_MESH_UI_PREVIEWS_ONLY")) {
        return run_mesh_preview_test();
    }
    if (getenv("AETHER_MESH_UI_NOTIFY_ONLY")) {
        for (int f = 0; f < 3000 && !os_app_count(); ++f) {
            settle(1);
        }
        if (!os_app_count()) {
            return 1;
        }
        harness_unlock();
        run_mesh_notify_test();
        printf("mesh notifications: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_MESH_UI_PROFILES_ONLY")) {
        for (int f = 0; f < 3000 && !os_app_count(); ++f) {
            settle(1);
        }
        if (!os_app_count()) {
            return 1;
        }
        harness_unlock();
        run_mesh_profile_test();
        step("profile views have no missing glyphs", s_audit_bad == 0 && s_theme_bad == 0);
        printf("mesh radio profiles: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_MESH_UI_REMOVE_ONLY")) {
        for (int f = 0; f < 3000 && !os_app_count(); ++f) {
            settle(1);
        }
        if (!os_app_count()) {
            return 1;
        }
        harness_unlock();
        run_mesh_channel_remove_test();
        printf("mesh channel removal: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    for (int f = 0; f < 3000 && !os_app_count(); ++f) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    mesh_ui_seed();
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    for (int f = 0; f < 400 && !svc_mesh_running(); ++f) {
        settle(5);
    }
    const uint32_t peer = 0x55667788;
    mesh_nodedb_heard(peer, (uint32_t)time(NULL), -70, 5, 1);
    mesh_nodedb_set_user(peer, "Ana", "ANA", 0);
    uint8_t pub[32] = {9};
    mesh_nodedb_set_pkc(peer, pub);
    const mesh_conv_t conv = {.channel = 1};
    mesh_msgs_clear();
    mesh_msgs_add_rx(&conv, peer, 0x12345678, (uint32_t)time(NULL), 1, "Nos vemos en la cima");
    mesh_msgs_save();
    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        os_i18n_set_lang(lang);
        for (int wide = 0; wide < 2; wide++) {
            os_app_home();
            mesh_ui_seed();
            mesh_msgs_clear();
            mesh_msgs_add_rx(&conv, peer, 0x12345678, (uint32_t)time(NULL), 1, "Nos vemos en la cima");
            mesh_msgs_save();
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(50);
            os_app_open("meshtastic");
            settle(80);
            /* Four sections, all in reach without scrolling, in every
             * language: a segmented control upright, a rail sideways. */
            lv_obj_t *pins = mesh_ui_button(lv_screen_active(), M_STR[lang][M_PINS]);
            lv_obj_t *own = mesh_ui_button(lv_screen_active(), N_STR[lang][N_MY_NODE]);
            step("every section is visible without scrolling",
                pins && own && mesh_ui_inside(pins) && mesh_ui_inside(own));
            mesh_ui_shot("sections", lang, wide);
            step("nodes section opens", mesh_ui_click(M_STR[lang][M_NODES]));
            settle(30);
            lv_obj_t *fav = mesh_ui_button(lv_screen_active(), AETHER_SYM_STAR);
            step("the favourites filter sits on the toolbar", fav && mesh_ui_inside(fav));
            mesh_ui_shot("filters", lang, wide);
            audit_all_layers("meshtastic", OS_LANG_LABELS[lang]);
            os_app_home();
            if (getenv("AETHER_MESH_UI_CHANNELS_ONLY")) {
                goto channel_flows;
            }
            if (getenv("AETHER_MESH_UI_CHIPS_ONLY")) {
                continue;
            }
            os_notify_post_ref("meshtastic", OS_NOTE_INFO, "Montaña", "Message", "c1");
            os_notify_activate(0);
            settle(850);
            lv_obj_t *msg = find_by_text(lv_screen_active(), "Nos vemos en la cima");
            step("received message opens in its channel", msg != NULL);
            if (!msg) {
                continue;
            }
            lv_obj_scroll_to_view_recursive(msg, LV_ANIM_OFF);
            settle(20);
            lv_area_t a;
            lv_obj_get_coords(msg, &a);
            os_ui_sim_touch((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, true);
            settle(350);
            os_ui_sim_touch((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, false);
            settle(80);
            lv_obj_t *reply = mesh_ui_button(lv_layer_top(), M_STR[lang][M_REPLY]);
            step("options action uses readable text",
                reply && lv_obj_get_style_text_font(lv_obj_get_child(reply, -1), 0) == &aether_font_26 &&
                    mesh_ui_inside(reply));
            lv_obj_t *more = mesh_ui_button(lv_layer_top(), AETHER_SYM_ADD);
            step("quick reactions and the catalogue fit the sheet", more && mesh_ui_inside(more));
            mesh_ui_shot("options", lang, wide);
            audit_all_layers("mesh-options", "fixture");
            step("reaction action opens grid", mesh_ui_click(AETHER_SYM_ADD) && os_view_depth() == 3);
            mesh_ui_shot("reactions", lang, wide);
            unsigned seen = 0, last_first = 0;
            for (int page = 0; page < 40; page++) {
                unsigned count = 0;
                bool targets_fit = true;
                for (unsigned i = seen; i < aether_emoji_catalog_len; i++) {
                    lv_obj_t *b = mesh_ui_button(lv_screen_active(), aether_emoji_catalog[i]);
                    if (!b) {
                        break;
                    }
                    targets_fit &=
                        mesh_ui_inside(b) && lv_obj_get_width(b) == 96 && lv_obj_get_height(b) == 96;
                    count++;
                }
                step("emoji targets fit display and touch size", targets_fit && count > 0);
                if (!seen) {
                    step("grid matches portrait 4x5 and landscape 8x2", count == (wide ? 16 : 20));
                }
                if (!count) {
                    break;
                }
                last_first = seen;
                seen += count;
                if (seen >= aether_emoji_catalog_len) {
                    break;
                }
                if (!mesh_ui_click(LV_SYMBOL_RIGHT)) {
                    break;
                }
            }
            step("all font emoji are reachable, including added pages",
                seen >= 136 && seen == aether_emoji_catalog_len);
            mesh_ui_shot("reactions-last", lang, wide);
            os_ui_set_rotation_mode(wide ? 0 : 90);
            settle(60);
            step("rotation preserves the current range",
                mesh_ui_button(lv_screen_active(), aether_emoji_catalog[last_first]) != NULL);
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(60);
            if (lang == OS_LANG_EN) {
                mesh_config_t offline;
                mesh_config_load(&offline);
                offline.channels[1].enabled = false;
                mesh_config_save(&offline);
                svc_mesh_reconfigure();
                settle(800);
                step("failed reaction remains open",
                    mesh_ui_click("☺") && os_view_depth() == 3 &&
                        find_by_text(lv_screen_active(), M_STR[lang][M_TX_NOCHANNEL]));
                lv_obj_t *next = mesh_ui_button(lv_screen_active(), LV_SYMBOL_RIGHT);
                step("send error preserves pager bounds", next && mesh_ui_inside(next));
                mesh_ui_shot("reactions-error", lang, wide);
                offline.channels[1].enabled = true;
                mesh_config_reprepare(&offline);
                mesh_config_save(&offline);
                svc_mesh_reconfigure();
                settle(800);
                step("full catalogue face sends reaction", mesh_ui_click("☺") && os_view_depth() == 2);
                bool referenced = false;
                for (int i = 0; i < mesh_msgs_count(); i++) {
                    const mesh_hist_t *m = mesh_msgs_at(i);
                    referenced |= m->reaction && m->reply_id == 0x12345678 &&
                                  mesh_conv_same(&m->conv, &conv) && !strcmp(m->text, "☺");
                }
                step("reaction preserves Unicode, channel and message reference", referenced);
            } else {
                os_view_pop();
            }
            settle(20);
        channel_flows:
            os_app_home();
            os_app_open("meshtastic");
            settle(60);
            mesh_ui_shot("channels", lang, wide);
            audit_all_layers("mesh-channels", "fixture");
            step("channel title is tappable", mesh_ui_click("Montaña") && mesh_ui_click("Montaña"));
            step("remove opens confirmation", mesh_ui_click(M_STR[lang][M_CH_REMOVE]));
            mesh_ui_shot("remove", lang, wide);
            audit_all_layers("mesh-remove", "fixture");
            step("cancel keeps channel", mesh_ui_click(M_STR[lang][M_WP_CANCEL]));
            mesh_config_t cfg;
            mesh_config_load(&cfg);
            step("cancel retains key and history", cfg.channels[1].enabled &&
                                                       cfg.channels[1].psk[0] == 0x42 &&
                                                       mesh_msgs_find(&conv, 0x12345678));
            const mesh_conv_t primary = {.channel = 0};
            const mesh_conv_t direct = {.dm = true, .node = peer};
            mesh_msgs_add_rx(&primary, peer, 0x101, (uint32_t)time(NULL), 1, "Primary survives");
            mesh_msgs_add_rx(&direct, peer, 0x102, (uint32_t)time(NULL), 1, "Direct survives");
            os_notify_post_ref("meshtastic", OS_NOTE_INFO, "Montaña", "Delete this notice", "c1");
            mesh_ui_click(M_STR[lang][M_CH_REMOVE]);
            char remove[128];
            snprintf(remove, sizeof remove, M_STR[lang][M_CH_REMOVE_NAMED], "Montaña");
            step("named remove confirms", mesh_ui_click(remove));
            mesh_config_load(&cfg);
            step("removal preserves primary and deletes history",
                !cfg.channels[1].enabled && cfg.channels[0].enabled && !mesh_msgs_find(&conv, 0x12345678));
            step("saved history removes only the selected channel", mesh_saved_removal());
            step("other conversations survive deletion",
                mesh_msgs_find(&primary, 0x101) && mesh_msgs_find(&direct, 0x102));
            bool stale_notice = false;
            os_note_view_t note;
            for (int i = 0; os_notify_at(i, &note); i++) {
                stale_notice |= !strcmp(note.app_id, "meshtastic") && !strcmp(note.ref, "c1");
            }
            step("deleted channel notices disappear", !stale_notice);
            step("deleted channel banner closes", !find_by_text(lv_layer_top(), "Delete this notice"));
            os_app_home();
            os_app_open("meshtastic");
            settle(100);
            step("deleted channel chat disappears",
                !find_by_text(lv_screen_active(), "Montaña") &&
                    !find_by_text(lv_screen_active(), "Ana: Nos vemos en la cima"));
            mesh_ui_shot("removed-chat", lang, wide);
            os_app_home();
            os_app_open("meshtastic");
            settle(60);
            step("add channel opens in the app", mesh_ui_click(N_STR[lang][N_ADD]));
            step("create opens editor", mesh_ui_click(N_STR[lang][N_CHAN_CREATE]));
            mesh_ui_shot("create", lang, wide);
            audit_all_layers("mesh-create", "fixture");
            lv_obj_t *name = mesh_config_field(N_STR[lang][N_CHAN_NAME]);
            if (name) {
                lv_textarea_set_text(name, "Local");
            }
            mesh_ui_click(N_STR[lang][N_CHAN_DEFAULT]);
            mesh_ui_click(N_STR[lang][N_CHAN_GENERATE]);
            step("new channel saves", name && mesh_ui_click(N_STR[lang][N_CHAN_SAVE]));
            mesh_config_load(&cfg);
            step("new private channel gets a key", cfg.channels[1].enabled &&
                                                       !strcmp(cfg.channels[1].name, "Local") &&
                                                       cfg.channels[1].psk_len == 32);
            /* Free the fixture slot for the independent invitation vector. */
            step("new channel information opens", mesh_ui_click("Local") && mesh_ui_click("Local"));
            step("new channel offers removal", mesh_ui_click(M_STR[lang][M_CH_REMOVE]));
            snprintf(remove, sizeof remove, M_STR[lang][M_CH_REMOVE_NAMED], "Local");
            step("new channel removal confirms", mesh_ui_click(remove));
            mesh_config_load(&cfg);
            step("new channel frees its slot", !cfg.channels[1].enabled);
            step("add channel reopens", mesh_ui_click(N_STR[lang][N_ADD]));
            step("join opens entry", mesh_ui_click(N_STR[lang][N_CHAN_LINK]));
            mesh_ui_click(N_STR[lang][N_CHAN_LINK]);
            os_view_pop();
            settle(40);
            step("back from link entry closes its keyboard", mesh_ui_keyboard(lv_layer_top()) == NULL);
            step("join entry reopens after cancellation", mesh_ui_click(N_STR[lang][N_CHAN_LINK]));
            mesh_ui_shot("join", lang, wide);
            audit_all_layers("mesh-join", "fixture");
            lv_obj_t *preview = mesh_ui_button(lv_screen_active(), N_STR[lang][N_CHAN_PREVIEW]);
            step("preview action fits display", preview && mesh_ui_inside(preview));
            if (lang == OS_LANG_EN && !wide) {
                mesh_ui_click(N_STR[lang][N_CHAN_LINK]);
                lv_obj_t *field = mesh_ui_textarea(lv_screen_active());
                if (field) {
                    lv_textarea_set_text(field, "");
                }
                step("keyboard opens emoji page", mesh_ui_key(AETHER_EMOJI_KEY));
                step("keyboard reaches sequence page",
                    mesh_ui_key(LV_SYMBOL_RIGHT) && mesh_ui_key(LV_SYMBOL_RIGHT));
                step("keyboard types whole flag",
                    mesh_ui_key("🇪🇸") && field && !strcmp(lv_textarea_get_text(field), "🇪🇸"));
                step("keyboard deletes flag as one glyph",
                    mesh_ui_key(LV_SYMBOL_BACKSPACE) && !lv_textarea_get_text(field)[0]);
                step("keyboard reaches automatically added fourth page", mesh_ui_key(LV_SYMBOL_RIGHT));
                step("keyboard types selector face instead of reopening picker",
                    mesh_ui_key("☺") && !strcmp(lv_textarea_get_text(field), "☺"));
                os_input_hide();
            }
            os_clipboard_set("https://meshtastic.org/e/#ChgSEEFCQ0RFRkdISUpLTE1OT1AaBFJ1dGE?add=true");
            step("paste link action", mesh_ui_click(N_STR[lang][N_CHAN_PASTE]));
            step("preview opens invitation", mesh_ui_click(N_STR[lang][N_CHAN_PREVIEW]));
            mesh_ui_shot("preview-add", lang, wide);
            audit_all_layers("mesh-preview", "fixture");
            step("join invitation applies", mesh_ui_click(T_STR[lang][T_MESH_JOIN]));
            mesh_config_load(&cfg);
            step("literal invitation adds Ruta with exact key",
                cfg.channels[1].enabled && !strcmp(cfg.channels[1].name, "Ruta") &&
                    cfg.channels[1].psk_len == 16 && cfg.channels[1].psk[0] == 0x41 &&
                    cfg.channels[1].psk[15] == 0x50);
            os_codeinfo_show("https://meshtastic.org/e/#CgMSAQESBggBQANIAQ");
            settle(60);
            mesh_ui_shot("preview-replace", lang, wide);
            step("replacement is explicit",
                mesh_ui_button(lv_screen_active(), T_STR[lang][T_MESH_REPLACE_ACTION]) != NULL);
            os_view_pop();
            os_codeinfo_show(
                "https://meshtastic.org/e/"
                "#CgsSAQEaBkNhbmFsMQoLEgEBGgZDYW5hbDIKCxIBARoGQ2FuYWwzCgsSAQEaBkNhbmFsNAoLEgEBGgZDYW5hbDUKCxI"
                "BARoGQ2FuYWw2CgsSAQEaBkNhbmFsNwoLEgEBGgZDYW5hbDgSBggBEAA4Aw");
            settle(60);
            step("eight-channel preview swipes to the last channel", mesh_ui_swipe_to_card("Canal8"));
            mesh_ui_shot("preview-eight-scrolled", lang, wide);
            os_view_pop();
            os_codeinfo_show("https://meshtastic.org/e/#CgMSAQESBggBQANIAQ");
            settle(60);
            if (lang == OS_LANG_EN && !wide) {
                step("explicit replacement applies", mesh_ui_click(T_STR[lang][T_MESH_REPLACE_ACTION]));
                mesh_config_load(&cfg);
                step("replacement has public primary and removes secondary",
                    cfg.channels[0].enabled && cfg.channels[0].psk_len == 1 && cfg.channels[0].psk[0] == 1 &&
                        !cfg.channels[1].enabled);
                for (int slot = 1; slot < MESH_CHANNEL_SLOTS; slot++) {
                    cfg.channels[slot].enabled = true;
                    snprintf(cfg.channels[slot].name, sizeof cfg.channels[slot].name, "Slot%d", slot);
                    cfg.channels[slot].psk_len = 1;
                    cfg.channels[slot].psk[0] = 1;
                }
                mesh_config_reprepare(&cfg);
                mesh_config_save(&cfg);
                os_codeinfo_show("https://meshtastic.org/e/#ChgSEEFCQ0RFRkdISUpLTE1OT1AaBFJ1dGE?add=true");
                settle(40);
                lv_obj_t *join = mesh_ui_button(lv_screen_active(), T_STR[lang][T_MESH_JOIN]);
                step("full channel list prevents invitation import", join && !lv_obj_is_clickable(join));
                mesh_config_t unchanged;
                mesh_config_load(&unchanged);
                bool intact = true;
                for (int slot = 0; slot < MESH_CHANNEL_SLOTS; slot++) {
                    intact &= unchanged.channels[slot].enabled == cfg.channels[slot].enabled &&
                              !strcmp(unchanged.channels[slot].name, cfg.channels[slot].name) &&
                              unchanged.channels[slot].psk_len == cfg.channels[slot].psk_len &&
                              !memcmp(unchanged.channels[slot].psk, cfg.channels[slot].psk,
                                  cfg.channels[slot].psk_len);
                }
                step("blocked import leaves all saved channels intact", intact);
                os_view_pop();
                cfg.channels[MESH_CHANNEL_SLOTS - 1].enabled = false;
                mesh_config_save(&cfg);
                os_codeinfo_show(
                    "https://meshtastic.org/e/"
                    "#ChgSEEFCQ0RFRkdISUpLTE1OT1AaBFJ1dGEKGRIQQUJDREVGR0hJSktMTU5PUBoFUnV0YTI?add=true");
                settle(40);
                join = mesh_ui_button(lv_screen_active(), T_STR[lang][T_MESH_JOIN]);
                step("two channels with one free slot reject partial import",
                    join && !lv_obj_is_clickable(join));
                mesh_config_load(&unchanged);
                step("partial invitation never occupies the last slot",
                    !unchanged.channels[MESH_CHANNEL_SLOTS - 1].enabled &&
                        !strcmp(unchanged.channels[1].name, "Slot1"));
                os_view_pop();
            } else {
                os_view_pop();
            }
        }
    }
    if (getenv("AETHER_MESH_UI_CHANNELS_ONLY")) {
        printf("mesh channel flows: %s\n", s_story_fail ? "FAILED" : "all checks passed");
        return s_story_fail ? 1 : 0;
    }
    run_mesh_channel_remove_test();
    run_mesh_profile_test();
    run_mesh_notify_test();
    run_mesh_thread_test();
    step("new views have no missing glyphs", s_audit_bad == 0 && s_theme_bad == 0);
    printf("mesh UI: %s\n", s_story_fail ? "FAILED" : "all checks passed");
    return s_story_fail ? 1 : 0;
}
