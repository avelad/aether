/* Swipe deletion uses real pointer input and the production message store. */
#include "mesh_msgs.h"

static void mesh_test_swipe(lv_obj_t *front)
{
    lv_area_t a;
    lv_obj_get_coords(front, &a);
    int y = (a.y1 + a.y2) / 2;
    int x = a.x2 - 30;
    os_ui_sim_touch(x, y, true);
    settle(12);
    for (int i = 1; i <= 24; ++i) {
        os_ui_sim_touch(x - i * 8, y, true);
        settle(3);
    }
    os_ui_sim_touch(x - 192, y, false);
    settle(120);
}

static int run_meshtastic_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); ++f) settle(1);
    if (!os_app_count()) return 1;
    harness_unlock();
    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    mesh_msgs_clear();
    const mesh_conv_t ch = {.channel = 0};
    const mesh_conv_t dm = {.dm = true, .node = 0x12345678};
    mesh_msgs_add_rx(&ch, 0x11111111, 1, (uint32_t)time(NULL), 0, "Keep channel");
    mesh_msgs_add_rx(&dm, dm.node, 2, (uint32_t)time(NULL), 0, "Delete direct");
    step("seed conversations on card", mesh_msgs_save());
    os_app_open("meshtastic");
    settle(150);
    const char *tabs[] = {"All", "Direct"};
    for (int i = 0; i < 2; ++i) {
        if (i) {
            mesh_msgs_add_rx(&dm, dm.node, 3, (uint32_t)time(NULL), 0, "Delete direct");
            settle(450);
        }
        step("select conversation tab", click_text(tabs[i]));
        settle(100);
        lv_obj_t *label = find_by_text(lv_screen_active(), "Delete direct");
        step("direct conversation exists", label != NULL);
        if (!label) continue;
        lv_obj_t *front = lv_obj_get_parent(label);
        mesh_test_swipe(front);
        step("swiping only reveals deletion", mesh_msgs_count() == 2);
        step("swipe reveals trash", lv_obj_get_style_translate_x(front, LV_PART_MAIN) < 0);
        lv_obj_t *trash = lv_obj_get_child(lv_obj_get_parent(front), 0);
        lv_area_t a;
        lv_obj_get_coords(trash, &a);
        tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, 450);
        step("delete removes only direct messages", mesh_msgs_count() == 1 &&
             !mesh_msgs_at(0)->conv.dm);
        step("deleted direct disappears", find_by_text(lv_screen_active(), "Delete direct") == NULL);
    }
    click_text("All");
    settle(100);
    lv_obj_t *label = find_by_text(lv_screen_active(), "!11111111: Keep channel");
    step("channel remains", label != NULL);
    if (label) {
        lv_obj_t *front = lv_obj_get_parent(label);
        mesh_test_swipe(front);
        step("channel cannot reveal deletion", lv_obj_get_style_translate_x(front, LV_PART_MAIN) == 0);
        step("channel history remains", mesh_msgs_count() == 1);
    }
    mesh_msgs_save();
    mesh_msgs_clear();
    mesh_msgs_load((uint32_t)time(NULL));
    step("deletion survives reload", mesh_msgs_count() == 1 && !mesh_msgs_at(0)->conv.dm);
    printf("meshtastic: %d failures\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
