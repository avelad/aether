#include "os_busy.h"

#include <string.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "lvgl.h"
#include "os_fmt.h"
#include "os_palette.h"
#include "os_power.h"

/* One curtain, and everything it owns. NULL is the whole of "not busy": the
 * root is deleted on the way out and its children go with it, so there is no
 * second flag that can disagree with what is on the panel. */
static lv_obj_t *s_root;
static lv_obj_t *s_icon;
static lv_obj_t *s_title;
static lv_obj_t *s_detail;
static lv_obj_t *s_pct;
static lv_obj_t *s_bar;
static lv_obj_t *s_warn;

/* Swallowed, not ignored. A curtain that merely covered the screen would let
 * LVGL's gesture recogniser hand a swipe to the rails underneath -- so this
 * object is clickable, which makes it the hit-test winner for every press, and
 * it does nothing with what it catches. */
static void eat_cb(lv_event_t *e)
{
    (void)e;
}

void os_busy_begin(const char *icon, const char *title, const char *warning)
{
    if (s_root) {                       /* already up: relabel, do not rebuild */
        lv_label_set_long_mode(s_detail, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_hidden(s_pct, false);
        lv_obj_set_hidden(s_bar, false);
        if (icon) {
            lv_label_set_text(s_icon, icon);
        }
        if (title) {
            lv_label_set_text(s_title, title);
        }
        if (warning) {
            lv_label_set_text(s_warn, warning);
        }
        return;
    }

    /* THE SCREEN STAYS ON. The warning is the point of this screen, and a
     * device that blanks halfway through a firmware write is a device somebody
     * reasonably assumes has finished. */
    os_power_wake_lock();
    os_power_wake();

    s_root = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_root);
    lv_obj_set_size(s_root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_root, lv_color_hex(OS_C_WELL), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_clickable(s_root, true);
    lv_obj_add_event_cb(s_root, eat_cb, LV_EVENT_ALL, NULL);
    /* THE FONT, ON THE ROOT EVERYTHING DESCENDS FROM. Nothing on the top layer
     * inherits the theme's, and forgetting it is how "PIN (6 dígitos)" once
     * drew as "PIN (6 d□gitos)" -- APP-PATTERN §3, the trap that landed five
     * times before os_modal was written to make it unforgettable. */
    lv_obj_set_style_text_font(s_root, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(s_root, 48, LV_PART_MAIN);   /* §6: `l`, 24 dp */

    s_icon = lv_label_create(s_root);
    lv_label_set_text(s_icon, icon ? icon : AETHER_SYM_COPROC);
    lv_obj_set_style_text_font(s_icon, &aether_icons_40, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_icon, lv_color_hex(OS_C_WARN), LV_PART_MAIN);

    s_title = lv_label_create(s_root);
    lv_label_set_text(s_title, title ? title : "");
    lv_label_set_long_mode(s_title, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_title, LV_PCT(100));
    lv_obj_set_style_text_align(s_title, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_title, &aether_font_32, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_title, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_obj_set_style_margin_top(s_title, 48, LV_PART_MAIN);

    s_detail = lv_label_create(s_root);
    lv_label_set_text(s_detail, "");
    lv_label_set_long_mode(s_detail, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(s_detail, LV_PCT(100));
    lv_obj_set_style_text_align(s_detail, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_detail, lv_color_hex(OS_C_FAINT), LV_PART_MAIN);
    lv_obj_set_style_margin_top(s_detail, 12, LV_PART_MAIN);

    /* aether_font_32 and not the display face: that one is a deliberate subset
     * of digits and compass points, and it has no per-cent sign. */
    s_pct = lv_label_create(s_root);
    lv_label_set_text(s_pct, "");
    lv_obj_set_style_text_font(s_pct, &aether_font_32, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_pct, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_obj_set_style_margin_top(s_pct, 48, LV_PART_MAIN);

    s_bar = lv_bar_create(s_root);
    lv_obj_set_width(s_bar, LV_PCT(100));
    lv_obj_set_height(s_bar, 16);
    lv_bar_set_range(s_bar, 0, 100);
    lv_bar_set_value(s_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_margin_top(s_bar, 32, LV_PART_MAIN);

    s_warn = lv_label_create(s_root);
    lv_label_set_text(s_warn, warning ? warning : "");
    lv_label_set_long_mode(s_warn, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_warn, LV_PCT(100));
    lv_obj_set_style_text_align(s_warn, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_warn, lv_color_hex(OS_C_WARN), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_warn, lv_color_hex(OS_C_WARN_DIM), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_warn, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_warn, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_warn, 24, LV_PART_MAIN);
    lv_obj_set_style_margin_top(s_warn, 64, LV_PART_MAIN);
    if (!warning) {
        lv_obj_set_hidden(s_warn, true);
    }
}

void os_busy_progress(int pct, const char *detail)
{
    if (!s_root) {
        return;
    }
    if (detail) {
        lv_label_set_text(s_detail, detail);
    }
    if (pct >= 0) {
        if (pct > 100) {
            pct = 100;
        }
        lv_bar_set_value(s_bar, pct, LV_ANIM_OFF);
        char s[16];
        os_fmt_percent(s, sizeof s, pct, 0);
        lv_label_set_text(s_pct, s);
    } else {
        /* Unmeasurable rather than zero. The bar keeps whatever it reached, so
         * a stage with no percentage does not look like a transfer that has
         * gone backwards. */
        lv_label_set_text(s_pct, "");
    }
}

void os_busy_notice(const char *text)
{
    if (!s_root) {
        return;
    }
    lv_label_set_long_mode(s_detail, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(s_detail, text);
    lv_obj_set_hidden(s_pct, true);
    lv_obj_set_hidden(s_bar, true);
}

void os_busy_end(void)
{
    if (!s_root) {
        return;
    }
    lv_obj_delete(s_root);
    s_root = s_icon = s_title = s_detail = s_pct = s_bar = s_warn = NULL;
    os_power_wake_unlock();
}

bool os_busy_active(void)
{
    return s_root != NULL;
}
