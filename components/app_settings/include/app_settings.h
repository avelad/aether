#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Register the Settings app with os_core. */
void app_settings_register(void);

/* --- for the screenshot harness ------------------------------------------
 *
 * Opens the Wi-Fi join form for a named network directly, instead of through
 * the scan list. The Settings app must already be open.
 *
 * IT EXISTS BECAUSE THE LIST IS ALIVE. Reaching this screen by tapping means
 * tapping a row whose position depends on what the radio heard this second and
 * on a card whose height grows with the beacon count -- so a scripted route to
 * it lands somewhere different every run, and a screenshot that lands somewhere
 * different is not a check. That is the same argument --shot itself is built
 * on; this is only where it had to be applied one level deeper.
 *
 * `secured` picks which of the two forms is built: with a password field, or
 * the open-network one. */
void app_settings_open_wifi_join(const char *ssid, bool secured);
#ifdef __cplusplus
}
#endif
