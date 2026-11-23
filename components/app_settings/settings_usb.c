/* Compiled only for V2; its separate translation table never enters V1/AIR. */
#include "settings_internal.h"
#include "settings_usb.h"
#include <string.h>
#include "board.h"
#include "svc_net_usb.h"
#include "app_settings_i18n_U.inc"

static lv_obj_t *s_power;
static lv_timer_t *s_timer;
static const char *usb_text(int id)
{
    const char *s = U_STR[os_i18n_lang()][id];
    return s ? s : U_STR[OS_LANG_EN][id];
}
bool settings_usb_supported(void)
{
    return board_info()->target == BOARD_TARGET_T_DISPLAY_P4_V2;
}
const char *settings_usb_eth_note(void)
{
    return usb_text(U_ETH_NOTE);
}
const char *settings_usb_eth_off_note(void)
{
    return usb_text(U_ETH_OFF_NOTE);
}
const char *settings_usb_eth_state(void)
{
    net_usb_status_t status;
    svc_net_usb_status(&status);
    switch (status.phase) {
    case NET_USB_STARTING:
        return usb_text(U_STARTING);
    case NET_USB_NO_DEVICE:
        return usb_text(U_NO_DEVICE);
    case NET_USB_NO_LINK:
        return usb_text(U_NO_LINK);
    case NET_USB_DHCP:
        return usb_text(U_DHCP);
    case NET_USB_CONNECTED:
        return usb_text(U_CONNECTED);
    case NET_USB_ERROR:
        return usb_text(U_ERROR);
    default:
        return usb_text(U_OFF);
    }
}
static int read_power(void)
{
    return svc_net_usb_power_enabled();
}
static void power_cb(lv_event_t *e)
{
    svc_net_usb_power_enable(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void power_row_cb(lv_event_t *event)
{
    lv_obj_t *sw = lv_event_get_user_data(event);
    const bool on = !svc_net_usb_power_enabled();
    if (on) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    } else {
        lv_obj_remove_state(sw, LV_STATE_CHECKED);
    }
    svc_net_usb_power_enable(on);
}
static void power_tick(lv_timer_t *timer)
{
    (void)timer;
    net_usb_status_t status;
    svc_net_usb_status(&status);
    int id;
    if (status.power_failed) {
        id = U_ERROR;
    } else if (!status.power_known || status.type_a_requested != status.type_a_powered) {
        id = U_STARTING;
    } else if (status.type_a_powered) {
        id = U_ON;
    } else {
        id = U_OFF;
    }
    const char *text = usb_text(id);
    if (s_power && strcmp(lv_label_get_text(s_power), text) != 0) {
        lv_label_set_text(s_power, text);
    }
}
static void power_gone(lv_event_t *event)
{
    (void)event;
    if (s_timer) {
        lv_timer_delete(s_timer);
    }
    s_timer = NULL;
    s_power = NULL;
}
void settings_usb_create(lv_obj_t *root)
{
    settings_group_head(root, usb_text(U_TYPE_A));
    lv_obj_t *card = settings_card(root);
    lv_obj_t *row = settings_row(card, usb_text(U_POWER));
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_add_event_cb(sw, power_cb, LV_EVENT_VALUE_CHANGED, NULL);
    /* The whole 96 px row is the touch target, including its label. Events
     * from the switch do not bubble, so a switch press toggles only once. */
    lv_obj_add_event_cb(row, power_row_cb, LV_EVENT_CLICKED, sw);
    settings_mirror_add(sw, MIRROR_SWITCH, read_power);
    s_power = settings_value_row(card, settings_d(D_VDB_STATE), "…");
    settings_hint(root, usb_text(U_POWER_NOTE));
    power_tick(NULL);
    s_timer = lv_timer_create(power_tick, 1000, NULL);
    lv_obj_add_event_cb(root, power_gone, LV_EVENT_DELETE, NULL);
}
