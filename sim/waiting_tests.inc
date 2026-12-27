/* The ring, the question before deleting, the long name, and a radio an app
 * borrowed (docs/COMPONENTS.md). */
#include "os_confirm.h"
#include "os_label.h"
#include "os_loading.h"

static int s_yes_calls;

static void waiting_yes(void *arg)
{
    s_yes_calls += *(int *)arg;
}

static void waiting_ms(uint32_t ms)
{
    const uint32_t t0 = lv_tick_get();
    while (lv_tick_elaps(t0) < ms) {
        settle(1);
    }
}

static void waiting_ring(lv_obj_t *root)
{
    lv_obj_t *ring = os_loading(root, OS_LOADING_LARGE, 0x3fb6e8);
    step("ring: hidden at first", lv_obj_get_style_opa(ring, LV_PART_MAIN) == LV_OPA_TRANSP);
    waiting_ms(600);
    const int32_t at = (int32_t)lv_arc_get_angle_start(ring);
    step("ring: there after its delay", lv_obj_get_style_opa(ring, LV_PART_MAIN) == LV_OPA_COVER);
    step("ring: no figure while it turns", !lv_label_get_text(lv_obj_get_child(ring, 0))[0]);
    waiting_ms(200);
    step("ring: it turns", (int32_t)lv_arc_get_angle_start(ring) != at);

    lv_obj_delete(ring);
    ring = os_loading(root, OS_LOADING_LARGE, 0x3fb6e8);
    step("ring: rebuilt, it does not blink", lv_obj_get_style_opa(ring, LV_PART_MAIN) == LV_OPA_COVER);

    os_loading_set(ring, 41);
    step("ring: it fills",
        (int32_t)lv_arc_get_angle_start(ring) == 0 && (int32_t)lv_arc_get_angle_end(ring) == 147);
    step("ring: with its figure", !strncmp(lv_label_get_text(lv_obj_get_child(ring, 0)), "41", 2));
    os_loading_set(ring, 250);
    step("ring: never over a hundred", (int32_t)lv_arc_get_angle_end(ring) == 360);
    os_loading_set(ring, OS_LOADING_UNKNOWN);
    waiting_ms(200);
    step("ring: and turns again", !lv_label_get_text(lv_obj_get_child(ring, 0))[0]);
    os_loading_set(NULL, 3);
    lv_obj_delete(ring);
}

static void waiting_confirm(void)
{
    static int one = 1;
    const os_confirm_t q = {.question = "¿Borrar?", .name = "Casa", .yes = waiting_yes, .arg = &one};
    s_yes_calls = 0;
    os_confirm(&q);
    settle(20);
    step("confirm: names it and warns", says("Casa") && says("No se puede deshacer"));
    step("confirm: cancel does nothing", click_text("Cancelar") && !os_modal_is_open() && !s_yes_calls);
    os_confirm(&q);
    settle(20);
    os_modal_close();
    step("confirm: closing it is a no", !s_yes_calls);
    os_confirm(&q);
    settle(20);
    step("confirm: the red button, once", click_text("Borrar") && !os_modal_is_open() && s_yes_calls == 1);
}

static bool waiting_moves(lv_obj_t *root, const char *name)
{
    lv_obj_t *l = lv_label_create(root);
    lv_obj_set_width(l, 200);
    lv_label_set_text(l, name);
    os_label_scroll(l);
    lv_obj_update_layout(l);
    const bool moves = lv_anim_get(l, NULL) != NULL;
    lv_obj_delete(l);
    return moves;
}

static void waiting_radio(void)
{
    os_radio_set(OS_RADIO_WIFI, true);
    os_radio_pause(OS_RADIO_WIFI);
    step("radio: borrowed, it is off", !os_radio_on(OS_RADIO_WIFI));
    os_radio_resume();
    step("radio: it comes back by itself", os_radio_on(OS_RADIO_WIFI));
    os_radio_pause(OS_RADIO_WIFI);
    os_radio_set(OS_RADIO_WIFI, false);
    os_radio_resume();
    step("radio: turned off by hand meanwhile, it stays off", !os_radio_on(OS_RADIO_WIFI));
    os_radio_pause(OS_RADIO_WIFI);
    os_radio_resume();
    step("radio: one that was off is not turned on", !os_radio_on(OS_RADIO_WIFI));
}

static int run_waiting_test(void)
{
    s_story_fail = 0;
    for (int f = 0; f < 3000 && !os_app_count(); f++) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    os_i18n_set_lang(OS_LANG_ES);
    os_app_open("notes");
    settle(40);
    lv_obj_t *root = lv_screen_active();
    waiting_ms(400); /* the start-up screen has a ring too */
    waiting_ring(root);
    waiting_confirm();
    step("name: a long one moves", waiting_moves(root, "Una red con un nombre larguísimo de verdad"));
    step("name: a short one stays", !waiting_moves(root, "Casa"));
    waiting_radio();
    printf("waiting: %s\n", s_story_fail ? "FAIL" : "ok");
    return s_story_fail ? 1 : 0;
}
