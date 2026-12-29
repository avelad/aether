/*
 * Settings › Storage, "Access over USB": whether a computer on the cable has to
 * be allowed on the screen before it reaches the card (docs/FILE-SERVICE.md §1).
 */
#include "os_filesvc.h"
#include "os_palette.h"
#include "os_switch.h"
#include "settings_internal.h"

static void ask_cb(lv_event_t *e)
{
    os_filesvc_set_usb_ask(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}

void settings_filesvc_section(lv_obj_t *root)
{
    settings_group_head(root, settings_d(D_USB_ACCESS));
    lv_obj_t *row = settings_row(settings_card(root), settings_d(D_USB_ASK));
    os_switch_in(row, os_filesvc_usb_ask(), OS_C_BLUE, ask_cb, NULL);
    settings_hint(root, settings_d(D_USB_ASK_NOTE));
}
