#include "os_front_led_policy.h"
#include <assert.h>
#include <stdio.h>

/* Specified times, independent of the implementation's period arithmetic. */
static void waveform(uint32_t start)
{
    const struct {
        uint32_t elapsed;
        bool on;
        uint32_t wait;
    } vectors[] = {
        {0, true, 150},
        {1, true, 149},
        {149, true, 1},
        {150, false, 2850},
        {2999, false, 1},
        {3000, true, 150},
        {3149, true, 1},
        {3150, false, 2850},
        {9001, true, 149},
    };
    os_front_led_policy_t p = {0};
    for (unsigned i = 0; i < sizeof vectors / sizeof vectors[0]; i++) {
        uint32_t wait;
        assert(os_front_led_policy_step(&p, true, start + vectors[i].elapsed, &wait) == vectors[i].on);
        assert(wait == vectors[i].wait);
    }
}

int main(void)
{
    waveform(17);
    waveform(UINT32_MAX - 100);  /* One pulse straddles the millisecond wrap. */
    os_front_led_policy_t p = {0};
    uint32_t wait;
    assert(!os_front_led_policy_step(&p, false, 100, &wait) && wait == 0);
    assert(os_front_led_policy_step(&p, true, 500, &wait));
    assert(!os_front_led_policy_step(&p, false, 501, &wait) && wait == 0);
    assert(os_front_led_policy_step(&p, true, 502, &wait) && wait == 150);
    /* Additional notices while already pending do not extend the pulse. */
    assert(!os_front_led_policy_step(&p, true, 652, &wait) && wait == 2850);
    puts("front LED: specified pulse times, acknowledgement and wrap pass");
}
