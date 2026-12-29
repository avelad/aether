/*
 * os_notice — something the person should know, in a box on the screen itself,
 * and the page that says the Wi-Fi holds the radio an app needs.
 */
#pragma once

#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_NOTICE_INFO, /* worth knowing: grey */
    OS_NOTICE_GOOD, /* it worked */
    OS_NOTICE_WARN, /* needs attention */
    OS_NOTICE_BAD,  /* it failed */
} os_notice_t;

/* As wide as its parent. Returns the text's label, for one that changes; the box
 * is its parent. */
lv_obj_t *os_notice(lv_obj_t *parent, os_notice_t kind, const char *text);

/* Instead of the list, while the Wi-Fi has the radio: what is happening, `why`
 * to turn it off ("Turn it off to look for drones. It comes back when you
 * leave."), and the button that does. `clicked` calls os_rf_wifi_off(). */
lv_obj_t *os_wifi_busy_page(
    lv_obj_t *parent, const char *why, uint32_t accent, lv_event_cb_t clicked, void *user_data);

/* The same over a list that already has something in it. */
lv_obj_t *os_wifi_busy_notice(
    lv_obj_t *parent, const char *why, uint32_t accent, lv_event_cb_t clicked, void *user_data);

#ifdef __cplusplus
}
#endif
