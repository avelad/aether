#pragma once
#ifdef __cplusplus
extern "C" {
#endif
/* Register the Alarms app with os_core.
 *
 * Also installs the ringing overlay, which is why this must be called at boot
 * even though the app itself is usually closed: an alarm has to be able to take
 * over the screen from whatever is on it, and the app that would draw it is not
 * running when the moment comes. */
void app_alarms_register(void);
#ifdef __cplusplus
}
#endif
