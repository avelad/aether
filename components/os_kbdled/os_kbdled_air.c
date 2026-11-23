#include "os_kbdled.h"

/* Settings links against this interface, but AIR has no keyboard LEDs. */
void os_kbdled_init(void)
{
}
void os_kbdled_set_mode(os_kbdled_mode_t mode)
{
    (void)mode;
}
os_kbdled_mode_t os_kbdled_mode(void)
{
    return OS_KBDLED_OFF;
}
