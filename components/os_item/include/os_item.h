/*
 * os_item — a row of a list: an icon, a name, one dim line under it, and
 * whatever the app puts at the right.
 *
 * Rows are parted by a line, not boxed, so that a long list shows more of them
 * and is skimmed. A card (os_card) is for a block of figures, not for a row.
 *
 *     lv_obj_t *r = os_item(list, &(os_item_t){.icon = AETHER_SYM_PERSON,
 *         .title = name, .note = org, .clicked = open_cb, .user_data = id});
 *     os_signal_set(os_signal_create(r), OS_SIGNAL_BLE, rssi);
 *     os_item_arrow(r);
 *
 * It is OS_ROW_MIN high, whole, so os_list can virtualise it.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *icon;      /* AETHER_SYM_x; NULL for none */
    uint32_t tint;         /* the icon's colour; 0 is OS_C_DIM */
    const char *title;     /* moves sideways when it does not fit */
    const char *note;      /* cut when it does not fit; NULL for none, "" to fill it later */
    bool chosen;           /* the one in use: lit */
    lv_event_cb_t clicked; /* NULL: the row only tells */
    lv_event_cb_t deleted; /* swiped aside it shows a red button, and this is its tap; NULL: no swipe */
    void *user_data;       /* for both */
} os_item_t;

/* Returns the row, laid out from left to right: what is created in it goes to its
 * right end. An object moved to index 0 stands in for the icon. */
lv_obj_t *os_item(lv_obj_t *parent, const os_item_t *item);

/* It leads to another screen. Last, after what else the row holds. */
void os_item_arrow(lv_obj_t *row);

/* A column at the row's right end, for what is stacked there: a signal over a
 * word, a figure over another. */
lv_obj_t *os_item_side(lv_obj_t *row);

/* One more dim line, for a row that needs three. It then grows with its lines. */
lv_obj_t *os_item_more(lv_obj_t *row, const char *text);

/* The labels, for a row that is kept up to date. */
lv_obj_t *os_item_title(lv_obj_t *row);
lv_obj_t *os_item_note(lv_obj_t *row);

#ifdef __cplusplus
}
#endif
