#include "aether_font.h"
#include "os_setup.h"

#include <string.h>

#include "lvgl.h"
#include "nvs.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_ui.h"

#define DEFAULT_NAME "Aether-P4"
#define SPLASH_MS    1300

/* This wizard owns its strings; steps after the language pick show in that
 * language (os_i18n_lang() is set the moment a language is chosen). */
enum { W_LANG, W_NAME, W_NAME_SUB, W_NEXT, W_LOCK, W_LOCK_SUB, W_LOCK_EN, W_CONT, W_COUNT };
static const char *const WSTR[OS_LANG_COUNT][W_COUNT] = {
    [OS_LANG_EN] = {[W_LANG] = "Language", [W_NAME] = "Device name",
                    [W_NAME_SUB] = "Give this device a name. It is kept for the network later on.",
                    [W_NEXT] = "Next", [W_LOCK] = "Lock screen",
                    [W_LOCK_SUB] = "Protect the device with a lock screen? You can change this in Settings.",
                    [W_LOCK_EN] = "Enable lock screen", [W_CONT] = "Continue"},
    [OS_LANG_ES] = {[W_LANG] = "Idioma", [W_NAME] = "Nombre del dispositivo",
                    [W_NAME_SUB] = "Dale un nombre a este dispositivo. Se usará en la red más adelante.",
                    [W_NEXT] = "Siguiente", [W_LOCK] = "Pantalla de bloqueo",
                    [W_LOCK_SUB] = "¿Proteger el dispositivo con una pantalla de bloqueo? Puedes cambiarlo en Ajustes.",
                    [W_LOCK_EN] = "Activar bloqueo", [W_CONT] = "Continuar"},
    [OS_LANG_FR] = {[W_LANG] = "Langue", [W_NAME] = "Nom de l'appareil",
                    [W_NAME_SUB] = "Donnez un nom à cet appareil. Il servira pour le réseau plus tard.",
                    [W_NEXT] = "Suivant", [W_LOCK] = "Écran de verrouillage",
                    [W_LOCK_SUB] = "Protéger l'appareil avec un écran de verrouillage ? Modifiable dans les Réglages.",
                    [W_LOCK_EN] = "Activer le verrouillage", [W_CONT] = "Continuer"},
    [OS_LANG_DE] = {[W_LANG] = "Sprache", [W_NAME] = "Gerätename",
                    [W_NAME_SUB] = "Gib diesem Gerät einen Namen. Er wird später im Netzwerk verwendet.",
                    [W_NEXT] = "Weiter", [W_LOCK] = "Sperrbildschirm",
                    [W_LOCK_SUB] = "Gerät mit einem Sperrbildschirm schützen? Änderbar in den Einstellungen.",
                    [W_LOCK_EN] = "Sperre aktivieren", [W_CONT] = "Weiter"},
    [OS_LANG_IT] = {[W_LANG] = "Lingua", [W_NAME] = "Nome dispositivo",
                    [W_NAME_SUB] = "Dai un nome a questo dispositivo. Servirà per la rete più avanti.",
                    [W_NEXT] = "Avanti", [W_LOCK] = "Schermata di blocco",
                    [W_LOCK_SUB] = "Proteggere il dispositivo con una schermata di blocco? Modificabile nelle Impostazioni.",
                    [W_LOCK_EN] = "Attiva blocco", [W_CONT] = "Continua"},
    [OS_LANG_PT] = {[W_LANG] = "Idioma", [W_NAME] = "Nome do dispositivo",
                    [W_NAME_SUB] = "Dê um nome a este dispositivo. Será usado na rede mais tarde.",
                    [W_NEXT] = "Seguinte", [W_LOCK] = "Ecrã de bloqueio",
                    [W_LOCK_SUB] = "Proteger o dispositivo com um ecrã de bloqueio? Pode alterar nas Definições.",
                    [W_LOCK_EN] = "Ativar bloqueio", [W_CONT] = "Continuar"},
};
static const char *W(int id)
{
    const char *s = WSTR[os_i18n_lang()][id];
    return s ? s : WSTR[OS_LANG_EN][id];
}

static char        s_name[32] = DEFAULT_NAME;
static bool        s_lock_enabled;
static void      (*s_done)(void);
static lv_obj_t   *s_name_ta;
static lv_obj_t   *s_lock_sw;

/* --- persistence --- */

static bool first_boot_done(void)
{
    nvs_handle_t h;
    int32_t v = 0;
    if (nvs_open("setup", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, "done", &v);
        nvs_close(h);
    }
    return v != 0;
}

static void load_prefs(void)
{
    nvs_handle_t h;
    if (nvs_open("setup", NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_name);
        nvs_get_str(h, "name", s_name, &len);
        int32_t l = 0;
        nvs_get_i32(h, "lock", &l);
        s_lock_enabled = l != 0;
        nvs_close(h);
    }
}

static void save_prefs(void)
{
    nvs_handle_t h;
    if (nvs_open("setup", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "name", s_name);
        nvs_set_i32(h, "lock", s_lock_enabled ? 1 : 0);
        nvs_set_i32(h, "done", 1);
        nvs_commit(h);
        nvs_close(h);
    }
}

const char *os_setup_device_name(void) { return s_name; }

void os_setup_set_device_name(const char *name)
{
    if (!name || !name[0]) return;
    strlcpy(s_name, name, sizeof(s_name));
    nvs_handle_t h;
    if (nvs_open("setup", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "name", s_name);
        nvs_commit(h);
        nvs_close(h);
    }
}
bool os_setup_lock_enabled(void) { return s_lock_enabled; }

/* --- small UI helpers --- */

static lv_obj_t *page(lv_flex_align_t main_align)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0b0e12), LV_PART_MAIN);
    lv_obj_set_style_pad_all(scr, 22, LV_PART_MAIN);
    lv_obj_set_style_pad_row(scr, 12, LV_PART_MAIN);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(scr, main_align, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return scr;
}

static void title(lv_obj_t *p, const char *text)
{
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_text_font(l, &aether_font_16, LV_PART_MAIN);
}

static void subtitle(lv_obj_t *p, const char *text)
{
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
}

static lv_obj_t *primary_button(lv_obj_t *p, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    return b;
}

/* --- step 3: lock screen choice --- */

static void lock_continue_cb(lv_event_t *e)
{
    (void)e;
    s_lock_enabled = lv_obj_has_state(s_lock_sw, LV_STATE_CHECKED);
    save_prefs();
    if (s_done) s_done();  /* hands the screen to the shell */
}

static void show_lock(void)
{
    lv_obj_t *scr = page(LV_FLEX_ALIGN_START);
    title(scr, W(W_LOCK));
    subtitle(scr, W(W_LOCK_SUB));

    lv_obj_t *row = lv_obj_create(scr);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(row, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *rl = lv_label_create(row);
    lv_label_set_text(rl, W(W_LOCK_EN));
    lv_obj_set_style_text_color(rl, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    s_lock_sw = lv_switch_create(row);

    primary_button(scr, W(W_CONT), lock_continue_cb);
}

/* --- step 2: device name --- */

static void name_next_cb(lv_event_t *e)
{
    (void)e;
    const char *txt = lv_textarea_get_text(s_name_ta);
    if (txt != NULL && txt[0] != '\0') strlcpy(s_name, txt, sizeof(s_name));
    show_lock();
}

static void show_name(void)
{
    lv_obj_t *scr = page(LV_FLEX_ALIGN_START);
    title(scr, W(W_NAME));
    subtitle(scr, W(W_NAME_SUB));

    s_name_ta = lv_textarea_create(scr);
    lv_obj_set_width(s_name_ta, LV_PCT(100));
    lv_textarea_set_one_line(s_name_ta, true);
    lv_textarea_set_text(s_name_ta, s_name);
    os_input_bind(s_name_ta);

    primary_button(scr, W(W_NEXT), name_next_cb);
}

/* --- step 1: language --- */

static void lang_cb(lv_event_t *e)
{
    os_lang_t lang = (os_lang_t)(uintptr_t)lv_event_get_user_data(e);
    os_i18n_set_lang(lang);  /* no restart at first boot — UI not built yet */
    show_name();
}

static void show_language(void)
{
    lv_obj_t *scr = page(LV_FLEX_ALIGN_START);
    title(scr, W(W_LANG));
    for (int i = 0; i < OS_LANG_COUNT; i++) {
        lv_obj_t *b = lv_button_create(scr);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_set_style_bg_color(b, lv_color_hex(0x161b22), LV_PART_MAIN);
        lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
        lv_obj_add_event_cb(b, lang_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, OS_LANG_LABELS[i]);
        lv_obj_set_style_text_color(l, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    }
}

/* --- splash: the Aether mark, drawn as pure shapes (rings + a monoline Æ)
 *     so it needs no font/text glyph on the device. Coords are in a 120x120 box. */

static lv_obj_t *logo_ring(lv_obj_t *p, int d, lv_opa_t opa)
{
    lv_obj_t *r = lv_obj_create(p);
    lv_obj_set_size(r, d, d);
    lv_obj_center(r);
    lv_obj_set_style_radius(r, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 4, LV_PART_MAIN);
    lv_obj_set_style_border_color(r, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_set_style_border_opa(r, opa, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(r, 0, LV_PART_MAIN);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return r;
}

/* Æ as four monoline strokes: the A leg + shared stem, then the E's three bars
 * (its middle bar doubles as the A crossbar). */
static const lv_point_precise_t AE_A[]   = {{46, 80}, {58, 42}, {58, 80}};
static const lv_point_precise_t AE_TOP[] = {{58, 42}, {74, 42}};
static const lv_point_precise_t AE_MID[] = {{51, 61}, {72, 61}};
static const lv_point_precise_t AE_BOT[] = {{58, 80}, {74, 80}};

static void logo_stroke(lv_obj_t *p, const lv_point_precise_t *pts, uint32_t n)
{
    lv_obj_t *l = lv_line_create(p);
    lv_line_set_points(l, pts, n);
    lv_obj_set_pos(l, 0, 0);
    lv_obj_set_style_line_width(l, 4, LV_PART_MAIN);
    lv_obj_set_style_line_color(l, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_set_style_line_rounded(l, true, LV_PART_MAIN);
}

static void build_logo(lv_obj_t *parent)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_size(box, 120, 120);
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(box, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(box, 0, LV_PART_MAIN);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    logo_ring(box, 104, 77);
    logo_ring(box, 80, 140);
    logo_ring(box, 56, 230);
    logo_stroke(box, AE_A, 3);
    logo_stroke(box, AE_TOP, 2);
    logo_stroke(box, AE_MID, 2);
    logo_stroke(box, AE_BOT, 2);
}

static void splash_done_cb(lv_timer_t *t)
{
    lv_timer_delete(t);
    if (first_boot_done()) {
        load_prefs();
        if (s_done) s_done();
    } else {
        show_language();
    }
}

void os_setup_start(void (*done)(void))
{
    s_done = done;

    /* Built from the caller's task, so guard the LVGL access. */
    os_ui_lock();
    lv_obj_t *scr = page(LV_FLEX_ALIGN_CENTER);

    build_logo(scr);

    lv_obj_t *name = lv_label_create(scr);
    lv_label_set_text(name, "Aether");
    lv_obj_set_style_text_color(name, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_text_font(name, &aether_display_28, LV_PART_MAIN);

    lv_obj_t *spin = lv_spinner_create(scr);
    lv_obj_set_size(spin, 52, 52);   /* 28 was lost on a 540 px-wide panel */
    lv_spinner_set_anim_params(spin, 900, 200);

    lv_timer_create(splash_done_cb, SPLASH_MS, NULL);
    os_ui_unlock();
}
