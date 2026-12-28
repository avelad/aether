/* An app that takes connections says so while it does: an icon in the status bar
 * and a notification with the address, who is in, and a button that stops it. */
#include <stdio.h>
#include <string.h>

#include "lvgl.h"

#include "os_core.h"
#include "os_i18n.h"
#include "os_notify.h"

#include "appload_net.h"
#include "appload_private.h"
#include "svc_net.h"

#include "os_appload_i18n_A.inc"

#define REF       "net-server"
#define PERIOD_MS 1000

static lv_timer_t *s_timer;
static bool s_shown;
static unsigned s_guests;
static char s_ip[16];
static char s_app[OS_NOTE_ID_LEN];

static const char *T(int id)
{
    const char *s = A_STR[os_i18n_lang()][id];
    return s ? s : A_STR[OS_LANG_EN][id];
}

static void hide(void)
{
    if (s_shown) {
        s_shown = false;
        os_core_set_serving(false);
        os_notify_drop_ref(s_app, REF);
    }
}

static void stop_cb(void)
{
    appload_net_stop_serving();
    hide();
}

static void show(unsigned guests, const char *ip)
{
    char title[OS_NOTE_TITLE_LEN];
    char who[64];
    char body[OS_NOTE_BODY_LEN];
    snprintf(title, sizeof title, T(A_SERVING), os_notify_app_name(s_app));
    if (guests == 1) {
        snprintf(who, sizeof who, "%s", T(A_SERVING_ONE));
    } else {
        snprintf(who, sizeof who, T(A_SERVING_N), guests);
    }
    snprintf(body, sizeof body, "%s%s%s\n%s", ip, ip[0] ? " \xC2\xB7 " : "", who, T(A_SERVING_HINT));
    os_notify_post_action(s_app, title, body, REF, T(A_SERVING_STOP), stop_cb);
    os_core_set_serving(true);
}

static void tick(lv_timer_t *t)
{
    (void)t;
    unsigned guests = 0;
    if (!appload_net_serving(&guests)) {
        hide();
        return;
    }
    net_status_t net = {0};
    svc_net_get(&net);
    const char *ip = net.connected ? net.ip : "";
    if (s_shown && guests == s_guests && strcmp(ip, s_ip) == 0) {
        return; /* and one that was swiped away stays away until something changes */
    }
    s_shown = true;
    s_guests = guests;
    snprintf(s_ip, sizeof s_ip, "%s", ip);
    show(guests, s_ip);
}

void appload_serving_begin(void)
{
    if (!appload_running_uses("server") || s_timer) {
        return;
    }
    snprintf(s_app, sizeof s_app, "%s", appload_running_id());
    s_timer = lv_timer_create(tick, PERIOD_MS, NULL);
}

void appload_serving_end(void)
{
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    hide();
}
