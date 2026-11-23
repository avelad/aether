/* Real notification store, lock and LED worker; only the output is simulated. */
#include "board_sim.h"

static bool front_led_wait(bool on)
{
    const int limit = on ? 1800 : 500;
    for (int i = 0; i < limit; i++) {
        settle(1);
        if (board_sim_front_led_on() == on) {
            return true;
        }
    }
    return false;
}

static int run_front_led_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); f++) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    const int before = s_story_fail;
    const bool supported = board_info()->target != BOARD_TARGET_T_DISPLAY_P4;
    os_i18n_set_lang(OS_LANG_EN);
    step("front LED follows the board capability", board_front_led_available() == supported);
    os_lock_unlock();
    lock_test_clear();
    os_notify_set_app_muted("lock-test-a", false);
    os_lock_set_pin("");
    os_lock_lock();
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "LED notice", "Keep unread", "led");
    step("locked notification starts a pulse only on V2/AIR", front_led_wait(supported));
    os_lock_unlock();
    step("unlock switches the LED off", front_led_wait(false));
    step("unlock preserves the card and unread state", os_notify_count() == 1 && os_notify_unread() == 1);
    os_lock_lock();
    settle(100);
    step("relocking does not replay an acknowledged notice", !board_sim_front_led_on());
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "LED notice", "Another message", "led");
    step("new message can re-arm an existing conversation card", front_led_wait(supported));
    os_notify_set_app_muted("lock-test-a", true);
    step("muting an app clears its pending LED", front_led_wait(false));
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "Muted", "", "muted");
    settle(100);
    step("muted notifications stay quiet", !board_sim_front_led_on());
    os_notify_set_app_muted("lock-test-a", false);
    os_notify_post_ref_quiet("lock-test-a", OS_NOTE_INFO, "Quiet", "", "quiet");
    settle(100);
    step("quiet reconciliation does not arm the LED", !board_sim_front_led_on());
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "Drop", "", "drop");
    step("a new alert arms the LED", front_led_wait(supported));
    os_notify_drop_ref("lock-test-a", "drop");
    step("dropping the final pending notice clears the LED", front_led_wait(false));
    os_lock_unlock();
    lock_test_clear();

    os_lock_set_pin("123456");
    os_lock_lock();
    settle(30);  /* Hit-test only after the new keypad has been laid out. */
    lock_test_swipe();
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "PIN notice", "", "pin");
    step("wrong PIN leaves the reminder pending", lock_test_touch("111111") && os_lock_is_locked() &&
                                                      screen_says(lv_layer_top(), "Incorrect PIN") &&
                                                      front_led_wait(supported));
    step("correct PIN acknowledges through real touch input",
        lock_test_touch("123456") && !os_lock_is_locked() && front_led_wait(false));
    lock_test_clear();
    os_lock_set_pin("");

    os_lock_lock();
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "First cycle", "", "cycle");
    front_led_wait(supported);
    front_led_wait(false);  /* Start the next cycle during the long off gap. */
    os_lock_unlock();
    os_lock_lock();
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "Fresh cycle", "", "cycle");
    const int64_t fresh_at = esp_timer_get_time();
    bool fresh = !supported;
    while (supported && esp_timer_get_time() - fresh_at < 300000) {
        settle(1);
        if (board_sim_front_led_on()) {
            fresh = true;
            break;
        }
    }
    step("unlock and a new arrival start a fresh pulse immediately", fresh);
    os_lock_unlock();
    lock_test_clear();

    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "In use", "", "use");
    settle(100);
    step("notifications while unlocked do not latch the LED", !board_sim_front_led_on());
    lock_test_clear();

    /* Sleeping can precede the lock screen (the lock is rebuilt on wake). */
    os_front_led_set_screen_on(false);
    os_notify_post_ref("lock-test-a", OS_NOTE_INFO, "Sleeping", "", "sleep");
    step("screen-off notification starts a pulse", front_led_wait(supported));
    os_front_led_set_screen_on(true);
    os_lock_lock();
    /* Wait past the first off edge and into the next pulse: automatic wake
     * must preserve the pending state, rather than merely finish a pulse. */
    bool next_pulse = !supported;
    front_led_wait(false);
    for (int i = 0; supported && i < 1800; i++) {
        settle(1);
        if (board_sim_front_led_on()) {
            next_pulse = true;
            break;
        }
    }
    step("automatic screen wake keeps the reminder", next_pulse);
    os_lock_unlock();
    step("a deliberate unlock acknowledges the reminder", front_led_wait(false));
    lock_test_clear();

    /* Wrap and compaction must leave only the surviving notice pending. */
    os_lock_lock();
    for (int i = 0; i < 20; i++) {
        char ref[16];
        snprintf(ref, sizeof ref, "led-%d", i);
        os_notify_post_ref("lock-test-a", OS_NOTE_INFO, ref, "", ref);
    }
    os_notify_drop_ref("lock-test-a", "led-7");
    step("wrapped ring remains pending", front_led_wait(supported));
    os_lock_unlock();
    step("unlock acknowledges a compacted wrapped ring", front_led_wait(false));
    os_lock_lock();
    settle(100);
    step("old wrapped entries do not reactivate", !board_sim_front_led_on());
    os_lock_unlock();
    lock_test_clear();
    board_front_led_quiesce();
    step("shutdown disables the output and rejects later writes",
        !board_front_led_available() && !board_front_led_set(true) && !board_sim_front_led_on());
    printf("front LED: %d failures\n", s_story_fail - before);
    return s_story_fail != before;
}
