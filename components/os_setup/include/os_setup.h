/*
 * os_setup — the boot splash and the one-time first-boot wizard: pick language
 * (applied immediately, no restart), name the device (kept for networking), and
 * choose whether to enable the lock screen. Runs before the shell; calls done()
 * when finished (first boot) or right after the splash (later boots).
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void os_setup_start(void (*done)(void));

const char *os_setup_device_name(void);

/* Rename the device. Persisted; the network hostname follows it on the next
 * connection, since svc_net reads this when it attaches. */
void os_setup_set_device_name(const char *name);  /* saved name, or the default */
bool os_setup_lock_enabled(void);        /* saved lock-screen preference */

#ifdef __cplusplus
}
#endif
