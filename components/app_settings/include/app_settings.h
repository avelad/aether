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
 * `cred` picks which form is built: 0 open, 1 a password, 2 enterprise. The
 * third exists because it is the tallest -- three text fields -- and a field
 * low on a screen is the case the keyboard covers. */
void app_settings_open_wifi_join(const char *ssid, int cred);
#ifdef __cplusplus
}
#endif
