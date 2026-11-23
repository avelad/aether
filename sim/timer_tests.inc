/* Accepted timer layouts, explicit duration fixtures and real pointer actions.
 * Included from clocks_tests.inc so --test-clocks keeps one isolated contract. */
#include <SDL2/SDL.h>
static const char *const TIMER_START[] = {"Start", "Iniciar", "Démarrer", "Start", "Avvia", "Iniciar"};
static const char *const TIMER_PAUSE[] = {"Pause", "Pausar", "Pause", "Pause", "Pausa", "Pausa"};
static const char *const TIMER_RESUME[] = {
    "Resume", "Continuar", "Reprendre", "Weiter", "Riprendi", "Continuar"};
static const char *const TIMER_RUNNING[] = {
    "Running", "En marcha", "En cours", "Läuft", "In corso", "Em curso"};
static const char *const TIMER_PAUSED[] = {
    "Paused", "En pausa", "En pause", "Pausiert", "In pausa", "Em pausa"};
static const char *const TIMER_DONE[] = {
    "Time is up", "Tiempo terminado", "Temps écoulé", "Zeit abgelaufen", "Tempo scaduto", "Acabou o tempo"};
static const char *const TIMER_STOP[] = {"Stop", "Detener", "Arrêter", "Stopp", "Ferma", "Parar"};

/* Infinite rollers deliberately carry an oversized internal option label.
 * Their visible widget, every other label and every button must fit the view. */
static bool timer_fits(lv_obj_t *obj, lv_obj_t *viewport)
{
    if (!obj || lv_obj_is_hidden(obj)) {
        return true;
    }
    bool roller = lv_obj_check_type(obj, &lv_roller_class);
    if ((roller || lv_obj_check_type(obj, &lv_button_class) || lv_obj_check_type(obj, &lv_label_class) ||
            lv_obj_check_type(obj, &lv_arc_class)) &&
        !clocks_visible(obj, viewport)) {
        return false;
    }
    if (roller) {
        return true;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); i++) {
        if (!timer_fits(lv_obj_get_child(obj, i), viewport)) {
            return false;
        }
    }
    return true;
}

static void timer_geometry(lv_obj_t *root, const char *name)
{
    clocks_geometry(root, name);
    step("timer content and controls fit the full viewport", timer_fits(root, root));
}

static bool timer_set_duration(int hours, int minutes, int seconds)
{
    const int values[] = {hours, minutes, seconds};
    lv_obj_t *root = input_test_foreground();
    for (int i = 0; i < 3; i++) {
        lv_obj_t *roller = clocks_nth(root, &lv_roller_class, i);
        if (!roller) {
            return false;
        }
        lv_roller_set_selected(roller, values[i], LV_ANIM_OFF);
        lv_obj_send_event(roller, LV_EVENT_VALUE_CHANGED, NULL);
    }
    settle(60);
    return true;
}

static bool timer_has_duration(int hours, int minutes, int seconds)
{
    const int values[] = {hours, minutes, seconds};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *roller = clocks_nth(input_test_foreground(), &lv_roller_class, i);
        if (!roller || lv_roller_get_selected(roller) != values[i]) {
            return false;
        }
    }
    return true;
}

static bool timer_preset_with_desktop_motion(void)
{
    lv_obj_t *root = input_test_foreground();
    lv_obj_t *preset = input_test_action(root, root, "5 min");
    if (!preset) {
        return false;
    }
    lv_area_t a;
    lv_obj_get_coords(preset, &a);
    int x = (a.x1 + a.x2) / 2, y = (a.y1 + a.y2) / 2;
    os_ui_sim_touch(x, y, true);
    settle(20);
    /* Native desktop motion during a harness press must not move its touch. */
    SDL_Event motion = {.type = SDL_MOUSEMOTION};
    motion.motion.x = motion.motion.y = 0;
    bool pushed = SDL_PushEvent(&motion) == 1;
    settle(20);
    os_ui_sim_touch(x, y, false);
    settle(100);
    return pushed;
}

static void run_timer_ui_tests(void)
{
    const os_app_t *timer_app = os_app_find("timer"), *alarms_app = os_app_find("alarms");
    step("timer and alarms offer no notification switch",
        timer_app && alarms_app && !timer_app->notifies && !alarms_app->notifies);
    svc_timer_cancel();
    ring_settle();

    for (int lang = 0; lang < OS_LANG_COUNT; lang++) {
        os_i18n_set_lang((os_lang_t)lang);
        for (int wide = 0; wide < 2; wide++) {
            os_ui_set_rotation_mode(wide ? 90 : 0);
            settle(130);
            os_app_open("timer");
            settle(120);
            step("set a zero timer", timer_set_duration(0, 0, 0));
            lv_obj_t *root = input_test_foreground();
            lv_obj_t *start = input_test_action(root, root, TIMER_START[lang]);
            step("zero duration disables Start", start && lv_obj_has_state(start, LV_STATE_DISABLED));
            timer_geometry(root, "timer-zero");
            clocks_shot("timer-zero", lang, wide);
            if (lang == OS_LANG_EN && !wide) {
                step("preset tap survives native desktop motion", timer_preset_with_desktop_motion());
            } else {
                step("five-minute preset is tappable", input_test_click("5 min"));
            }
            step("preset selects exactly five minutes without starting",
                timer_has_duration(0, 5, 0) && svc_timer_state() == SVC_TIMER_IDLE);
            timer_geometry(input_test_foreground(), "timer-preset");
            clocks_shot("timer-preset", lang, wide);
            step("start the five-minute timer", input_test_click(TIMER_START[lang]));
            step("timer starts with the selected 300 seconds",
                svc_timer_total_ms() == 300000 && svc_timer_state() == SVC_TIMER_RUNNING &&
                    find_by_text(input_test_foreground(), TIMER_RUNNING[lang]));
            timer_geometry(input_test_foreground(), "timer-running");
            clocks_shot("timer-running", lang, wide);
            step("pause timer by pointer", input_test_click(TIMER_PAUSE[lang]));
            int64_t paused = svc_timer_remaining_ms();
            settle(100);
            step("pause freezes the remainder and labels the state",
                svc_timer_remaining_ms() == paused && svc_timer_state() == SVC_TIMER_PAUSED &&
                    find_by_text(input_test_foreground(), TIMER_PAUSED[lang]));
            timer_geometry(input_test_foreground(), "timer-paused");
            clocks_shot("timer-paused", lang, wide);
            step("resume timer by pointer", input_test_click(TIMER_RESUME[lang]));
            step("resuming continues the existing countdown", svc_timer_state() == SVC_TIMER_RUNNING &&
                                                                  svc_timer_remaining_ms() < paused &&
                                                                  svc_timer_total_ms() == 300000);
            step("cancel timer by pointer", input_test_click(CLOCK_CANCEL[lang]));
            step("Cancel retains the selected duration",
                svc_timer_state() == SVC_TIMER_IDLE && timer_has_duration(0, 5, 0));

            int notes = os_notify_count();
            svc_timer_start(1);
            step("one-second timer expires", ring_wait_fired());
            ring_settle();
            lv_obj_t *title = ring_label(TIMER_DONE[lang]);
            step("timer completion has its explicit heading", title != NULL);
            if (title) {
                root = title;
                while (lv_obj_get_parent(root) != lv_layer_top()) {
                    root = lv_obj_get_parent(root);
                }
                timer_geometry(root, "timer-finished");
                clocks_shot("timer-finished", lang, wide);
            }
            step("timer expiry adds no notification card", os_notify_count() == notes);
            step("stop ringing by pointer", clocks_modal_click(TIMER_STOP[lang]));
            ring_settle();
            step("Stop clears the ringing screen",
                !os_ring_active(OS_RING_TIMER) && svc_timer_state() == SVC_TIMER_IDLE);
        }
    }

    os_i18n_set_lang(OS_LANG_EN);
    os_ui_set_rotation_mode(0);
    settle(130);
    os_app_open("timer");
    settle(100);
    step("set an explicit hour/minute/second draft", timer_set_duration(1, 2, 3));
    for (int angle = 90; angle <= 360; angle += 90) {
        os_ui_set_rotation_mode(angle % 360);
        settle(150);
        step("all four angles retain the 1:02:03 draft", timer_has_duration(1, 2, 3));
        timer_geometry(input_test_foreground(), "timer-rotation");
    }
    os_app_home();
    os_app_open("timer");
    settle(100);
    step("reopening retains the new draft after a completed run", timer_has_duration(1, 2, 3));
    step("start the rotated draft", input_test_click("Start"));
    step("rotated draft starts 3723 seconds", svc_timer_total_ms() == 3723000);
    int64_t before = svc_timer_remaining_ms();
    os_app_home();
    settle(150);
    step("timer keeps counting with the app closed",
        svc_timer_state() == SVC_TIMER_RUNNING && svc_timer_remaining_ms() < before - 100);
    os_app_open("timer");
    settle(100);
    step("reopening shows the running timer", find_by_text(input_test_foreground(), "Running"));
    step("pause before live rotation", input_test_click("Pause"));
    int64_t paused = svc_timer_remaining_ms();
    os_ui_set_rotation_mode(90);
    settle(150);
    step("live rotation preserves the paused deadline", svc_timer_state() == SVC_TIMER_PAUSED &&
                                                            svc_timer_remaining_ms() == paused &&
                                                            find_by_text(input_test_foreground(), "Paused"));
    os_app_home();
    settle(100);
    os_app_open("timer");
    settle(100);
    step("closing and reopening keeps a pause",
        svc_timer_remaining_ms() == paused && svc_timer_state() == SVC_TIMER_PAUSED);
    step("resume after rotation", input_test_click("Resume"));
    before = svc_timer_remaining_ms();
    os_ui_set_rotation_mode(0);
    settle(150);
    step("live rotation does not restart the run", svc_timer_state() == SVC_TIMER_RUNNING &&
                                                       svc_timer_remaining_ms() < before &&
                                                       svc_timer_total_ms() == 3723000);
    svc_timer_start(86399);
    svc_timer_pause();
    os_app_home();
    os_app_open("timer");
    settle(100);
    step("long countdown has all hour fields", find_by_text(input_test_foreground(), "23:59:59"));
    timer_geometry(input_test_foreground(), "timer-hours");
    os_ui_set_rotation_mode(90);
    settle(150);
    timer_geometry(input_test_foreground(), "timer-hours-landscape");
    clocks_shot("timer-hours", 0, true);
    svc_timer_cancel();
    ring_settle();

    /* Reaching capacity is local feedback, never a notification. */
    int notes = os_notify_count();
    for (int i = 0; i < 24; i++) {
        ring_alarm_fixture("Capacity");
    }
    os_app_open("alarms");
    settle(100);
    step("capacity feedback opens by pointer", input_test_click(LV_SYMBOL_PLUS));
    step("capacity appears in a dialog", ring_label("24 alarms is the limit") != NULL);
    step("capacity creates no notification card", os_notify_count() == notes);
    step("capacity dialog can be closed", clocks_modal_click("Done"));
    while (svc_alarms_count()) {
        svc_alarms_remove(0);
    }
    os_app_home();
}
