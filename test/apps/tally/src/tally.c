/* Tally: counts, and remembers the count. The app of docs/sdk/first-app.md. */
#include <stdint.h>

#include "aether/app.h"
#include "aether_font.h"
#include "os_appdata.h"
#include "os_box.h"
#include "os_button.h"
#include "os_confirm.h"
#include "os_i18n.h"
#include "os_label.h"
#include "os_metrics.h"
#include "os_palette.h"

#include "tally_i18n_T.inc" /* made from i18n/T/ */

#define C_ACCENT 0x2dd4bf

static int32_t s_count;
static lv_obj_t *s_number;

static const char *T(int id)
{
    const char *text = T_STR[os_i18n_lang()][id];
    return text ? text : T_STR[OS_LANG_EN][id];
}

static void set_count(int32_t count)
{
    s_count = count;
    lv_label_set_text_fmt(s_number, "%d", (int)count);
    os_appdata_write("count", &s_count, sizeof s_count);
}

static void add_cb(lv_event_t *e)
{
    (void)e;
    set_count(s_count + 1);
}

static void again_yes(void *arg)
{
    (void)arg;
    set_count(0);
}

static void again_cb(lv_event_t *e)
{
    (void)e;
    os_confirm(&(os_confirm_t){.question = T(T_AGAIN_ASK), .verb = OS_CONFIRM_CLEAR, .yes = again_yes});
}

static void on_create(lv_obj_t *root)
{
    if (os_appdata_read("count", &s_count, sizeof s_count) != sizeof s_count) {
        s_count = 0; /* the first time */
    }

    lv_obj_t *page = os_column(root, OS_TOUCH_GAP);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_all(page, OS_MARGIN, LV_PART_MAIN);

    lv_obj_t *middle = os_column(page, OS_TOUCH_GAP);
    lv_obj_set_flex_grow(middle, 1);
    lv_obj_set_flex_align(middle, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_number = os_label(middle, "", &aether_display_64, OS_C_TEXT);
    lv_label_set_text_fmt(s_number, "%d", (int)s_count);
    os_label(middle, T(T_TIMES), &aether_font_20, OS_C_DIM);

    os_button_main(page, T(T_ADD), C_ACCENT, add_cb, NULL);
    os_button(page, T(T_AGAIN), again_cb, NULL);
}

static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
};
AETHER_APP(APP)
