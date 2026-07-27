/*
 * Home / launcher — a springboard concept (iOS/Android style): a clock + date at
 * the top and a grid of app icon tiles below, over a user-customizable background
 * colour (stored in NVS, set from Settings). Tapping a tile opens the app.
 */
#include "aether_font.h"
#include "app_launcher.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "nvs.h"
#include "aether_icons.h"
#include "board.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_time.h"
#include "svc_gnss.h"

#define HOME_BG_DEFAULT 0x0e1116

static lv_obj_t   *s_root;   /* live while the launcher is on screen */
static lv_obj_t   *s_clock;
static lv_obj_t   *s_date;
static lv_timer_t *s_timer;

uint32_t app_launcher_bg(void)
{
    uint32_t color = HOME_BG_DEFAULT;
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        if (nvs_get_i32(h, "bg", &v) == ESP_OK) color = (uint32_t)v;
        nvs_close(h);
    }
    return color;
}

void app_launcher_set_bg(uint32_t color)
{
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "bg", (int32_t)color);
        nvs_commit(h);
        nvs_close(h);
    }
    /* Persisting alone left the swatch looking broken: the launcher only read
     * this in on_create, so nothing changed until it happened to be rebuilt.
     * Apply it now if it is alive. */
    if (s_root) lv_obj_set_style_bg_color(s_root, lv_color_hex(color), LV_PART_MAIN);
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    char buf[24];
    os_time_clock(buf, sizeof(buf));
    lv_label_set_text(s_clock, buf);
    os_time_date(buf, sizeof(buf));
    lv_label_set_text(s_date, buf);
}

static void tile_cb(lv_event_t *e)
{
    os_app_open((const char *)lv_event_get_user_data(e));
}

/* Shown when there is no card: the SD-backed apps are dimmed and unusable. */
static const char *const NOSD[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "No microSD — Files, Music, Recorder, Camera and Gallery are unavailable",
    [OS_LANG_ES] = "Sin microSD — Archivos, Música, Grabadora, Cámara y Galería no están disponibles",
    [OS_LANG_FR] = "Pas de microSD — Fichiers, Musique, Dictaphone, Appareil photo et Galerie indisponibles",
    [OS_LANG_DE] = "Keine microSD — Dateien, Musik, Rekorder, Kamera und Galerie nicht verfügbar",
    [OS_LANG_IT] = "Nessuna microSD — File, Musica, Registratore, Fotocamera e Galleria non disponibili",
    [OS_LANG_PT] = "Sem microSD — Ficheiros, Música, Gravador, Câmara e Galeria indisponíveis",
};

static const char *const NOGPS[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "GPS is off — GPS Info and Maps are unavailable. Turn it on in the control centre.",
    [OS_LANG_ES] = "GPS desactivado — Info GPS y Mapas no están disponibles. Actívalo en el centro de control.",
    [OS_LANG_FR] = "GPS désactivé — Info GPS et Cartes indisponibles. Activez-le dans le centre de contrôle.",
    [OS_LANG_DE] = "GPS aus — GPS-Info und Karten nicht verfügbar. Im Kontrollzentrum einschalten.",
    [OS_LANG_IT] = "GPS disattivato — Info GPS e Mappe non disponibili. Attivalo nel centro di controllo.",
    [OS_LANG_PT] = "GPS desligado — Info GPS e Mapas indisponíveis. Ative-o no centro de controlo.",
};

static void banner(lv_obj_t *root, const char *const table[])
{
    const char *msg = table[os_i18n_lang()] ? table[os_i18n_lang()] : table[OS_LANG_EN];
    lv_obj_t *b = lv_obj_create(root);
    lv_obj_set_width(b, LV_PCT(92));
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x3b2300), LV_PART_MAIN);
    lv_obj_set_style_border_color(b, lv_color_hex(0x8a5a00), LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 9, LV_PART_MAIN);
    lv_obj_set_style_pad_column(b, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ic = lv_label_create(b);
    lv_label_set_text(ic, LV_SYMBOL_WARNING);
    lv_obj_set_style_text_color(ic, lv_color_hex(0xe3902b), LV_PART_MAIN);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, msg);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_set_style_text_color(l, lv_color_hex(0xf0d9a8), LV_PART_MAIN);
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    lv_obj_set_style_bg_color(root, lv_color_hex(app_launcher_bg()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(root, 44, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 6, LV_PART_MAIN);

    s_clock = lv_label_create(root);
    lv_obj_set_style_text_color(s_clock, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_clock, &lv_font_montserrat_48, LV_PART_MAIN);
    lv_label_set_text(s_clock, "--:--");

    s_date = lv_label_create(root);
    lv_obj_set_style_text_color(s_date, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    /* Localized: the date carries weekday and month names. */
    lv_obj_set_style_text_font(s_date, &aether_font_16, LV_PART_MAIN);
    lv_label_set_text(s_date, "");

    lv_obj_t *grid = lv_obj_create(root);
    lv_obj_set_width(grid, LV_PCT(100));
    lv_obj_set_flex_grow(grid, 1);
    lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(grid, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(grid, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(grid, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_column(grid, 22, LV_PART_MAIN);

    for (int i = 0; i < os_app_count(); i++) {
        const os_app_t *a = os_app_at(i);
        if (strcmp(a->id, "launcher") == 0) continue;

        lv_obj_t *cell = lv_obj_create(grid);
        lv_obj_set_size(cell, 96, 110);
        lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(cell, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(cell, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(cell, 7, LV_PART_MAIN);
        lv_obj_remove_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
        bool gated = (a->needs_sd && !board_sd_mounted()) ||
                     (a->needs_gps && !svc_gnss_enabled());
        if (gated) lv_obj_set_style_opa(cell, LV_OPA_40, LV_PART_MAIN);
        else lv_obj_add_event_cb(cell, tile_cb, LV_EVENT_CLICKED, (void *)a->id);

        lv_obj_t *icon = lv_obj_create(cell);
        lv_obj_set_size(icon, 66, 66);
        lv_obj_set_style_radius(icon, 18, LV_PART_MAIN);
        lv_obj_set_style_bg_color(icon, lv_color_hex(a->color ? a->color : 0x30363d),
                                  LV_PART_MAIN);
        lv_obj_set_style_border_width(icon, 0, LV_PART_MAIN);
        lv_obj_remove_flag(icon, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(icon, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *sym = lv_label_create(icon);
        lv_label_set_text(sym, a->icon ? a->icon : LV_SYMBOL_DUMMY);
        lv_obj_set_style_text_font(sym, &aether_icons_28, LV_PART_MAIN);
        lv_obj_set_style_text_color(sym, lv_color_hex(0xffffff), LV_PART_MAIN);
        lv_obj_center(sym);

        lv_obj_t *label = lv_label_create(cell);
        lv_label_set_text(label, a->name());
        lv_obj_set_style_text_color(label, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    }

    if (!board_sd_mounted()) banner(root, NOSD);
    if (!svc_gnss_enabled()) banner(root, NOGPS);

    s_timer = lv_timer_create(tick_cb, 1000, NULL);
    tick_cb(NULL);
}

static void on_destroy(void)
{
    if (s_timer != NULL) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    s_root = NULL;
    s_clock = s_date = NULL;
}

static const char *launcher_name(void) { return "Aether"; }

static const os_app_t LAUNCHER_APP = {
    .id = "launcher",
    .name = launcher_name,
    .icon = AETHER_SYM_HOME,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_launcher_register(void) { os_app_register(&LAUNCHER_APP); }
