#include "aether_font.h"
#include "os_setup.h"

#include <string.h>

#include "lvgl.h"
#include "nvs.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_magcal.h"
#include "os_ui.h"

#define DEFAULT_NAME "Aether-P4"
#define SPLASH_MS    1300

/* This wizard owns its strings; steps after the language pick show in that
 * language (os_i18n_lang() is set the moment a language is chosen). */
#include "os_setup_i18n_W.inc"


static const char *W(int id)
{
    const char *s = W_STR[os_i18n_lang()][id];
    return s ? s : W_STR[OS_LANG_EN][id];
}

static char        s_name[32] = DEFAULT_NAME;
static void      (*s_done)(void);
static lv_obj_t   *s_name_ta;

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
        nvs_close(h);
    }
}

static void save_prefs(void)
{
    nvs_handle_t h;
    if (nvs_open("setup", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "name", s_name);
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

/* --- small UI helpers --- */

static lv_obj_t *page(lv_flex_align_t main_align)
{
    lv_obj_t *scr = lv_screen_active();
    os_input_set_view(scr);
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0b0e12), LV_PART_MAIN);
    lv_obj_set_style_pad_all(scr, 22, LV_PART_MAIN);
    /* The wizard has no status bar to hide the V1 TFT's camera hole behind,
     * and its title is centred right under it. */
    if (os_ui_cutout_top() > 0)
        lv_obj_set_style_pad_top(scr, os_ui_cutout_top(), LV_PART_MAIN);
    lv_obj_set_style_pad_row(scr, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(scr, false);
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
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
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

/* --- step 3: what the lock screen is ---
 *
 * It used to ask whether to have one. It does not any more: a device carried
 * in a pocket that wakes straight into whatever app was open is the wrong
 * default, and making it optional turned "is this locked" into a question with
 * three answers. So the step tells rather than asks -- and says where the PIN
 * lives, which is the part that IS a choice. */

/* --- last step: calibrate the compass ---
 *
 * IT BELONGS HERE, not behind a button in the Compass. Before this, the app
 * opened on a heading that pointed at the wrong wall and stayed that way until
 * somebody found the calibrate button and knew what it was for -- so the first
 * impression of the compass was that it was broken. Doing it once at setup
 * means the app is simply right the first time it is opened.
 *
 * Skippable, and skipped silently if the hardware has no magnetometer: this is
 * the last thing between a new device and its home screen, and nothing here is
 * worth trapping somebody in. Settings offers it again whenever it drifts. */
static void finish_setup(void)
{
    save_prefs();
    if (s_done) s_done();  /* hands the screen to the shell */
}

static void lock_continue_cb(lv_event_t *e)
{
    (void)e;
    /* HAND THE SCREEN OVER FIRST, THEN OFFER THE CALIBRATION ON TOP OF IT.
     *
     * The obvious order -- calibrate, and finish setup when it returns -- makes
     * the shell's very existence depend on a modal completing. Anything that
     * stops that modal appearing or closing leaves a new device on a black
     * screen with no way forward and nothing in the log, which is the worst
     * failure this wizard could have and is not worth one saved frame.
     *
     * Finishing first also puts the card over a real home screen, so skipping
     * lands somewhere rather than nowhere. */
    finish_setup();
    if (!os_magcal_is_calibrated()) os_magcal_open(NULL, true);
}

static void show_lock(void)
{
    lv_obj_t *scr = page(LV_FLEX_ALIGN_START);
    title(scr, W(W_LOCK));
    subtitle(scr, W(W_LOCK_SUB));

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
    os_input_set_autocap(s_name_ta, true);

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
    lv_obj_set_scrollable(r, false);
    lv_obj_set_clickable(r, false);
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
    lv_obj_set_scrollable(box, false);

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
