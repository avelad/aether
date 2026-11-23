/* UI expectations are the approved V2 screen specification, not driver
 * output. The fixture describes device/link/DHCP transitions independently. */
#include "svc_net_usb.h"
#include "../components/app_settings/settings_internal.h"

static lv_obj_t *usb_test_switch(const char *label)
{
    lv_obj_t *text = find_by_text(lv_screen_active(), label);
    if (!text) {
        return NULL;
    }
    lv_obj_t *row = lv_obj_get_parent(text);
    for (unsigned i = 0; i < lv_obj_get_child_count(row); ++i) {
        lv_obj_t *child = lv_obj_get_child(row, i);
        if (lv_obj_check_type(child, &lv_switch_class)) {
            return child;
        }
    }
    return NULL;
}
static int run_usb_test(void)
{
    for (int i = 0; i < 3000 && !os_app_count(); ++i) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    s_story_fail = 0;
    os_i18n_set_lang(OS_LANG_EN);
    os_app_open("settings");
    settle(80);
    const os_view_t view = {.on_create = settings_eth_detail};
    os_view_push(&view);
    settle(80);
    const bool v2 = board_info()->target == BOARD_TARGET_T_DISPLAY_P4_V2;
    step("USB power controls exist on V2 alone",
        (find_by_text(lv_screen_active(), "USB power") != NULL) == v2);
    if (v2) {
        const char *fixtures[] = {"starting", "missing", "no-link", "dhcp", "connected", "error"};
        const char *expected[] = {
            "Starting…", "Device not detected", "No cable", "Obtaining IP", "Connected", "Error"};
        for (int rotation = 0; rotation <= 90; rotation += 90) {
            os_ui_set_rotation_mode(rotation);
            settle(80);
            for (unsigned i = 0; i < 6; ++i) {
                setenv("AETHER_USB_STATE", fixtures[i], 1);
                settle(600);
                step(expected[i], find_by_text(lv_screen_active(), expected[i]) != NULL);
                const bool address = find_by_text(lv_screen_active(), "192.0.2.10") != NULL;
                step("DHCP address follows the usable connection", address == (i == 4));
                const char *shots = getenv("AETHER_USB_SHOTS");
                if (shots) {
                    char path[512];
                    snprintf(path, sizeof path, "%s/v2-%s-%d-%s.bmp", shots,
                        getenv("AETHER_PANEL") ? getenv("AETHER_PANEL") : "amoled", rotation, fixtures[i]);
                    step("USB screenshot saved", os_ui_sim_screenshot(path));
                }
            }
            setenv("AETHER_USB_STATE", "connected", 1);
            settle(600);
            lv_obj_t *sw = usb_test_switch("USB power");
            step("Type-A switch found", sw != NULL);
            if (sw) {
                lv_obj_scroll_to_view_recursive(sw, LV_ANIM_OFF);
                settle(80);
                lv_area_t bounds;
                lv_obj_get_coords(sw, &bounds);
                tap((bounds.x1 + bounds.x2) / 2, (bounds.y1 + bounds.y2) / 2, 600);
                step("pointer enables Type-A power", svc_net_usb_power_enabled());
                step("applied Type-A state is visible", find_by_text(lv_screen_active(), "On") != NULL);
                lv_obj_scroll_to_view_recursive(lv_obj_get_parent(lv_obj_get_parent(sw)), LV_ANIM_OFF);
                settle(80);
                const char *shots = getenv("AETHER_USB_SHOTS");
                if (shots) {
                    char path[512];
                    snprintf(path, sizeof path, "%s/v2-%s-%d-type-a.bmp", shots,
                        getenv("AETHER_PANEL") ? getenv("AETHER_PANEL") : "amoled", rotation);
                    step("Type-A control screenshot saved", os_ui_sim_screenshot(path));
                }
                svc_net_eth_enable(false);
                settle(600);
                net_usb_status_t status;
                svc_net_usb_status(&status);
                step("Ethernet off preserves Type-A power",
                    status.type_a_powered && status.phase == NET_USB_OFF);
                svc_net_eth_enable(true);
                lv_obj_t *label = find_by_text(lv_screen_active(), "USB power");
                lv_obj_get_coords(label, &bounds);
                tap((bounds.x1 + bounds.x2) / 2, (bounds.y1 + bounds.y2) / 2, 600);
                step("label tap disables Type-A power", !svc_net_usb_power_enabled());
                net_status_t net;
                step("Type-A off preserves Ethernet", svc_net_eth_status(&net) && net.connected);
            }
        }
        for (int lang = 0; lang < OS_LANG_COUNT; ++lang) {
            os_i18n_set_lang((os_lang_t)lang);
            while (os_view_depth() > 1) {
                os_view_pop();
            }
            os_view_push(&view);
            settle(100);
            const int before = s_audit_bad;
            audit_obj(lv_screen_active(), "settings-usb", "all");
            step("USB translations have no missing glyphs", s_audit_bad == before);
            if (lang == OS_LANG_ES && getenv("AETHER_USB_SHOTS")) {
                lv_obj_t *power_switch = usb_test_switch("Alimentación USB");
                if (power_switch) {
                    lv_obj_scroll_to_view_recursive(
                        lv_obj_get_parent(lv_obj_get_parent(power_switch)), LV_ANIM_OFF);
                    settle(80);
                }
                char path[512];
                snprintf(path, sizeof path, "%s/v2-%s-es.bmp", getenv("AETHER_USB_SHOTS"),
                    getenv("AETHER_PANEL") ? getenv("AETHER_PANEL") : "amoled");
                step("Spanish screenshot saved", os_ui_sim_screenshot(path));
            }
        }
    }
    printf("USB UI: %d failed\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
