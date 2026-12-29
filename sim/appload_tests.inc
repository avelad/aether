/* --test-appload: os_appload with real apps on the card.
 *
 * 2048 is the published game, built from apps/2048: it is played with
 * synthetic swipes, which must move the tiles without opening the shade, and
 * its game must come back from the card when it is opened again. wM-Bus
 * lists the simulated meters on the LR2021 and lets the chip go on close.
 *
 * test/host/run_appload_ui.py builds test/apps/probe as host shared objects
 * into a scratch card -- probe (leaks one of everything it can), missing
 * (imports a name outside the API), newer (asks for API 2.9), older (built
 * for API 1.9, an older major), crasher -- and,
 * for the safe-mode pass, leaves the "opening" mark for crasher with
 * AETHER_SIM_RESET_REASON=panic, as a crash while opening it would. The
 * expectations are what the screen says and what is left over, not what the
 * loader reports about itself. */

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <dlfcn.h>
#include <sys/stat.h>

#include "aether/app.h"
#include "os_appdata.h"
#include "os_map.h"

/* The API this system offers, as the refusals print it. */
#define APPLOAD_STR2(x) #x
#define APPLOAD_STR(x) APPLOAD_STR2(x)
#define APPLOAD_API APPLOAD_STR(AETHER_API_MAJOR) "." APPLOAD_STR(AETHER_API_MINOR)

/* Timers whose callback is an app's code: Home's own timers come and go, so a
 * plain count says nothing. appload_sim.c loads each app from /tmp/aether-app-*. */
static unsigned appload_app_timers(void)
{
    unsigned n = 0;
    for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) {
        Dl_info info;
        if (dladdr((const void *)(uintptr_t)t->timer_cb, &info) && info.dli_fname &&
            strstr(info.dli_fname, "/aether-app-")) {
            n++;
        }
    }
    return n;
}

static void appload_shot(const char *name)
{
    const char *directory = getenv("AETHER_APPLOAD_SHOTS");
    if (directory) {
        char path[384];
        snprintf(path, sizeof(path), "%s/%s.bmp", directory, name);
        step("write appload screenshot", os_ui_sim_screenshot(path));
    }
}

/* --- 2048 ------------------------------------------------------------------ */

/* The board: the tiles' parent, found from a tile's number. A new game
 * starts with two tiles, each a 2 or a 4. */
static lv_obj_t *game_board(void)
{
    static const char *const START[] = {"2", "4", "8", "16", "32", "64", "128"};
    for (size_t i = 0; i < sizeof START / sizeof *START; i++) {
        lv_obj_t *l = sg_find(lv_screen_active(), START[i]);
        if (l && lv_obj_get_parent(l) && lv_obj_get_child_count(lv_obj_get_parent(lv_obj_get_parent(l))) >= 16) {
            return lv_obj_get_parent(lv_obj_get_parent(l));
        }
    }
    return NULL;
}

/* The sixteen numbers, row by row, "." for an empty cell. */
static void game_cells(char *out, size_t cap)
{
    out[0] = '\0';
    lv_obj_t *b = game_board();
    for (uint32_t i = 0; b && i < 16; i++) {
        lv_obj_t *label = lv_obj_get_child(lv_obj_get_child(b, (int32_t)i), 0);
        const char *t = label ? lv_label_get_text(label) : "";
        const size_t n = strlen(out);
        snprintf(out + n, cap - n, "%s,", t[0] ? t : ".");
    }
}

/* A finger dragged across the middle of the board, at a swipe's speed. */
static void game_swipe(lv_dir_t dir)
{
    lv_obj_t *b = game_board();
    if (!b) {
        return;
    }
    lv_area_t a;
    lv_obj_get_coords(b, &a);
    const int cx = (a.x1 + a.x2) / 2;
    const int cy = (a.y1 + a.y2) / 2;
    const int r = (a.x2 - a.x1) / 3;
    const int dx = dir == LV_DIR_LEFT ? -r : dir == LV_DIR_RIGHT ? r : 0;
    const int dy = dir == LV_DIR_TOP ? -r : dir == LV_DIR_BOTTOM ? r : 0;
    os_ui_sim_touch(cx - dx, cy - dy, true);
    settle(4);
    for (int s = 1; s <= 8; s++) {
        os_ui_sim_touch(cx - dx + 2 * dx * s / 8, cy - dy + 2 * dy * s / 8, true);
        settle(1);
    }
    os_ui_sim_touch(cx + dx, cy + dy, false);
    settle(20);
}

/* Inside the display, not clipped below the fold. */
static bool appload_visible(const char *text)
{
    lv_obj_t *o = sg_find(lv_screen_active(), text);
    if (!o) {
        return false;
    }
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    return a.y2 <= lv_display_get_vertical_resolution(NULL) && a.x2 <= lv_display_get_horizontal_resolution(NULL);
}

static void appload_2048(uint32_t top)
{
    remove("/sdcard/appdata/2048/game");
    os_app_open("2048");
    settle(60);
    step("2048 opens", !strcmp(os_app_current(), "2048"));
    step("2048 draws a board with two tiles", game_board() != NULL);
    step("2048: score, best and hint", sg_find(lv_screen_active(), "Score") && sg_find(lv_screen_active(), "Best") &&
                                           sg_find(lv_screen_active(), "Swipe on the board to move the tiles"));
    step("2048: New game and Undo on screen", appload_visible("New game") && appload_visible("Undo"));
    appload_shot("2048");

    /* A swipe down on the board is the game's, not the shade's. */
    char before[128];
    char after[128];
    bool moved = false;
    bool shade = false;
    static const lv_dir_t DIRS[] = {LV_DIR_BOTTOM, LV_DIR_LEFT, LV_DIR_TOP, LV_DIR_RIGHT};
    for (int round = 0; round < 3; round++) {
        for (size_t i = 0; i < sizeof DIRS / sizeof *DIRS; i++) {
            game_cells(before, sizeof before);
            game_swipe(DIRS[i]);
            game_cells(after, sizeof after);
            moved = moved || strcmp(before, after) != 0;
            shade = shade || lv_obj_get_child_count(lv_layer_top()) != top;
        }
    }
    step("2048: swipes move the tiles", moved);
    step("2048: no swipe opened the shade", !shade);
    appload_shot("2048-played");

    /* Undo puts back the board before the last move. */
    bool undone = false;
    for (size_t i = 0; i < sizeof DIRS / sizeof *DIRS && !undone; i++) {
        game_cells(before, sizeof before);
        game_swipe(DIRS[i]);
        game_cells(after, sizeof after);
        if (strcmp(before, after) != 0) {
            sg_click("Undo");
            settle(20);
            game_cells(after, sizeof after);
            undone = !strcmp(before, after);
            break;
        }
    }
    step("2048: Undo restores the last board", undone);

    /* Leaving keeps the game on the card, and opening resumes it. */
    game_cells(before, sizeof before);
    os_radio_set(OS_RADIO_WIFI, true);
    os_radio_pause(OS_RADIO_WIFI);
    os_app_home();
    settle(60);
    step("a radio the app borrowed is back when it closes", os_radio_on(OS_RADIO_WIFI));
    struct stat st;
    step("2048: the game is saved on the card", stat("/sdcard/appdata/2048/game", &st) == 0 && st.st_size == 26);
    os_app_open("2048");
    settle(60);
    game_cells(after, sizeof after);
    step("2048: the game resumes where it was left", !strcmp(before, after));
    os_i18n_set_lang(OS_LANG_ES);
    os_app_home();
    settle(30);
    os_app_open("2048");
    settle(60);
    step("2048: Spanish strings", sg_find(lv_screen_active(), "Nueva partida") != NULL);
    appload_shot("2048-es");
    os_i18n_set_lang(OS_LANG_EN);
    os_app_home();
    settle(60);
}

/* --- the Store's uninstall, with and without the app's data ------------------ */

static void appload_tap(lv_obj_t *o)
{
    while (o && !lv_obj_is_clickable(o)) {
        o = lv_obj_get_parent(o);
    }
    if (o) {
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 30);
    }
}

/* The Uninstall pill on the Installed row whose name is `name`. */
static lv_obj_t *store_uninstall_of(const char *name)
{
    lv_obj_t *label = sg_find(lv_screen_active(), name);
    for (lv_obj_t *row = label; row; row = lv_obj_get_parent(row)) {
        lv_obj_t *u = sg_find(row, "Uninstall");
        if (u) {
            lv_obj_scroll_to_view_recursive(u, LV_ANIM_OFF);
            settle(10);
            return u;
        }
    }
    return NULL;
}

/* A checkbox draws its own text, so it is found by class and text. */
static lv_obj_t *appload_checkbox(lv_obj_t *o, const char *text)
{
    if (lv_obj_check_type(o, &lv_checkbox_class) && !strcmp(lv_checkbox_get_text(o), text)) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *found = appload_checkbox(lv_obj_get_child(o, (int32_t)i), text);
        if (found) {
            return found;
        }
    }
    return NULL;
}

static void appload_store(void)
{
    struct stat st;
    os_app_open("signed"); /* writes its data file again */
    settle(60);
    os_app_home();
    settle(60);
    mkdir("/sdcard/appdata/stranger", 0777);
    FILE *f = fopen("/sdcard/appdata/stranger/keep", "w");
    if (f) {
        fputs("x", f);
        fclose(f);
    }

    os_app_open("store");
    /* The catalogue's answer rebuilds the screen; tap once it has come. */
    for (int i = 0; i < 600 && sg_contains(lv_screen_active(), "Loading"); i++) {
        settle(1);
    }
    settle(30);
    char tab[32];
    lv_obj_t *t = sg_contains(lv_screen_active(), "Installed (");
    snprintf(tab, sizeof tab, "%s", t ? lv_label_get_text(t) : "Installed");
    sg_click(tab);
    settle(30);

    appload_tap(store_uninstall_of("Tampered"));
    step("store: no data, no delete-data box", sg_find(lv_layer_top(), "Uninstall Tampered?") &&
                                                  !appload_checkbox(lv_layer_top(), "Also delete its saved data"));
    sg_click("Cancel");
    settle(30);

    appload_tap(store_uninstall_of("Signed"));
    lv_obj_t *box = appload_checkbox(lv_layer_top(), "Also delete its saved data");
    step("store: an app with data offers to delete it", box != NULL);
    appload_shot("store-uninstall");
    appload_tap(box);
    step("store: ticking the box checks it", box && lv_obj_has_state(box, LV_STATE_CHECKED));
    sg_click("Uninstall");
    settle(60);
    step("store: uninstalled", !os_appload_installed("signed", NULL, 0));
    step("store: and its data deleted", stat("/sdcard/appdata/signed", &st) != 0);

    appload_tap(store_uninstall_of("Stranger"));
    box = appload_checkbox(lv_layer_top(), "Also delete its saved data");
    step("store: the box starts unticked", box && !lv_obj_has_state(box, LV_STATE_CHECKED));
    sg_click("Uninstall");
    settle(60);
    step("store: unticked keeps the data", !os_appload_installed("stranger", NULL, 0) &&
                                              stat("/sdcard/appdata/stranger/keep", &st) == 0);

    /* A development directory goes with everything in it, a file copied in
     * beside the app's own included. */
    f = fopen("/sdcard/apps/older/notes.txt", "w");
    if (f) {
        fputs("x", f);
        fclose(f);
    }
    lv_obj_t *dev = store_uninstall_of("Older");
    step("store: a development folder can be uninstalled", dev != NULL);
    appload_tap(dev);
    step("store: it says its folder goes", sg_contains(lv_layer_top(), "Its folder and every file in it") != NULL);
    appload_shot("store-uninstall-dev");
    sg_click("Uninstall");
    settle(60);
    step("store: the development folder is gone", !os_appload_installed("older", NULL, 0) &&
                                                     stat("/sdcard/apps/older", &st) != 0);
    os_app_home();
    settle(60);
}

/* Walkie's settings, left in NVS by a Walkie that kept them there
 * (run_appload_ui.py), move to its data file the first time it opens. The
 * expected file is the format in WALKIE.md §9 written out by hand: version 1,
 * channel 5, code 12, squelch 4, power 1, time-out 180 (two bytes), roger,
 * latch and notice on, a spare byte. */
static void appload_walkie(void)
{
    static const uint8_t WANT[11] = {1, 5, 12, 4, 1, 180, 0, 1, 1, 1, 0};
    os_app_open("walkie");
    settle(60);
    os_app_home();
    settle(60);
    uint8_t got[16] = {0};
    FILE *f = fopen("/sdcard/appdata/walkie/settings", "rb");
    const size_t n = f ? fread(got, 1, sizeof got, f) : 0;
    if (f) {
        fclose(f);
    }
    step("walkie: NVS settings moved to the card, byte for byte", n == sizeof WANT && !memcmp(got, WANT, n));
    nvs_handle_t h;
    int32_t v = 0;
    bool left = false;
    if (nvs_open("walkie", NVS_READONLY, &h) == ESP_OK) {
        left = nvs_get_i32(h, "ch", &v) == ESP_OK;
        nvs_close(h);
    }
    step("walkie: and erased from NVS", !left);
}

/* wM-Bus, built from apps/wmbus, on the LR2021 this run simulates: it lists
 * radio_sim.c's meters as they are heard, opens one, and lets the radio go
 * when it closes. */
static bool wmbus_shows(const char *text, int frames)
{
    for (int f = 0; f < frames; f++) {
        if (sg_contains(lv_screen_active(), text)) {
            return true;
        }
        settle(1);
    }
    return false;
}

/* The list's rows, first to last: each one's number and signal, read off its
 * labels ("41711422 · T1 · ..." and "-78 dBm"). */
static int wmbus_rows(lv_obj_t *o, unsigned long *numbers, int *signals, int n, int cap)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        n = wmbus_rows(lv_obj_get_child(o, (int32_t)i), numbers, signals, n, cap);
    }
    if (!lv_obj_check_type(o, &lv_label_class)) {
        return n;
    }
    const char *t = lv_label_get_text(o);
    char *end;
    if (strspn(t, "0123456789ABCDEF") == 8 && t[8] == ' ' && n < cap) {
        numbers[n] = strtoul(t, NULL, 16);
        signals[n++] = 0;
    } else if (t[0] == '-' && strtol(t, &end, 10) < 0 && !strcmp(end, " dBm") && n > 0) {
        signals[n - 1] = (int)strtol(t, NULL, 10);
    }
    return n;
}

/* Presses the sheet's chip whose text starts with `kind`, before its count. */
static bool wmbus_chip(const char *kind)
{
    char text[64];
    snprintf(text, sizeof text, "%s · ", kind);
    lv_obj_t *l = sg_contains(lv_layer_top(), text);
    if (l) {
        snprintf(text, sizeof text, "%s", lv_label_get_text(l));
    }
    const bool ok = l && sg_click(text);
    settle(30);
    return ok;
}

static lv_obj_t *wmbus_list(void)
{
    lv_obj_t *o = sg_contains(lv_screen_active(), " · T1 · ");
    if (!o) {
        o = sg_contains(lv_screen_active(), " · C1 · ");
    }
    while (o && !(lv_obj_is_scrollable(o) && lv_obj_get_scroll_dir(o) == LV_DIR_VER)) {
        o = lv_obj_get_parent(o);
    }
    return o;
}

static void appload_wmbus_filter(void)
{
    unsigned long num[32];
    int sig[32];
    const int all = wmbus_rows(lv_screen_active(), num, sig, 0, 32);
    step("wmbus: every meter has a row", all >= 9);

    step("wmbus: the filter opens", sg_click("Filter") && sg_contains(lv_layer_top(), "What it measures"));
    settle(30);
    appload_shot("wmbus-filter");
    step("wmbus: only heat", wmbus_chip("Heat") && sg_click("Close"));
    settle(60);
    const int heat = wmbus_rows(lv_screen_active(), num, sig, 0, 32);
    char count[32];
    snprintf(count, sizeof count, " %d of %d meters", heat, all);
    step("wmbus: the others are gone, and counted", !os_modal_is_open() && heat >= 2 && heat < all &&
        !sg_contains(lv_screen_active(), "Water ·") && !sg_contains(lv_screen_active(), "allocator") &&
        sg_contains(lv_screen_active(), "Heat · Techem Compact V") && wmbus_shows(count, 120));
    appload_shot("wmbus-heat");
    step("wmbus: a filtered row opens its meter", sg_click("Heat · Techem Compact V") && wmbus_shows("155917 kWh", 120));
    os_view_pop();
    settle(60);
    step("wmbus: heat and encrypted", sg_click("Heat") && wmbus_chip("Encrypted") && sg_click("Close"));
    settle(60);
    step("wmbus: none passes, and it says so", wmbus_shows("No meter passes the filter", 120));
    appload_shot("wmbus-none");
    step("wmbus: back to all", sg_click("Clear filters"));
    settle(60);
    step("wmbus: all are there", wmbus_rows(lv_screen_active(), num, sig, 0, 32) == all);

    step("wmbus: by number", sg_click("Sort") && (appload_shot("wmbus-sort"), sg_click("Number")));
    settle(60);
    int n = wmbus_rows(lv_screen_active(), num, sig, 0, 32);
    bool ok = n == all && !os_modal_is_open();
    for (int i = 1; i < n; i++) {
        ok = ok && num[i - 1] <= num[i];
    }
    step("wmbus: the numbers go up", ok);
    step("wmbus: the row in its new place opens its meter",
        sg_click("Water · Sappel Izar") && wmbus_shows("3.488 m³", 120));
    os_view_pop();
    settle(60);
    step("wmbus: by signal", sg_click("Number") && sg_click("Signal"));
    settle(30);
    n = wmbus_rows(lv_screen_active(), num, sig, 0, 32);
    ok = n == all;
    for (int i = 1; i < n; i++) {
        ok = ok && sig[i - 1] >= sig[i] && sig[i] < 0;
    }
    step("wmbus: the strongest is first", ok);
    appload_shot("wmbus-signal");
    lv_obj_t *list = wmbus_list();
    if (list) {
        lv_obj_scroll_to_y(list, 150, LV_ANIM_OFF);
        settle(700); /* past a second order */
    }
    step("wmbus: put in order again, the list stays where it was",
        list && list == wmbus_list() && lv_obj_get_scroll_y(list) == 150);

    os_app_home();
    settle(60);
    os_app_open("wmbus");
    step("wmbus: opened again, the order is kept and the filter is off",
        wmbus_shows("Signal", 3000) && sg_find(lv_screen_active(), "Filter"));
    step("wmbus: and back as they came", sg_click("Signal") && sg_click("First heard") && wmbus_shows("Sort", 120));
}

static void appload_wmbus(void)
{
    os_app_open("wmbus");
    settle(60);
    step("wmbus opens", !strcmp(os_app_current(), "wmbus"));
    step("wmbus: the LR2021 listens and holds the chip",
        wmbus_shows("LR2021 C1", 300) && os_chip_foreground(OS_CHIP_LORA) &&
            !strcmp(os_chip_foreground(OS_CHIP_LORA), "wmbus"));
    step("wmbus: the made-up water meter is listed, readable",
        wmbus_shows("Water · Kamstrup", 3000) && sg_contains(lv_screen_active(), "Readable"));
    step("wmbus: the Compact V is listed", wmbus_shows("Heat · Techem Compact V", 3000));
    appload_shot("wmbus");
    step("wmbus: a meter opens", sg_click("Heat · Techem Compact V") && wmbus_shows("This period", 120));
    step("wmbus: its readings, as wmbusmeters reads them",
        sg_contains(lv_screen_active(), "205") && sg_contains(lv_screen_active(), "155712 kWh") &&
            sg_contains(lv_screen_active(), "155917 kWh"));
    appload_shot("wmbus-meter");
    os_view_pop();
    settle(30);
    step("wmbus: the FHKV data III is listed", wmbus_shows("Heat cost allocator · Techem FHKV data III", 30000));
    step("wmbus: its units, dates and temperatures", sg_click("Heat cost allocator · Techem FHKV data III") &&
        wmbus_shows("2019-12-31", 120) && sg_contains(lv_screen_active(), "1026") &&
        sg_contains(lv_screen_active(), "22.44 °C"));
    appload_shot("wmbus-hca");
    os_view_pop();
    settle(30);
    step("wmbus: the Izar is listed", wmbus_shows("Water · Sappel Izar", 30000));
    step("wmbus: its reading and its alarms", sg_click("Water · Sappel Izar") && wmbus_shows("3.488 m³", 120) &&
        sg_contains(lv_screen_active(), "2019-09-30") && sg_contains(lv_screen_active(), "METER_BLOCKED"));
    appload_shot("wmbus-izar");
    os_view_pop();
    settle(30);
    step("wmbus: the E-ITN 40 is listed", wmbus_shows("Heat cost allocator · Apator E-ITN 40", 30000));
    step("wmbus: its months and temperatures", sg_click("Heat cost allocator · Apator E-ITN 40") &&
        wmbus_shows("22.69 °C", 120) && sg_contains(lv_screen_active(), "303") &&
        sg_contains(lv_screen_active(), "15 months ago"));
    appload_shot("wmbus-eitn40");
    os_view_pop();
    settle(30);
    step("wmbus: the FHKV data IV is listed", wmbus_shows("Heat cost allocator · Techem FHKV data IV", 30000));
    step("wmbus: its months under their dates", sg_click("Heat cost allocator · Techem FHKV data IV") &&
        wmbus_shows("Units · in the period · 2019-11-30", 120) && sg_contains(lv_screen_active(), "Units · 2020-12-31"));
    appload_shot("wmbus-fhkv4");
    os_view_pop();
    settle(30);
    step("wmbus: the EM24 is listed", wmbus_shows("Electricity · Kamstrup EM24", 30000));
    step("wmbus: its reactive energy and flags", sg_click("Electricity · Kamstrup EM24") &&
        wmbus_shows("Reactive energy · exported", 30000) && sg_contains(lv_screen_active(), "229 kWh") &&
        sg_contains(lv_screen_active(), "V_2_OVERFLOW"));
    appload_shot("wmbus-em24");
    os_view_pop();
    settle(30);
    step("wmbus: a compact frame reads once its full one came", wmbus_shows("Heat · Kamstrup", 30000) &&
        sg_click("Heat · Kamstrup") && wmbus_shows("3387.09 m³", 30000));
    appload_shot("wmbus-compact");
    os_view_pop();
    settle(30);
    step("wmbus: and without it says what it waits for", wmbus_shows("Cooling · Kamstrup", 30000) &&
        sg_click("Cooling · Kamstrup") &&
        wmbus_shows("Waiting for a full frame", 30000));
    appload_shot("wmbus-compact-waits");
    os_view_pop();
    settle(60);
    appload_wmbus_filter();
    os_app_home();
    settle(60);
    step("wmbus: the chip is let go", !os_chip_foreground(OS_CHIP_LORA) ||
                                          strcmp(os_chip_foreground(OS_CHIP_LORA), "wmbus") != 0);
    step("wmbus: no timer of its own left", appload_app_timers() == 0);
}
/* LoRaWAN, built from apps/lorawan, on the LR2021 and radio_sim.c's frames:
 * the networks' replies first, then the devices, which it is told to listen
 * to. */
static void appload_lorawan_devices(void)
{
    step("lorawan: what to listen to", sg_click("Replies " LV_SYMBOL_DOWN) &&
        sg_contains(lv_layer_top(), "869.525 MHz") && sg_contains(lv_layer_top(), "868.1, 868.3 and 868.5 MHz"));
    settle(30);
    appload_shot("lorawan-what");
    step("lorawan: the devices", sg_click("What devices send") && sg_click("Close"));
    settle(30);
    step("lorawan: on their first channel",
        !os_modal_is_open() && wmbus_shows("868.1 MHz · SF7 to SF10", 300));
    step("lorawan: a device sends", wmbus_shows("26 0B 77 D0", 3000));
    step("lorawan: a device asks to join", wmbus_shows("Device joining", 3000) &&
        sg_contains(lv_screen_active(), "DevEUI …9F 03"));
    appload_shot("lorawan-devices");
    step("lorawan: the join's identifiers", sg_click("Device joining") &&
        wmbus_shows("FF FE C0 FE FF C0 9F 03", 120) && sg_contains(lv_screen_active(), "FF FE C0 00 00 00 00 01"));
    os_view_pop();
    settle(60);
    step("lorawan: one heard both ways", sg_click("26 01 5E 90") && wmbus_shows("Last reply", 3000) &&
        wmbus_shows("Last sending", 3000) && sg_contains(lv_screen_active(), "LinkCheckReq"));
    appload_shot("lorawan-both");
    os_view_pop();
    settle(60);

    step("lorawan: only the joins", sg_click("Filter") && wmbus_chip("Joins") && sg_click("Close"));
    settle(60);
    step("lorawan: the others are gone, and counted", !os_modal_is_open() &&
        !sg_find(lv_screen_active(), "26 01 1A 2B") && wmbus_shows("1 of 7 devices", 120));
    step("lorawan: of one network, none", sg_click("Joins") && wmbus_chip("Netmore") && sg_click("Close"));
    settle(60);
    step("lorawan: and it says so", wmbus_shows("No device passes the filter", 120) && sg_click("Clear filters"));
    settle(60);
    step("lorawan: by address", sg_click("Sort") && sg_click("Address"));
    settle(60);
    lv_obj_t *first = sg_find(lv_screen_active(), "00 3B 90 05");
    lv_obj_t *last = sg_find(lv_screen_active(), "E0 04 4C 71");
    lv_area_t a = {0};
    lv_area_t b = {0};
    if (first && last) {
        lv_obj_get_coords(first, &a);
        lv_obj_get_coords(last, &b);
    }
    step("lorawan: the addresses go up", first && last && a.y1 < b.y1);
}
static void appload_lorawan(void)
{
    setenv("AETHER_SIM_RF_MS", "150", 1);
    os_app_open("lorawan");
    settle(60);
    step("lorawan opens", !strcmp(os_app_current(), "lorawan"));
    step("lorawan: the LR2021 listens and holds the chip",
        wmbus_shows("LR2021 · 869.525 MHz · SF9 to SF12", 300) && os_chip_foreground(OS_CHIP_LORA) &&
            !strcmp(os_chip_foreground(OS_CHIP_LORA), "lorawan"));
    step("lorawan: a device the network answers, and whose network", wmbus_shows("26 01 1A 2B", 3000) &&
        wmbus_shows("The Things Network · ", 120) && wmbus_shows("Netmore · ", 3000) &&
        wmbus_shows("Private network · ", 3000));
    step("lorawan: what is not a sound frame is doubtful",
        wmbus_shows("7C 19 E2 08", 3000) && sg_contains(lv_screen_active(), "Doubtful"));
    appload_shot("lorawan");
    step("lorawan: a device opens", sg_click("00 3B 90 05") && wmbus_shows("Last reply", 120));
    step("lorawan: the network's orders", sg_contains(lv_screen_active(), "3 gateways, margin 12 dB") &&
        sg_contains(lv_screen_active(), "Switch to SF7, 16 dBm") && sg_find(lv_screen_active(), "1792"));
    appload_shot("lorawan-device");
    os_view_pop();
    settle(60);
    step("lorawan: the frames", sg_click("Frames") && wmbus_shows("60 05 90 3B 00 88 00 07 02 0C 03", 3000) &&
        wmbus_shows("no CRC", 3000));
    appload_shot("lorawan-frames");
    step("lorawan: back to the devices", sg_click("Devices"));
    settle(60);
    appload_lorawan_devices();

    os_app_home();
    settle(60);
    step("lorawan: the chip is let go", !os_chip_foreground(OS_CHIP_LORA) ||
                                            strcmp(os_chip_foreground(OS_CHIP_LORA), "lorawan") != 0);
    step("lorawan: no timer of its own left", appload_app_timers() == 0);
    setenv("AETHER_SIM_RF_MS", "600000", 1);
    os_app_open("lorawan");
    step("lorawan: opened again, what it listens to and the order are kept, and no device is",
        wmbus_shows("868.1 MHz", 300) && sg_find(lv_screen_active(), "Sendings " LV_SYMBOL_DOWN) &&
            !sg_find(lv_screen_active(), "00 3B 90 05"));
    os_app_home();
    settle(60);
    unsetenv("AETHER_SIM_RF_MS");
}

/* APRS, built from apps/aprs, on the LR2021 and radio_sim.c's packets. */
static void appload_aprs_card(void)
{
    /* Taken out while it listens: it says so, and saves again once back. */
    char *card = strdup(getenv("AETHER_SIM_SD"));
    setenv("AETHER_SIM_RF_MS", "150", 1);
    os_app_open("aprs");
    step("aprs: the stations are kept", wmbus_shows("6 saved", 300));
    setenv("AETHER_SIM_SD", "/nonexistent-aprs-card", 1);
    step("aprs: the card taken out, it says that nothing is saved", wmbus_shows("No microSD: what is heard is not being saved.", 3000));
    appload_shot("aprs-no-card");
    step("aprs: what cannot be deleted is not", sg_click("Settings") && sg_click("Delete what is saved") &&
        sg_click("Delete") && sg_contains(lv_layer_top(), "It could not be deleted") && sg_click("Close"));
    setenv("AETHER_SIM_SD", card, 1);
    free(card);
    bool gone = false;
    for (int i = 0; i < 6000 && !gone; i++) {
        settle(1);
        gone = !sg_contains(lv_screen_active(), "No microSD");
    }
    step("aprs: the card back, it saves again", gone && sg_find(lv_screen_active(), "N0CALL-7"));
    os_app_home();
    settle(60);
}

static void appload_aprs_map(void)
{
    step("aprs: a station opens", sg_click("N0CALL-7") && wmbus_shows("Author of the beacon", 120));
    step("aprs: its position, course and digipeater", sg_contains(lv_screen_active(), "40.4312\xC2\xB0 N, 3.6715\xC2\xB0 W") &&
        sg_contains(lv_screen_active(), "heading 210\xC2\xB0") &&
        sg_contains(lv_screen_active(), "Digipeater: this is the one you heard"));
    appload_shot("aprs-station");
    step("aprs: it opens on Maps", sg_click("See on the map") && wmbus_shows("View in APRS", 600) &&
        !strcmp(os_app_current(), "maps"));
    appload_shot("aprs-map");
    step("aprs: with its symbol's kind and path", sg_contains(lv_screen_active(), "Car") &&
        sg_contains(lv_screen_active(), "via N0CALL-10"));
    step("aprs: and Maps opens it here", sg_click("View in APRS") && wmbus_shows("Author of the beacon", 600) &&
        !strcmp(os_app_current(), "aprs"));
    os_view_pop();
    settle(120);
    step("aprs: Back returns to the point", !strcmp(os_app_current(), "maps") && wmbus_shows("View in APRS", 600));
    os_app_open("aprs");
    settle(60);
}

static void appload_aprs(void)
{
    const bool gnss_was = svc_gnss_enabled();
    svc_gnss_set_enabled(true);
    board_sim_gnss_fix(true);
    setenv("AETHER_SIM_RF_MS", "150", 1);
    os_app_open("aprs");
    settle(60);
    step("aprs opens", !strcmp(os_app_current(), "aprs"));
    step("aprs: the LR2021 listens and holds the chip", wmbus_shows("LR2021 \xC2\xB7 433.775 MHz \xC2\xB7 SF12", 300) &&
        os_chip_foreground(OS_CHIP_LORA) && !strcmp(os_chip_foreground(OS_CHIP_LORA), "aprs"));
    step("aprs: a car through a digipeater", wmbus_shows("N0CALL-7", 3000) && wmbus_shows("Car", 60) &&
        wmbus_shows("via N0CALL-10", 60));
    step("aprs: a weather station", wmbus_shows("8.3\xC2\xA0\xC2\xB0" "C", 3000)); /* 47 F */
    step("aprs: six of them, however many times heard", wmbus_shows("6 saved", 3000));
    step("aprs: how far, once the position is known", wmbus_shows(" km", 3000));
    appload_shot("aprs");
    appload_aprs_map();

    step("aprs: the voice repeaters", sg_click("Repeaters") && wmbus_shows("438.200 MHz", 120) &&
        sg_contains(lv_screen_active(), "REP-DEMO \xC2\xB7 D-Star") && wmbus_shows("145.600 MHz", 3000));
    appload_shot("aprs-repeaters");
    step("aprs: how to use one", sg_click("145.600 MHz") && wmbus_shows("145.000 MHz (-0.6 MHz)", 120) &&
        sg_contains(lv_screen_active(), "88.5 Hz") && sg_contains(lv_screen_active(), "40 km"));
    os_view_pop();
    settle(60);
    step("aprs: and what one does not say", sg_click("438.200 MHz") && wmbus_shows("430.600 MHz (-7.6 MHz)", 120) &&
        sg_contains(lv_screen_active(), "Not given") && sg_find(lv_screen_active(), "N0CALL-3"));
    appload_shot("aprs-repeater");
    os_view_pop();
    settle(60);
    step("aprs: only the digital ones", sg_click("Filter") && wmbus_chip("Digital") && sg_click("Close") &&
        wmbus_shows("438.200 MHz", 120) && !sg_contains(lv_screen_active(), "145.600 MHz"));
    step("aprs: the packets", sg_click("Packets") && wmbus_shows("N0CALL-9>APLRT1,WIDE1-1:>Escuchando en el parque", 3000) &&
        wmbus_shows("Not APRS", 3000));
    appload_shot("aprs-packets");
    step("aprs: the stations, those on the move", sg_click("Stations") && sg_click("Filter") && wmbus_chip("Mobile") &&
        sg_click("Close") && wmbus_shows("2 of 6", 120) && !sg_find(lv_screen_active(), "N0CALL-13"));
    step("aprs: by name", sg_click("Sort") && sg_click("Name"));
    settle(60);
    step("aprs: another channel", sg_click("Settings") && sg_click("Poland \xC2\xB7 434.855 MHz") && sg_click("Close") &&
        wmbus_shows("434.855 MHz \xC2\xB7 SF9", 120));
    os_app_home();
    settle(60);
    step("aprs: the chip is let go", !os_chip_foreground(OS_CHIP_LORA) ||
                                         strcmp(os_chip_foreground(OS_CHIP_LORA), "aprs") != 0);
    step("aprs: no timer of its own left", appload_app_timers() == 0);

    appload_aprs_card();
    unsetenv("AETHER_SIM_RF_MS");
    svc_gnss_set_enabled(gnss_was);
}

/* In the process after the one above: what it heard is on the card. */
static void appload_aprs_restarted(void)
{
    /* The first run took its date from the simulated satellites, not from this
     * computer: without it, thirty days could have gone by. */
    const bool gnss_was = svc_gnss_enabled();
    const long long before = (long long)os_time_now();
    svc_gnss_set_enabled(true);
    board_sim_gnss_fix(true);
    svc_gnss_acquire();
    for (int i = 0; i < 3000 && llabs((long long)os_time_now() - before) < 60; i++) {
        settle(1);
    }
    svc_gnss_release();
    setenv("AETHER_SIM_RF_MS", "600000", 1);
    os_app_open("aprs");
    step("aprs: after a restart, the six, the channel and the order", wmbus_shows("6 saved", 300) &&
        sg_contains(lv_screen_active(), "434.855 MHz") && sg_find(lv_screen_active(), "Name"));
    appload_shot("aprs-restarted");
    step("aprs: it asks before it deletes", sg_click("Settings") && sg_click("Delete what is saved") &&
        sg_contains(lv_layer_top(), "This cannot be undone.") && sg_click("Cancel"));
    step("aprs: and then they are gone", !os_modal_is_open() && wmbus_shows("6 saved", 120) && sg_click("Settings") &&
        sg_click("Delete what is saved") && sg_click("Delete") && wmbus_shows("Listening on 434.855 MHz", 120));
    appload_shot("aprs-empty");
    os_app_home();
    settle(60);
    unsetenv("AETHER_SIM_RF_MS");
    svc_gnss_set_enabled(gnss_was);
}

/* --- text input --------------------------------------------------------- */

/* The first textarea under o. */
static lv_obj_t *appload_textarea(lv_obj_t *o)
{
    if (lv_obj_check_type(o, &lv_textarea_class)) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *ta = appload_textarea(lv_obj_get_child(o, i));
        if (ta) {
            return ta;
        }
    }
    return NULL;
}

/* Sky, built from apps/sky: what it asks for, the eclipse of 12 August 2026
 * from A Coruna (the times are the US Naval Observatory's), and the position
 * from the simulated satellites. The numbers are test/host/test_sky.c's. */
static void appload_sky_eclipse(void)
{
    step("sky: the next event", sg_click("Events") && wmbus_shows("Next, in 2 days", 600));
    step("sky: the eclipse opens", sg_click("Next, in 2 days") && wmbus_shows("Total for", 300));
    step("sky: at the Naval Observatory's times", sg_find(lv_screen_active(), "17:31") &&
        sg_find(lv_screen_active(), "18:28") && sg_find(lv_screen_active(), "19:22"));
    appload_shot("sky-eclipse");
    step("sky: from another place", sg_click("Work it out elsewhere") && wmbus_shows("Another place", 120));
    lv_obj_t *lat = appload_textarea(lv_screen_active());
    step("sky: which starts empty and is not saved so", lat && !lv_textarea_get_text(lat)[0] && sg_click("Save") &&
        wmbus_shows("Type both numbers", 60) && sg_find(lv_screen_active(), "Another place"));
    os_view_pop();
    settle(60);
    step("sky: Back returns to the eclipse, and to the list", wmbus_shows("Total for", 120));
    os_view_pop();
    settle(60);
    step("sky: only the eclipses", wmbus_shows("Filter", 120) && sg_click("Filter") && wmbus_chip("Eclipses") &&
        wmbus_shows("Eclipse of the moon", 300) && !sg_find(lv_screen_active(), "Perseids"));
}

/* Digits on the shared keyboard, and the point from the app's own button. */
static bool appload_sky_type(lv_obj_t *field, const char *whole, const char *part)
{
    appload_tap(field);
    bool ok = true;
    char key[2] = "";
    for (const char *p = whole; *p; p++) {
        key[0] = *p;
        ok = input_case_key(key) && ok;
    }
    appload_tap(lv_obj_get_child(lv_obj_get_parent(field), 1));
    for (const char *p = part; *p; p++) {
        key[0] = *p;
        ok = input_case_key(key) && ok;
    }
    return ok;
}

/* run_appload_ui.py's server is the internet here. net_stub keeps its answer
 * for a second, so each change waits for the next. */
static void fetch_network(bool online)
{
    if (online) {
        unsetenv("AETHER_SIM_OFFLINE");
        setenv("AETHER_LAN_FIXTURE", "1", 1);
    } else {
        unsetenv("AETHER_LAN_FIXTURE");
        setenv("AETHER_SIM_OFFLINE", "1", 1);
    }
    for (time_t until = time(NULL) + 2; time(NULL) < until;) {
        settle(5);
    }
}

/* The satellites, with the orbits test/host/run_appload_ui.py invents: what
 * CelesTrak refuses is not asked for again until two hours later. */
static void appload_sky_satellites(void)
{
    fetch_network(false);
    os_time_test_reset(OS_TIME_RTC, INT64_C(1786363200)); /* the simulated GPS had moved it */
    step("sky: satellites, without orbits", sg_click("Satellites") && wmbus_shows("The orbits are missing", 3000));
    step("sky: and without a network", sg_click("Download") && wmbus_shows("Internet is needed once", 3000));
    appload_shot("sky-offline");
    fetch_network(true);
    step("sky: a server that refuses", sg_click("Try again") && wmbus_shows("(error 503)", 3000));
    step("sky: is left alone", sg_click("Try again at 14:00") && wmbus_shows("(error 503)", 60));
    appload_shot("sky-refused");
    os_time_test_reset(OS_TIME_RTC, INT64_C(1786363200) + 7300);
    step("sky: two hours later it can be asked", wmbus_shows("The orbits are missing", 2000) && sg_click("Download") &&
        wmbus_shows("Next visible", 3000) && sg_find(lv_screen_active(), "ISS"));
    appload_shot("sky-satellites");
    step("sky: they are the latest for a while", sg_click("Update") && wmbus_shows("These are the latest", 3000));
    step("sky: a pass", sg_click("ISS") && wmbus_shows("Over the horizon", 3000));
    appload_shot("sky-pass");
    step("sky: and its satellite's others", sg_click("More") && wmbus_shows("International Space Station", 3000) &&
        sg_click("All passes") && wmbus_shows(" to ", 3000));
    step("sky: and its frequencies", sg_click("Radio") && wmbus_shows("437.800", 3000));
    os_view_pop();
    settle(60);
    step("sky: weather satellites", wmbus_shows("Tonight", 3000) && sg_click("Weather") &&
        wmbus_shows("137.900 MHz", 3000));
    step("sky: amateur radio, and a pass", sg_click("Amateur radio") && wmbus_shows("Next 24 hours", 3000) &&
        sg_click("ISS") && wmbus_shows("Voice repeater", 3000) && sg_contains(lv_screen_active(), "Doppler shift"));
    os_app_home();
    settle(60);
    step("sky: no timer left by the satellites", appload_app_timers() == 0);
    fetch_network(false);
    os_app_open("sky");
    step("sky: opened again without a network, the orbits are there", sg_click("Satellites") &&
        wmbus_shows("Next 24 hours", 3000));
    os_time_test_reset(OS_TIME_RTC, INT64_C(1786363200) + INT64_C(40) * 86400);
    os_app_home();
    settle(60);
    os_app_open("sky");
    step("sky: forty days later they are no use", sg_click("Satellites") && wmbus_shows("Orbits 40 days old", 2000));
    os_app_home();
    settle(60);
    os_time_test_reset(OS_TIME_NONE, 0);
    os_app_open("sky");
    step("sky: a date is not enough for a satellite", sg_click("Pick a date") && wmbus_shows("January 2027", 3000) &&
        sg_click("See this day") && sg_click("Satellites") && wmbus_shows("The time is missing", 3000));
    fetch_network(true);
}

static void appload_sky(void)
{
    const bool gnss_was = svc_gnss_enabled();
    const os_time_source_t source = os_time_source();
    const time_t started = time(NULL);
    const int64_t clock_was = os_time_now();
    svc_gnss_set_enabled(false);
    board_sim_gnss_fix(false);
    os_time_test_reset(OS_TIME_NONE, 0);
    os_app_open("sky");
    step("sky: without a clock it says so", wmbus_shows("The clock is not set", 300) && !strcmp(os_app_current(), "sky"));
    step("sky: and a date will do", sg_click("Pick a date") && wmbus_shows("January 2027", 300) && sg_click("See this day") &&
        wmbus_shows("Where are you?", 300));
    os_app_home();
    settle(60);
    os_time_test_reset(OS_TIME_RTC, INT64_C(1786363200)); /* 2026-08-10 12:00 UTC */
    os_app_open("sky");
    step("sky: it asks where", wmbus_shows("Where are you?", 300));
    step("sky: with the location off, it says how", sg_click("Find it with the GPS") && wmbus_shows("The location is off", 600));
    step("sky: by hand", sg_click("Type it by hand") && wmbus_shows("Latitude", 120));
    lv_obj_t *lat = appload_textarea(lv_screen_active());
    lv_obj_t *lon = lat ? appload_textarea(lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(lat))), 1)) : NULL;
    step("sky: the number keyboard, and the point beside it", lat && lon && appload_sky_type(lat, "43", "37") &&
        !strcmp(lv_textarea_get_text(lat), "43.37") && appload_sky_type(lon, "8", "4"));
    step("sky: west by its letter", sg_click("E") && wmbus_shows("43.3700\xC2\xB0 N \xC2\xB7 8.4000\xC2\xB0 W", 60));
    os_input_hide();
    settle(30);
    step("sky: the sun there", sg_click("Save") && wmbus_shows("Rise \xC2\xB7 Set", 300));
    appload_shot("sky");
    appload_sky_eclipse();
    step("sky: the moon", sg_click("Moon") && wmbus_shows("Next phases", 300));
    step("sky: the planets, and one of them", sg_click("Planets") && wmbus_shows("Venus", 300) && sg_click("Venus") &&
        wmbus_shows("Its light takes", 300));
    appload_shot("sky-planet");
    os_view_pop();
    settle(60);
    svc_gnss_set_enabled(true);
    board_sim_gnss_fix(true);
    step("sky: the position from the satellites", sg_click(AETHER_SYM_SETTINGS) && wmbus_shows("Typed by hand", 120) &&
        sg_click("GPS") && wmbus_shows("Tomorrow, ", 6000) && sg_click(AETHER_SYM_SETTINGS) &&
        wmbus_shows("From the GPS", 120));
    os_app_home();
    settle(60);
    step("sky: no timer of its own left", appload_app_timers() == 0);
    svc_gnss_set_enabled(false);
    os_app_open("sky");
    step("sky: opened again, the position and what to show are kept", wmbus_shows("Rise \xC2\xB7 Set", 300) &&
        sg_click("Events") && wmbus_shows("Eclipses", 300));
    appload_sky_satellites();
    os_app_home();
    settle(60);
    svc_gnss_set_enabled(gnss_was);
    os_time_test_reset(source, clock_was + (int64_t)(time(NULL) - started));
}

/* The probe binds its name field through os_input.h with capitalization on:
 * a tap opens the shared keyboard, touch and the accessory type into it, the
 * app reads the text back, and closing the app with the field still bound
 * and focused leaves the keyboard closed and pointing at nothing. */
static void appload_text_input(void)
{
    os_app_open("probe");
    settle(60);
    lv_obj_t *ta = appload_textarea(lv_screen_active());
    lv_obj_t *kb = input_test_keyboard(lv_layer_top());
    step("probe: a name field, and the keyboard closed", ta && kb && lv_obj_is_hidden(kb));
    if (!ta || !kb) {
        return;
    }
    appload_tap(ta);
    step("probe: a tap on its field opens the keyboard on it",
        !lv_obj_is_hidden(kb) && lv_keyboard_get_textarea(kb) == ta);
    step("probe: an empty name starts with capitals",
        lv_keyboard_get_mode(kb) == LV_KEYBOARD_MODE_TEXT_UPPER);
    step("probe: touch types a capital, then lowercase",
        input_case_key("K") && input_case_key("i") && !strcmp(lv_textarea_get_text(ta), "Ki"));
    /* The accessory turns the screen when the shell notices it, which on a
     * busy host is before the typing ends: the rest of the test is portrait. */
    os_ui_set_keyboard_landscape(false);
    setenv("AETHER_KEYBOARD", "1", 1);
    input_case_physical("tchen");
    unsetenv("AETHER_KEYBOARD");
    settle(30);
    step("probe: the accessory types into the same field", !strcmp(lv_textarea_get_text(ta), "Kitchen"));
    step("probe: the app reads what was typed", sg_find(lv_screen_active(), "Name: Kitchen") != NULL);
    appload_shot("probe-typing");

    os_app_home();
    settle(60);
    step("probe: closing it with the field focused closes the keyboard", lv_obj_is_hidden(kb));
    step("probe: and the keyboard holds no field of a closed app", lv_keyboard_get_textarea(kb) == NULL);

    /* Opened again, a fresh field binds and types as the first did. */
    os_app_open("probe");
    settle(60);
    ta = appload_textarea(lv_screen_active());
    appload_tap(ta);
    step("probe: opened again, its new field types", ta && lv_textarea_get_text(ta)[0] == '\0' &&
                                                      input_case_key("O") && input_case_key("k") &&
                                                      sg_find(lv_screen_active(), "Name: Ok") != NULL);
    os_app_home();
    settle(60);
    step("probe: closed again, the keyboard is free", lv_keyboard_get_textarea(kb) == NULL);
}

/* --- Position, points on Maps, LoRa ----------------------------------------- */

/* Where Maps drew the point `id`, from its hit list. */
static bool points_at(const char *id, int32_t *x, int32_t *y)
{
    static int32_t xs[2 * OS_MAP_POINTS_MAX];
    static int32_t ys[2 * OS_MAP_POINTS_MAX];
    static const char *ids[2 * OS_MAP_POINTS_MAX];
    const size_t n = app_maps_sim_app_hits(xs, ys, ids, 2 * OS_MAP_POINTS_MAX);
    for (size_t i = 0; i < n && i < 2 * OS_MAP_POINTS_MAX; i++) {
        if (!strcmp(ids[i], id)) {
            *x = xs[i];
            *y = ys[i];
            return true;
        }
    }
    return false;
}

static size_t points_drawn(void)
{
    int32_t x;
    int32_t y;
    const char *id;
    return app_maps_sim_app_hits(&x, &y, &id, 1);
}

/* A button of Points: scrolled to first, the screen is longer than landscape. */
static bool points_press(const char *text)
{
    lv_obj_t *o = sg_find(lv_screen_active(), text);
    if (!o) {
        return false;
    }
    lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF);
    settle(10);
    appload_tap(o);
    settle(60);
    return true;
}

static bool points_shows(const char *text)
{
    lv_obj_t *o = sg_contains(lv_screen_active(), text);
    return o && !lv_obj_is_hidden(o);
}

/* The way out and back: Back on Maps returns to the app that opened it. */
static void appload_points_map(void)
{
    step("points: opens Maps on one point", points_press("Map: one") && !strcmp(os_app_current(), "maps"));
    settle(120);
    int32_t ax = 0;
    int32_t ay = 0;
    int32_t bx = 0;
    int32_t by = 0;
    step("points: its layer is drawn", points_at("N0CALL-7", &ax, &ay) && points_at("N0CALL-10", &bx, &by));
    /* Web Mercator: a turn of longitude is the whole width of the world. */
    const double want = (0.0125 + 0.0130) / 360.0 * app_maps_sim_world();
    step("points: they are as far apart as their longitudes", fabs((ax - bx) - want) < 2.0);
    step("points: the card has the point", points_shows("N0CALL-7") && points_shows("Car") &&
                                               points_shows("Heard 4 min ago \xC2\xB7 via N0CALL-10") &&
                                               points_shows("-121 dBm \xC2\xB7 48 km/h"));
    step("points: its button names the app", points_shows("View in Points"));
    step("points: the card gives the distance and direction from here", points_shows(" km ") && points_shows("NE"));
    appload_shot("points-card");
    os_view_pop();
    settle(60);
    step("points: Back returns to the app", !strcmp(os_app_current(), "points"));

    step("points: opens Maps on all of them", points_press("Map: all") && !strcmp(os_app_current(), "maps"));
    settle(120);
    int32_t x;
    int32_t y;
    static const char *const ALL[] = {"N0CALL-7", "N0CALL-9", "N0CALL-10", "N0CALL-13", "REP-DEMO"};
    bool inside = true;
    for (size_t i = 0; i < sizeof ALL / sizeof *ALL; i++) {
        inside = inside && points_at(ALL[i], &x, &y) && x > 0 && y > 0 &&
                 x < lv_display_get_horizontal_resolution(NULL) && y < lv_display_get_vertical_resolution(NULL);
    }
    step("points: all are in view", inside && points_drawn() == 5);
    step("points: one without a position is not on the map", !points_at("NOWHERE", &x, &y));
    appload_shot("points-all");
    step("points: another is chosen with a tap", points_at("N0CALL-9", &bx, &by));
    tap(bx, by, 30);
    settle(30);
    step("points: text that is not UTF-8 is drawn as '?'", points_shows("Hola ?!"));
    step("points: with no time heard, none is claimed", !points_shows("Heard "));
    step("points: the card's button opens the app on that point", points_press("View in Points") &&
        !strcmp(os_app_current(), "points") && sg_find(lv_screen_active(), "Opened: N0CALL-9"));
    step("points: and the app can go back to it on the map", points_press("Map: all") && points_drawn() == 5);
    step("points: the Layers sheet opens", points_press(LV_SYMBOL_LIST));
    step("points: with the app's row, its count and its age",
        points_shows("Points") && points_shows("5 with position \xC2\xB7 1 min ago"));
    appload_shot("points-layers");
    step("points: the row switches the layer off", points_press("Points") && points_drawn() == 0);
    os_view_pop(); /* the sheet */
    settle(30);
    os_view_pop();
    settle(60);
    step("points: Back on Maps returns to the app", !strcmp(os_app_current(), "points") &&
        sg_find(lv_screen_active(), "Opened: no"));
    os_app_open("maps");
    settle(120);
    step("points: a layer switched off stays off", points_drawn() == 0);
    os_view_pop();
    settle(60);
    step("points: Back goes Home when no app opened Maps", !strcmp(os_app_current(), "launcher"));
}

static void appload_points(uint32_t top)
{
    const bool gnss_was = svc_gnss_enabled();
    const int holds = svc_gnss_sim_holds();
    svc_gnss_set_enabled(false);
    os_app_open("points");
    settle(120);
    step("points: opens with the location off", sg_find(lv_screen_active(), "Opened: no") != NULL);
    step("points: and says so", points_shows("Position: off"));
    step("points: Maps does not open without a layer's app asking", points_drawn() == 0);
    svc_gnss_set_enabled(true);
    board_sim_gnss_fix(false);
    bool ok = false;
    for (int i = 0; i < 600 && !ok; i++) {
        settle(1);
        ok = points_shows("Position: searching");
    }
    step("points: searching until there is a fix", ok);
    board_sim_gnss_fix(true);
    ok = false;
    for (int i = 0; i < 1200 && !ok; i++) {
        settle(1);
        ok = points_shows(" m") && !points_shows("Position: searching");
    }
    step("points: then the position and its accuracy", ok);
    step("points: LoRa opens and receives", points_press("Listen"));
    ok = false;
    for (int i = 0; i < 6000 && !ok; i++) {
        settle(1);
        ok = points_shows("last SF12");
    }
    step("points: a LoRa packet at SF12", ok);
    step("points: five of six are kept, the one with no position is not", points_press("Put a few") &&
        points_shows("Put: 5"));
    appload_shot("points");
    appload_points_map();

    os_app_open("points");
    settle(60);
    step("points: a full layer is kept", points_press("Put many") && points_shows("Put: 512"));
    step("points: and shown", points_press("Map: all"));
    settle(120);
    step("points: every point is drawn", points_drawn() == OS_MAP_POINTS_MAX);
    appload_shot("points-many");
    os_view_pop();
    settle(60);
    step("points: none left once it puts none", points_press("Put none") && points_shows("Put: 0") &&
        points_press("Map: all") && points_drawn() == 0);
    os_view_pop();
    settle(60);
    step("points: a few again, for after the restart", points_press("Put a few") && points_shows("Put: 5"));
    os_app_home();
    settle(60);
    step("points: nothing of it is left", appload_app_timers() == 0 && lv_obj_get_child_count(lv_layer_top()) == top);
    step("points: the position it did not stop is let go", svc_gnss_sim_holds() == holds);
    svc_gnss_set_enabled(gnss_was);
}

/* --- A text from the internet ----------------------------------------------- */

static bool fetch_wait(const char *text)
{
    for (int i = 0; i < 3000; i++) {
        if (points_shows(text)) {
            return true;
        }
        settle(1);
    }
    return false;
}

/* The network app: this process is the other device, on the loopback. */
static int net_guest(void)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    const char *port = getenv("AETHER_NET_PORT");
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons((uint16_t)(port ? atoi(port) : 8080)), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    const struct timeval wait = {.tv_sec = 2};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    if (fd >= 0 && connect(fd, (struct sockaddr *)&to, sizeof to) == 0) {
        return fd;
    }
    if (fd >= 0) {
        close(fd);
    }
    return -1;
}

static bool net_waits(const char *text)
{
    for (int i = 0; i < 600; i++) {
        if (sg_contains(lv_layer_top(), text) || sg_contains(lv_screen_active(), text)) {
            return true;
        }
        settle(2);
    }
    return false;
}

static void appload_net(void)
{
    fetch_network(true);
    os_app_open("sockets");
    settle(60);
    step("net: it knows the connection", fetch_wait("Network: yes"));
    step("net: ping", points_press("Ping") && fetch_wait("Ping: state 2, 3 of 3, 127.0.0.1"));
    step("net: listens", points_press("Serve") && fetch_wait("Serve: listening"));
    char buf[8] = "";
    int guest = net_guest();
    step("net: another device connects and is answered", guest >= 0 && send(guest, "hi", 2, 0) == 2 &&
        recv(guest, buf, sizeof buf, 0) == 2 && !memcmp(buf, "hi", 2) && fetch_wait("Serve: echoed 1"));
    settle(300);
    os_notify_open_shade();
    step("net: the shade says it accepts connections, and who is in", net_waits("Sockets accepts connections") &&
        net_waits("1 device connected"));
    settle(60);
    appload_shot("net-serving");
    step("net: and stops it", sg_click("Stop accepting") && recv(guest, buf, sizeof buf, 0) == 0);
    close(guest);
    settle(120);
    step("net: nobody gets in any more", fetch_wait("Serve: stopped") && net_guest() < 0 && os_notify_count() == 0);
    step("net: nor by asking again", points_press("Serve") && fetch_wait("Serve: refused"));
    os_app_home();
    settle(60);

    os_app_open("sockets");
    settle(60);
    step("net: opened again it may", points_press("Serve") && fetch_wait("Serve: listening") && points_press("Hang"));
    guest = net_guest();
    settle(200);
    const uint32_t from = lv_tick_get();
    os_app_home();
    const uint32_t took = lv_tick_get() - from;
    printf("     closed in %u ms with five tasks waiting\n", (unsigned)took);
    step("net: closing gets every task out", guest >= 0 && took < 1500 && recv(guest, buf, sizeof buf, 0) <= 0 &&
        net_guest() < 0);
    close(guest);
    settle(60);
    step("net: and takes its notice away", os_notify_count() == 0 && appload_app_timers() == 0);

    os_app_open("nosockets");
    settle(60);
    step("net: without \"server\" it cannot listen", points_press("Serve") && fetch_wait("Serve: refused"));
    step("net: nor see the address without \"lan\"", fetch_wait("Network: yes ") &&
        !sg_contains(lv_screen_active(), "Network: yes 1"));
    os_app_home();
    settle(60);
}

static void appload_web(void)
{
    fetch_network(true);
    os_app_open("web");
    settle(60);
    step("web: a request with a body and headers", points_press("Ask") && fetch_wait("Ask: state 2, HTTP 200, ") &&
        fetch_wait("POST"));
    step("web: a download to the card", points_press("Save") && fetch_wait("Save: state 2, HTTP 200, 300000 bytes"));
    step("web: a WebSocket answers", points_press("Socket") && fetch_wait("Socket: hello, 1"));
    step("web: and again on the same connection", points_press("Socket") && fetch_wait("Socket: hello, 2"));
    appload_shot("web");
    os_app_home();
    settle(60);
    os_app_open("web");
    settle(60);
    points_press("Leave open");
    settle(10);
    const uint32_t from = lv_tick_get();
    os_app_home();
    const uint32_t took = lv_tick_get() - from;
    printf("     closed in %u ms with three requests open\n", (unsigned)took);
    step("web: closing the app ends what it left", took < 1000 && appload_app_timers() == 0);
    settle(60);
    os_app_open("web");
    settle(60);
    step("web: and it starts again", points_press("Ask") && fetch_wait("Ask: state 2, HTTP 200, "));
    os_app_home();
    settle(60);
}

/* What the home app's server answers to `ask`, while the app runs. */
static const char *home_ask(int *keep, const char *ask)
{
    static char all[4096];
    const int fd = net_guest();
    size_t n = 0;
    all[0] = '\0';
    if (fd < 0 || send(fd, ask, strlen(ask), 0) < 0) {
        return all;
    }
    for (int i = 0; i < 300 && n < sizeof all - 1; i++) {
        settle(2);
        const ssize_t got = recv(fd, all + n, sizeof all - 1 - n, MSG_DONTWAIT);
        n += got > 0 ? (size_t)got : 0;
        all[n] = '\0';
        if (got == 0 || (keep && strstr(all, "\r\n\r\n"))) {
            break;
        }
    }
    if (keep) {
        *keep = fd;
    } else {
        close(fd);
    }
    return all;
}

/* A server with its page and its WebSocket, MQTT, a route and ports. */
static void appload_home(void)
{
    static const char SAY[] = "POST /say HTTP/1.1\r\nHost: a\r\nConnection: close\r\nContent-Length: 10\r\n"
                              "Content-Type: application/x-www-form-urlencoded\r\n\r\nt=ol%C3%A9";
    static const char LIVE[] = "GET /live HTTP/1.1\r\nHost: a\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                               "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
    fetch_network(true);
    os_app_open("home");
    settle(60);
    step("home: serves, and is announced", points_press("Serve") && fetch_wait("Page: listening") && fetch_wait("aether-0000.local"));
    step("home: its page", strstr(home_ask(NULL, "GET / HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n"), "<h1>Aether</h1>"));
    step("home: the broker agrees", points_press("Broker") && fetch_wait("Broker: ready"));
    int page = -1;
    step("home: the page's WebSocket", strstr(home_ask(&page, LIVE), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));
    step("home: what the page says is shown", strstr(home_ask(NULL, SAY), "204 No Content") && fetch_wait("Said: ol\xc3\xa9"));
    char live[8] = "";
    step("home: and told to the open pages", recv(page, live, sizeof live, 0) == 6 && !memcmp(live, "\x81\x04ol\xc3\xa9", 6));
    step("home: and comes back from the broker", fetch_wait("Broker: aether/said=ol\xc3\xa9"));
    step("home: a route and ports", points_press("Look") && fetch_wait("Route: state 2") && fetch_wait("Ports: state 2, 1 of 2 open"));
    appload_shot("home");
    os_app_home();
    settle(60);
    /* A goodbye, and the end. */
    step("home: closing it closes its pages", recv(page, live, sizeof live, 0) == 4 && live[0] == '\x88' &&
        recv(page, live, sizeof live, 0) == 0 && net_guest() < 0);
    close(page);
    os_app_open("home");
    settle(60);
    points_press("Leave open");
    settle(10);
    const uint32_t from = lv_tick_get();
    os_app_home();
    const uint32_t took = lv_tick_get() - from;
    printf("     closed in %u ms with all of it open\n", (unsigned)took);
    step("home: and what it leaves is ended", took < 1000 && appload_app_timers() == 0 && net_guest() < 0);
    settle(60);
    step("home: its notice too", os_notify_count() == 0);
}

static void appload_fetch(void)
{
    fetch_network(false);
    os_app_open("fetch");
    settle(60);
    step("fetch: opens without a network", fetch_wait("Got: idle 0"));
    step("fetch: and says there is none", points_press("Orbits") && fetch_wait("Got: offline 0"));
    fetch_network(true);
    /* "0123456789" a thousand times. */
    step("fetch: a text arrives whole", points_press("Orbits") && fetch_wait("Got: 10000 bytes, sum 525000"));
    appload_shot("fetch");
    step("fetch: one of exactly the size it allows", points_press("Exactly full") &&
        fetch_wait("Got: 16384 bytes, sum 1064960"));
    step("fetch: not one byte more", points_press("Too big") && fetch_wait("Got: too big 200"));
    step("fetch: 403 is told", points_press("Forbidden") && fetch_wait("Got: status 403"));
    step("fetch: 503 is told", points_press("Unavailable") && fetch_wait("Got: status 503"));
    step("fetch: http:// is refused", points_press("Not secure") && points_shows("Asked: refused") &&
        points_shows("Got: status 503"));
    step("fetch: the screen goes on while the server thinks", points_press("Slow") && points_shows("Got: busy 0"));
    step("fetch: a second request meanwhile is refused", points_press("Orbits") && points_shows("Asked: refused"));
    step("fetch: stopping forgets it at once", points_press("Stop") && fetch_wait("Got: idle 0"));
    step("fetch: the next one waits its turn and arrives", points_press("Orbits") &&
        fetch_wait("Got: 10000 bytes, sum 525000"));
    step("fetch: asks a slow server again", points_press("Slow") && points_shows("Got: busy 0"));
    os_app_home(); /* it does not stop it: the loader does */
    settle(60);
    step("fetch: closed while downloading, nothing of it is left", appload_app_timers() == 0);
    os_app_open("fetch");
    settle(60);
    step("fetch: opened again, it is not told of the last request", fetch_wait("Got: idle 0"));
    step("fetch: and can ask", points_press("Orbits") && fetch_wait("Got: 10000 bytes, sum 525000"));
    os_app_open("nofetch");
    settle(60);
    step("nofetch: refused, its manifest does not say it uses the internet",
        points_press("Orbits") && points_shows("Asked: refused") && points_shows("Got: idle 0"));
    os_app_home();
    settle(60);
    unsetenv("AETHER_LAN_FIXTURE");
}

/* ---- FM radio: the firmware's own receiver on a made-up band (fm_sim.c) ---- */

static bool fm_shows(const char *text, int frames)
{
    while (frames > 0) {
        if (sg_contains(lv_screen_active(), text)) {
            return true;
        }
        settle(20);
        frames -= 20;
    }
    return false;
}

static void fm_open(void)
{
    os_app_open("fm");
    settle(60);
}

static void appload_fm_search(void)
{
    step("fm: the search shows where it is", fm_shows("Searching", 300) && fm_shows("MHz", 300));
    step("fm: stations appear as it finds them", fm_shows("2 found", 6000));
    appload_shot("fm-searching");
    step("fm: then it reads their names", fm_shows("Reading names", 12000));
    step("fm: the search ends", fm_shows("Found", 20000) && !sg_contains(lv_screen_active(), "Searching"));
    static const char *const WANT[] = {"89.3", "92.4", "95.1", "97.7", "99.5", "102.1", "105.8"};
    bool all = true;
    for (size_t i = 0; i < sizeof WANT / sizeof WANT[0]; i++) {
        all = all && sg_find(lv_screen_active(), WANT[i]);
    }
    step("fm: the seven stations of the band, each on its own frequency", all);
    step("fm: and none beside them", !sg_find(lv_screen_active(), "97.6") && !sg_find(lv_screen_active(), "97.8") &&
                                         !sg_find(lv_screen_active(), "95.2") && !sg_find(lv_screen_active(), "95.0"));
    step("fm: their names came by RDS", sg_find(lv_screen_active(), "RADIO 97") &&
                                            sg_find(lv_screen_active(), "NOTICIAS") &&
                                            sg_find(lv_screen_active(), "VERBENA"));
    step("fm: one says nothing of itself", sg_find(lv_screen_active(), "No name") != NULL);
    appload_shot("fm-stations");
}

static void appload_fm_save(void)
{
    step("fm: another station plays from the list", sg_click("97.7"));
    settle(60);
    sg_click(AETHER_SYM_BACK);
    settle(60);
    step("fm: back is the player", fm_shows("Stop", 300) && sg_find(lv_screen_active(), "97.7"));
    step("fm: a good signal, with its name", fm_shows("Good signal", 3000) && fm_shows("RADIO 97", 3000));
    step("fm: its type and its text", fm_shows("Pop music", 3000) && fm_shows("Ana Torres - Caminos del norte", 6000));
    appload_shot("fm-player");
    step("fm: it holds the LoRa radio", os_chip_foreground(OS_CHIP_LORA) &&
                                            !strcmp(os_chip_foreground(OS_CHIP_LORA), "fm"));
    step("fm: saving offers the name it sends", sg_click("Save"));
    settle(60);
    step("fm: the dialog", os_modal_is_open() && sg_contains(lv_layer_top(), "Save 97.7 MHz") != NULL);
    appload_shot("fm-save");
    os_modal_close();
    os_input_hide();
    settle(30);
    sg_click("Save");
    settle(60);
    lv_obj_t *cancel = sg_find(lv_layer_top(), "Cancel");
    lv_obj_t *save = cancel ? lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(cancel)), 1) : NULL;
    if (save) {
        lv_obj_send_event(save, LV_EVENT_CLICKED, NULL);
    }
    settle(60);
    step("fm: it is a favourite", !os_modal_is_open() && !sg_find(lv_screen_active(), "Save"));
    appload_shot("fm-favourite");
}

static void appload_fm(void)
{
    remove("/sdcard/appdata/fm/state");
    setenv("AETHER_SIM_FM", "band", 1);
    fm_open();
    step("fm: opens with its notice, silent", sg_contains(lv_layer_top(), "Before you listen") &&
                                                  !os_chip_foreground(OS_CHIP_LORA));
    appload_shot("fm-notice");
    sg_click("Got it");
    settle(30);
    appload_fm_search();
    appload_fm_save();
    step("fm: an arrow leaves the favourite", sg_click(AETHER_SYM_CHEVRON) && fm_shows("97.8", 200));
    step("fm: nobody there", sg_click(AETHER_SYM_CHEVRON) && sg_click(AETHER_SYM_CHEVRON) &&
                                 fm_shows("No station", 4000) && fm_shows("Settings › Antennas", 200));
    appload_shot("fm-nobody");
    step("fm: the next station that way", sg_click(LV_SYMBOL_NEXT) && fm_shows("99.5", 200));
    step("fm: and the one before", sg_click(LV_SYMBOL_PREV) && sg_click(LV_SYMBOL_PREV) && fm_shows("95.1", 200) &&
                                       fm_shows("Weak signal", 4000));
    appload_shot("fm-weak");
    step("fm: stops, and gives the radio back", sg_click("Stop") && fm_shows("Stopped", 300) &&
                                                    !os_chip_foreground(OS_CHIP_LORA));
    appload_shot("fm-stopped");
    os_ui_set_rotation_mode(90);
    settle(200);
    step("fm: sideways", sg_click("Listen") && fm_shows("Weak signal", 4000));
    appload_shot("fm-landscape");
    sg_click("Stations");
    settle(60);
    appload_shot("fm-stations-landscape");
    os_app_home();
    settle(60);
    os_ui_set_rotation_mode(0);
    settle(200);
    step("fm: closing it lets the radio go", !os_chip_foreground(OS_CHIP_LORA));
    fm_open();
    step("fm: opened again it plays where it was", fm_shows("95.1", 200) && fm_shows("Weak signal", 4000));
    os_app_home();
    settle(60);
    setenv("AETHER_SIM_FM", "fail", 1);
    fm_open();
    step("fm: a radio that does not answer says so", fm_shows("Radio unavailable", 3000));
    appload_shot("fm-failed");
    setenv("AETHER_SIM_FM", "band", 1);
    step("fm: and trying again works", sg_click("Try again") && fm_shows("Weak signal", 4000));
    sg_click("Stations");
    settle(60);
    step("fm: a cancelled search leaves the one before", sg_click("Search") && fm_shows("Searching", 300) &&
                                                             sg_click("Cancel") && fm_shows("NOTICIAS", 300));
    os_app_home();
    settle(60);
    remove("/sdcard/appdata/fm/search");
    remove("/sdcard/appdata/fm/favourites");
    setenv("AETHER_SIM_FM", "empty", 1);
    fm_open();
    step("fm: with nothing kept, the list searches by itself", sg_click("Stations") && fm_shows("Searching", 300));
    step("fm: an empty band says so", fm_shows("No station found", 20000));
    appload_shot("fm-empty");
    os_app_home();
    settle(60);
    step("fm: no timer of its own left", appload_app_timers() == 0);
    unsetenv("AETHER_SIM_FM");
}

static int run_appload_test(void)
{
    for (int i = 0; i < 3000 && !os_app_count(); i++) {
        settle(1);
    }
    harness_unlock();
    os_i18n_set_lang(OS_LANG_EN);
    settle(60);
    const bool safe_mode = getenv("AETHER_SIM_RESET_REASON") != NULL;
    if (safe_mode) {
        step("crasher is paused after the crash", os_appload_paused("crasher"));
        step("probe is not paused", !os_appload_paused("probe"));
        os_app_open("crasher");
        settle(60);
        step("paused screen names the app", sg_contains(lv_screen_active(), "Crasher is paused") != NULL);
        appload_shot("paused");
        step("open anyway", sg_click("Open anyway"));
        settle(60);
        step("crasher runs once opened anyway", sg_find(lv_screen_active(), "Probe app") != NULL);
        step("crasher no longer paused", !os_appload_paused("crasher"));
        os_app_home();
        settle(60);
        if (getenv("AETHER_APPLOAD_FETCH") || getenv("AETHER_APPLOAD_NET")) {
            return s_story_fail ? 1 : 0; /* the rest is what the other apps left */
        }
        appload_aprs_restarted();
        if (getenv("AETHER_APPLOAD_APRS")) {
            return s_story_fail ? 1 : 0;
        }
        /* The first run put them; this one has not opened the app. APRS's own
         * went with what it had saved. */
        os_app_open("maps");
        settle(120);
        step("points: the layer survives a restart", points_drawn() == 5);
        os_app_home();
        settle(60);
        return s_story_fail ? 1 : 0;
    }

    step("twenty-three apps registered from the card", os_appload_count() == 23);
    const os_app_t *signed_app = os_app_find("signed");
    step("a package has its icon", signed_app && signed_app->icon_img != NULL);
    const os_app_t *probe = os_app_find("probe");
    step("probe registered", probe != NULL);
    step("probe has the card's icon", probe && probe->icon_img != NULL);
    step("probe needs the card", probe && probe->needs_sd);
    step("probe name from the manifest", probe && !strcmp(os_app_name(probe), "Probe"));
    os_i18n_set_lang(OS_LANG_ES);
    step("probe name follows the language", probe && !strcmp(os_app_name(probe), "Sonda"));
    os_i18n_set_lang(OS_LANG_EN);
    appload_shot("home");

    const uint32_t top = lv_obj_get_child_count(lv_layer_top());
    if (getenv("AETHER_APPLOAD_APRS")) {
        appload_aprs();
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_APPLOAD_SKY")) {
        appload_sky();
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_APPLOAD_FM")) {
        appload_fm();
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_APPLOAD_FETCH")) {
        appload_fetch();
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_APPLOAD_NET")) {
        appload_net();
        appload_web();
        appload_home();
        return s_story_fail ? 1 : 0;
    }
    if (getenv("AETHER_APPLOAD_POINTS")) {
        appload_points(top);
        return s_story_fail ? 1 : 0;
    }
    os_app_open("probe");
    settle(60);
    step("probe opens", !strcmp(os_app_current(), "probe"));
    step("probe draws", sg_find(lv_screen_active(), "Probe app") != NULL);
    lv_obj_t *ticks = sg_contains(lv_screen_active(), "Ticks: ");
    step("probe timer runs", ticks && strcmp(lv_label_get_text(ticks), "Ticks: 0") != 0);
    step("probe: its data file round-trips, an escaping name is refused",
        sg_find(lv_screen_active(), "Data: ok") != NULL);
    step("probe: its own NVS namespace opens, the firmware's does not", sg_find(lv_screen_active(), "NVS: ok") != NULL);
    appload_shot("probe");
    step("probe's timer and top-layer object exist", appload_app_timers() == 1 &&
                                                         lv_obj_get_child_count(lv_layer_top()) == top + 1);
    os_app_home();
    settle(60);
    step("leaked timer released", appload_app_timers() == 0);
    step("leaked top-layer object released", lv_obj_get_child_count(lv_layer_top()) == top);
    struct stat st;
    step("probe's data is in its own directory", stat("/sdcard/appdata/probe/note", &st) == 0 && st.st_size == 5);
    step("probe's data has no side files", stat("/sdcard/appdata/probe/note.bak", &st) != 0 &&
                                                stat("/sdcard/appdata/probe/note.tmp", &st) != 0);
    step("no data calls without a running app", !os_appdata_write("note", "x", 1) && os_appdata_read("note", NULL, 0) < 0);

    os_app_open("probe");
    settle(60);
    step("probe opens a second time from scratch", sg_find(lv_screen_active(), "Probe app") != NULL);
    os_app_home();
    settle(60);
    appload_text_input();

    os_app_open("missing");
    settle(60);
    step("missing: can't open", sg_find(lv_screen_active(), "Can't open Missing") != NULL);
    step("missing: names the import", sg_contains(lv_screen_active(), "esp_flash_erase_chip") != NULL);
    appload_shot("missing");
    os_app_home();
    settle(60);

    os_app_open("newer");
    settle(60);
    step("newer: needs a newer Aether", sg_contains(lv_screen_active(), "It needs a newer Aether (API 2.9; this one has " APPLOAD_API ")") != NULL);
    appload_shot("newer");
    os_app_home();
    settle(60);

    os_app_open("older");
    settle(60);
    step("older: built for an older Aether",
        sg_contains(lv_screen_active(), "It was built for an older Aether (API 1.9; this one has " APPLOAD_API ")") != NULL);
    appload_shot("older");
    os_app_home();
    settle(60);

    os_app_open("signed");
    settle(60);
    step("signed package opens", sg_find(lv_screen_active(), "Probe app") != NULL);
    os_app_home();
    settle(60);
    step("each app gets its own data directory", stat("/sdcard/appdata/signed/note", &st) == 0);
    step("data exists for the store to offer deleting", os_appload_data_exists("signed"));
    step("store's delete-data removes the directory", os_appload_remove_data("signed") &&
                                                          !os_appload_data_exists("signed") &&
                                                          stat("/sdcard/appdata/signed", &st) != 0);
    step("another app's data is untouched", os_appload_data_exists("probe"));

    appload_2048(top);
    step("signed package's leaked timer released", appload_app_timers() == 0);

    os_app_open("tampered");
    settle(60);
    step("tampered package refused", sg_contains(lv_screen_active(), "changed after it was signed") != NULL);
    appload_shot("tampered");
    os_app_home();
    settle(60);

    os_app_open("stranger");
    settle(60);
    step("stranger's package refused", sg_contains(lv_screen_active(), "isn't signed by a publisher") != NULL);
    appload_shot("stranger");
    os_app_home();
    settle(60);

    appload_store();
    appload_walkie();
    appload_wmbus();
    appload_fm();
    appload_lorawan();
    appload_points(top);
    appload_aprs();
    appload_sky();
    appload_fetch();
    appload_net();
    appload_web();
    appload_home();

    os_ui_set_rotation_mode(90);
    settle(160);
    appload_shot("home-landscape");
    os_app_open("missing");
    settle(60);
    step("landscape: the error fits", sg_contains(lv_screen_active(), "esp_flash_erase_chip") != NULL);
    appload_shot("missing-landscape");
    os_app_open("probe");
    settle(60);
    step("landscape: probe draws", sg_find(lv_screen_active(), "Probe app") != NULL);
    os_app_open("2048");
    settle(60);
    step("landscape: 2048 draws its board", game_board() != NULL);
    step("landscape: 2048's buttons are on screen", appload_visible("New game") && appload_visible("Undo"));
    appload_shot("2048-landscape");
    game_swipe(LV_DIR_LEFT);
    game_swipe(LV_DIR_BOTTOM);
    step("landscape: swipes leave the shade closed", lv_obj_get_child_count(lv_layer_top()) == top);
    os_app_home();
    settle(60);
    os_app_open("wmbus");
    step("landscape: wmbus lists its kinds", wmbus_shows("Heat cost allocator · Techem", 30000) &&
        wmbus_shows("Smoke alarm", 30000) && wmbus_shows("Cooling", 30000));
    step("landscape: wmbus's filter opens beside the tabs", sg_click("Filter"));
    settle(30);
    appload_shot("wmbus-filter-landscape");
    step("landscape: the filter's last choice can be reached", wmbus_chip("Encrypted"));
    appload_shot("wmbus-filter-landscape-end");
    os_app_home();
    settle(60);
    step("landscape: closing wmbus leaves nothing open", !os_modal_is_open() &&
        lv_obj_get_child_count(lv_layer_top()) == top);
    os_ui_set_rotation_mode(0);
    settle(160);
    return s_story_fail ? 1 : 0;
}
