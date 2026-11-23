#include "volume_policy.h"
#include <assert.h>
#include <stdio.h>

/* Timed inputs and expected events are fixed from LILYGO's thresholds,
 * not inferred from this implementation or a record/replay round trip. */
int main(void)
{
    volume_button_t b = {0};
    const struct {
        uint32_t now;
        bool pressed, event;
    } press[] = {
        {0, false, false},
        {100, true, false},
        {120, true, false},
        {140, true, true},
        {440, true, false},
        {460, true, true},
        {480, true, false},
        {500, true, true},
        {520, false, false},
        {560, false, false},
        {600, true, false},
        {620, false, false},
        {660, false, false},
    };
    for (unsigned i = 0; i < sizeof press / sizeof press[0]; ++i) {
        assert(volume_button_poll(&b, press[i].pressed, press[i].now) == press[i].event);
    }
    b = (volume_button_t){0};
    assert(!volume_button_poll(&b, true, 0));
    assert(!volume_button_poll(&b, true, 1000));
    assert(!volume_button_poll(&b, false, 1020));
    assert(!volume_button_poll(&b, false, 1060));
    assert(!volume_button_poll(&b, true, 1080));
    assert(volume_button_poll(&b, true, 1120));
    volume_button_t up = {0}, down = {0};
    assert(volume_buttons_poll(&up, &down, false, false, 0) == 0);
    assert(volume_buttons_poll(&up, &down, true, true, 100) == 0);
    assert(volume_buttons_poll(&up, &down, true, true, 140) == 0);
    assert(volume_buttons_poll(&up, &down, true, true, 460) == 0);
    assert(!volume_save_due(5999, 1000));
    assert(volume_save_due(6000, 1000));
    /* A second actual change at 4000 restarts the five-second deadline. */
    assert(!volume_save_due(6000, 4000));
    assert(volume_save_due(9000, 4000));
    uint32_t start = 0xffffff00u;
    assert(!volume_save_due(start + 4999u, start));
    assert(volume_save_due(start + 5000u, start));
    b = (volume_button_t){0};
    assert(!volume_button_poll(&b, false, start));
    assert(!volume_button_poll(&b, true, start + 20));
    assert(volume_button_poll(&b, true, start + 60));
    assert(volume_button_poll(&b, true, start + 380));
    puts("volume policy: debounce, repeat, boot hold, simultaneous keys and 5 s persistence passed");
}
