#include "os_copy.h"

#include "aether_font.h"
#include "os_clipboard.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_label.h"
#include "os_metrics.h"
#include "os_palette.h"

#include "os_copy_i18n_T.inc"

#define SHOWN_MS 1400
#define PAD_HOR  32
#define PAD_VER  16
#define BOTTOM   120 /* over the navigation bar */

static lv_obj_t *s_said;

static const char *T(int id)
{
    return T_STR[os_i18n_lang()][id];
}

static void said_gone(lv_event_t *e)
{
    (void)e;
    s_said = NULL;
}

void os_copy(const char *text)
{
    if (!text || !text[0]) {
        return;
    }
    os_clipboard_set(text);
    os_haptic_click();
    if (s_said) {
        lv_obj_delete(s_said);
    }
    s_said = os_label(lv_layer_top(), T(T_COPIED), &aether_font_26, OS_C_TEXT);
    lv_obj_set_style_bg_color(s_said, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_said, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_said, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_said, PAD_HOR, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_said, PAD_VER, LV_PART_MAIN);
    lv_obj_align(s_said, LV_ALIGN_BOTTOM_MID, 0, -BOTTOM);
    lv_obj_add_event_cb(s_said, said_gone, LV_EVENT_DELETE, NULL);
    lv_obj_delete_delayed(s_said, SHOWN_MS);
}

static void held(lv_event_t *e)
{
    os_copy(lv_label_get_text(lv_event_get_target_obj(e)));
}

void os_copy_on_hold(lv_obj_t *label)
{
    lv_obj_set_clickable(label, true);
    os_touch_exempt(label); /* read, and held by the few who want it elsewhere: not a button */
    lv_obj_add_event_cb(label, held, LV_EVENT_LONG_PRESSED, NULL);
}
