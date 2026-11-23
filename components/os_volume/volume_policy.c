#include "volume_policy.h"
bool volume_button_poll(volume_button_t *b, bool pressed, uint32_t now)
{
    if (!b->initialized) {
        b->initialized = true;
        b->raw = b->stable = b->ignore = pressed;
        b->changed_at = b->pressed_at = b->repeated_at = now;
        return false;
    }
    if (pressed != b->raw) {
        b->raw = pressed;
        b->changed_at = now;
    }
    if (b->raw != b->stable && now - b->changed_at >= VOLUME_DEBOUNCE_MS) {
        b->stable = b->raw;
        if (!b->stable) {
            b->ignore = false;
            return false;
        }
        b->pressed_at = b->repeated_at = now;
        b->repeating = false;
        return !b->ignore;
    }
    if (!b->stable || b->ignore) {
        return false;
    }
    if ((!b->repeating && now - b->pressed_at >= VOLUME_REPEAT_DELAY_MS) ||
        (b->repeating && now - b->repeated_at >= VOLUME_REPEAT_MS)) {
        b->repeating = true;
        b->repeated_at = now;
        return true;
    }
    return false;
}
int volume_buttons_poll(
    volume_button_t *up, volume_button_t *down, bool up_pressed, bool down_pressed, uint32_t now)
{
    bool plus = volume_button_poll(up, up_pressed, now);
    bool minus = volume_button_poll(down, down_pressed, now);
    if (up->stable && down->stable) {
        return 0;
    }
    if (plus == minus) {
        return 0;
    }
    if (plus) {
        return VOLUME_STEP;
    }
    return -VOLUME_STEP;
}
bool volume_save_due(uint32_t now, uint32_t changed_at)
{
    return now - changed_at >= VOLUME_SAVE_DELAY_MS;
}
