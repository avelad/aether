/*
 * Settings › Storage, "Access over USB": whether a computer on the cable has to
 * be allowed on the screen before it reaches the card (docs/FILE-SERVICE.md §1).
 */
#include "os_filesvc.h"
#include "settings_internal.h"

static void ask_cb(lv_event_t *e)
{
    os_filesvc_set_usb_ask(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}

/* The whole row is the touch target, its label included. The switch's own
 * events do not bubble, so pressing it toggles once. */
static void row_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_user_data(e);
    const bool ask = !lv_obj_has_state(sw, LV_STATE_CHECKED);
    lv_obj_set_state(sw, LV_STATE_CHECKED, ask);
    os_filesvc_set_usb_ask(ask);
}

void settings_filesvc_section(lv_obj_t *root)
{
    settings_group_head(root, settings_d(D_USB_ACCESS));
    lv_obj_t *row = settings_row(settings_card(root), settings_d(D_USB_ASK));
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_state(sw, LV_STATE_CHECKED, os_filesvc_usb_ask());
    lv_obj_add_event_cb(sw, ask_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(row, row_cb, LV_EVENT_CLICKED, sw);
    settings_hint(root, settings_d(D_USB_ASK_NOTE));
}
