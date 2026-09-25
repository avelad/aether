#include "os_list.h"

#include <stdlib.h>

#include "os_i18n.h"
#include "os_metrics.h"

#define DEFAULT_PAGE 60

static const char *const MORE[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "Show more",
    [OS_LANG_ES] = "Mostrar más",
    [OS_LANG_FR] = "Afficher plus",
    [OS_LANG_DE] = "Mehr anzeigen",
    [OS_LANG_IT] = "Mostra altro",
    [OS_LANG_PT] = "Mostrar mais",
};

typedef struct {
    int             total;
    int             shown;
    int             page;
    os_list_row_cb  row;
    void           *user;
} list_state_t;

static void render(lv_obj_t *list);

static void free_state_cb(lv_event_t *e)
{
    free(lv_event_get_user_data(e));
}

static void more_cb(lv_event_t *e)
{
    lv_obj_t *list = (lv_obj_t *)lv_event_get_user_data(e);
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st) return;
    st->shown += st->page;
    render(list);
}

static void render(lv_obj_t *list)
{
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st || !st->row) return;

    lv_obj_clean(list);

    int upto = st->total < st->shown ? st->total : st->shown;
    for (int i = 0; i < upto; i++) st->row(list, i, st->user);

    if (st->total > upto) {
        lv_obj_t *more = lv_button_create(list);
        lv_obj_set_width(more, LV_PCT(100));
        lv_obj_set_style_bg_color(more, lv_color_hex(0x21262d), LV_PART_MAIN);
        lv_obj_set_style_radius(more, 10, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(more, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(more, more_cb, LV_EVENT_CLICKED, list);
        lv_obj_t *l = lv_label_create(more);
        const char *txt = MORE[os_i18n_lang()] ? MORE[os_i18n_lang()] : MORE[OS_LANG_EN];
        lv_label_set_text_fmt(l, "%s  (%d/%d)", txt, upto, st->total);
        lv_obj_center(l);
    }
}

lv_obj_t *os_list_create(lv_obj_t *parent)
{
    lv_obj_t *list = lv_obj_create(parent);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(list, 0, LV_PART_MAIN);
    os_corner_list_end(list, 0);
    lv_obj_set_style_pad_row(list, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);

    list_state_t *st = calloc(1, sizeof(list_state_t));
    if (st) {
        st->page = DEFAULT_PAGE;
        lv_obj_set_user_data(list, st);
        lv_obj_add_event_cb(list, free_state_cb, LV_EVENT_DELETE, st);
    }
    return list;
}

void os_list_set(lv_obj_t *list, int total, os_list_row_cb row, void *user)
{
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st) return;
    st->total = total;
    st->row = row;
    st->user = user;
    st->shown = st->page;
    render(list);
}

void os_list_update(lv_obj_t *list, int total, os_list_row_cb row, void *user)
{
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st) return;
    const int32_t y = lv_obj_get_scroll_y(list);
    st->total = total;
    st->row = row;
    st->user = user;
    if (st->shown < st->page) st->shown = st->page;
    render(list);
    lv_obj_update_layout(list);
    lv_obj_scroll_to_y(list, y, LV_ANIM_OFF);
}

void os_list_refresh(lv_obj_t *list)
{
    list_state_t *st = lv_obj_get_user_data(list);
    if (!st) return;
    if (st->shown < st->page) st->shown = st->page;
    render(list);
}

void os_list_set_page_size(lv_obj_t *list, int rows)
{
    list_state_t *st = lv_obj_get_user_data(list);
    if (st && rows > 0) st->page = rows;
}
