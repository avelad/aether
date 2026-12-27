/* Settings › Wi-Fi: joining a hidden network by name, and the joined network's
 * screen for a network the scanner cannot name.
 *
 * The expectations are the inputs typed here and the strings in the English
 * table, never anything read back from the screen under test. */
#include "net_creds.h"

/* Settings' own; the harness pushes the screen by its builder. */
void settings_wifi_detail(lv_obj_t *root);

#define WIFI_TEST_SSID "Aether-Hidden-Test"
#define WIFI_TEST_ENT  "Aether-Enterprise-Test"
#define WIFI_TEST_ID   "anonymous@example.org"
#define WIFI_TEST_USER "ana@example.org"

/* sim/wifi_stub.c: what the last join handed the backend. */
const char *sim_wifi_last_identity(void);
const char *sim_wifi_last_username(void);
#define WIFI_TEST_PASS "hidden-pass-42"

/* The n-th text area under `o`, in creation order. */
static lv_obj_t *wifi_test_textarea(lv_obj_t *o, int *n)
{
    if (lv_obj_check_type(o, &lv_textarea_class) && (*n)-- == 0) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *r = wifi_test_textarea(lv_obj_get_child(o, i), n);
        if (r) {
            return r;
        }
    }
    return NULL;
}

static lv_obj_t *wifi_test_field(int index)
{
    int n = index;
    return wifi_test_textarea(lv_screen_active(), &n);
}

/* Shown on screen: the label and every ancestor up to the screen visible. */
static bool wifi_test_visible(const char *text)
{
    lv_obj_t *l = find_by_text(lv_screen_active(), text);
    for (lv_obj_t *o = l; o; o = lv_obj_get_parent(o)) {
        if (lv_obj_is_hidden(o)) {
            return false;
        }
    }
    return l != NULL;
}

static void wifi_test_wait_join(void)
{
    net_join_t j;
    for (int f = 0; f < 3000; f++) {
        settle(1);
        svc_net_wifi_join_state(&j);
        if (j.state == NET_JOIN_DONE || j.state == NET_JOIN_FAILED) {
            break;
        }
    }
    settle(150);   /* the join screen's 250 ms tick redraws on the phase */
}

static void run_settings_wifi_test(void)
{
    const char *result_was = getenv("AETHER_WIFI_RESULT");
    char result_copy[32] = "";
    if (result_was) {
        snprintf(result_copy, sizeof result_copy, "%s", result_was);
    }

    /* Airplane mode refuses every join (NET_ERR_AIRPLANE), and the home-list
     * checks before this one may leave it on. */
    const bool air_was = os_airplane();
    os_airplane_set(false);
    svc_net_wifi_disconnect();
    net_creds_load();
    if (net_creds_forget(WIFI_TEST_SSID)) {
        net_creds_save();
    }

    os_app_open("settings");
    settle(40);
    const os_view_t wifi_view = {.on_create = settings_wifi_detail};
    os_view_push(&wifi_view);
    settle(60);
    const int list_depth = os_view_depth();

    step("Wi-Fi list offers joining a hidden network", click_text("Join a hidden network…"));
    settle(60);
    step("hidden-network form opens over the list", os_view_depth() == list_depth + 1);

    /* Fields in creation order: name, identity, username, password. */
    lv_obj_t *name = wifi_test_field(0);
    lv_obj_t *pass = wifi_test_field(3);
    step("form has a name field and a password field", name && pass);
    step("WPA2/3 is preselected, so the password is asked for",
        wifi_test_visible("Password") && !wifi_test_visible("Identity"));

    /* The security choice reshapes the form: Enterprise asks for an identity,
     * None for nothing. The segmented control's labels are drawn, not label
     * objects, so it is driven through the matrix itself. */
    lv_obj_t *seg = NULL;
    {
        lv_obj_t *stack[64];
        int sp = 0;
        stack[sp++] = lv_screen_active();
        while (sp && !seg) {
            lv_obj_t *o = stack[--sp];
            if (lv_obj_check_type(o, &lv_buttonmatrix_class)) {
                seg = o;
                break;
            }
            for (uint32_t i = 0; i < lv_obj_get_child_count(o) && sp < 64; i++) {
                stack[sp++] = lv_obj_get_child(o, i);
            }
        }
    }
    step("form has a security choice", seg != NULL);
    if (seg) {
        lv_buttonmatrix_set_selected_button(seg, 2);
        lv_obj_send_event(seg, LV_EVENT_VALUE_CHANGED, NULL);
        settle(5);
        step("Enterprise asks for identity, username and password",
            wifi_test_visible("Identity") && wifi_test_visible("Username") && wifi_test_visible("Password"));
        lv_buttonmatrix_set_selected_button(seg, 0);
        lv_obj_send_event(seg, LV_EVENT_VALUE_CHANGED, NULL);
        settle(5);
        step("None asks for no password", !wifi_test_visible("Password") && !wifi_test_visible("Identity"));
        lv_buttonmatrix_set_selected_button(seg, 1);
        lv_obj_send_event(seg, LV_EVENT_VALUE_CHANGED, NULL);
        settle(5);
    }

    step("Join with no name is refused", click_text("Join"));
    settle(20);
    step("an empty name says what is missing", wifi_test_visible("Type the network's name.") &&
                                                   os_view_depth() == list_depth + 1 &&
                                                   net_creds_find("") == NULL);

    if (name && pass) {
        lv_textarea_set_text(name, WIFI_TEST_SSID);
        settle(5);
        step("typing clears the error", !wifi_test_visible("Type the network's name."));
        lv_textarea_set_text(pass, WIFI_TEST_PASS);
    }

    /* Out of range, or mistyped: the message names what was typed. */
    setenv("AETHER_WIFI_RESULT", "not_found", 1);
    step("Join sends the typed name", click_text("Join"));
    settle(5);
    net_join_t j;
    svc_net_wifi_join_state(&j);
    step("the join is for the typed SSID", !strcmp(j.ssid, WIFI_TEST_SSID));
    const net_cred_t *c = net_creds_find(WIFI_TEST_SSID);
    step("the attempt is remembered with its password",
        c != NULL && !strcmp(c->password, WIFI_TEST_PASS) && c->identity[0] == '\0');
    wifi_test_wait_join();
    step("a hidden network that does not answer names the SSID",
        wifi_test_visible(
            "Can't find \"" WIFI_TEST_SSID "\". Check the name, capitals included, or move closer."));
    os_view_pop();
    settle(30);
    lv_obj_t *again = wifi_test_field(0);
    step("Back returns to the form with the name still typed",
        again && !strcmp(lv_textarea_get_text(again), WIFI_TEST_SSID));

    /* The same name, and this time it answers. */
    setenv("AETHER_WIFI_RESULT", "ok", 1);
    click_text("Join");
    wifi_test_wait_join();
    svc_net_wifi_join_state(&j);
    step("the hidden network joins", j.state == NET_JOIN_DONE);
    while (os_view_depth() > list_depth) {
        os_view_pop();
    }
    settle(1100);   /* the list's one-second tick rewrites the card */

    step("the card names the joined hidden network", wifi_test_visible(WIFI_TEST_SSID));
    step("the card opens the joined network", click_text(WIFI_TEST_SSID));
    settle(60);
    step("joined-network screen opens", os_view_depth() == list_depth + 1);
    step("it shows the address", wifi_test_visible("IP address") && wifi_test_visible("192.168.1.74"));
    /* Not heard by name, so nothing the scanner knows is claimed. */
    step("a hidden network shows no scanner rows",
        !wifi_test_visible("BSSID") && !wifi_test_visible("Security"));
    step("a saved network can be shared and forgotten",
        wifi_test_visible("Share with a QR code") && wifi_test_visible("Forget this network"));

    click_text("Forget this network");
    settle(30);
    step("forgetting asks first, and names the network",
        find_by_text(lv_layer_top(), "Forget this network?") != NULL && net_creds_find(WIFI_TEST_SSID) != NULL);
    click_text("Forget");
    settle(30);
    step("forgetting leaves the screen, the network and its password",
        os_view_depth() == list_depth && net_creds_find(WIFI_TEST_SSID) == NULL);
    net_status_t st;
    step("forgetting the joined network disconnects it", !(svc_net_wifi_status(&st) && st.connected));

    /* --- Enterprise: the identity and username reach the backend ------- */
    if (net_creds_forget(WIFI_TEST_ENT)) {
        net_creds_save();
    }
    step("the list offers the hidden form again", click_text("Join a hidden network…"));
    settle(60);
    seg = NULL;
    {
        lv_obj_t *stack[64];
        int sp = 0;
        stack[sp++] = lv_screen_active();
        while (sp && !seg) {
            lv_obj_t *o = stack[--sp];
            if (lv_obj_check_type(o, &lv_buttonmatrix_class)) {
                seg = o;
                break;
            }
            for (uint32_t i = 0; i < lv_obj_get_child_count(o) && sp < 64; i++) {
                stack[sp++] = lv_obj_get_child(o, i);
            }
        }
    }
    lv_obj_t *e_name = wifi_test_field(0), *e_id = wifi_test_field(1);
    lv_obj_t *e_user = wifi_test_field(2), *e_pass = wifi_test_field(3);
    step("the Enterprise form has its four fields", seg && e_name && e_id && e_user && e_pass);
    if (seg && e_name && e_id && e_user && e_pass) {
        lv_buttonmatrix_set_selected_button(seg, 2);
        lv_obj_send_event(seg, LV_EVENT_VALUE_CHANGED, NULL);
        settle(5);
        lv_textarea_set_text(e_name, WIFI_TEST_ENT);
        lv_textarea_set_text(e_pass, WIFI_TEST_PASS);
        setenv("AETHER_WIFI_RESULT", "ok", 1);
        click_text("Join");
        settle(20);
        step("Enterprise without a username is refused and says so",
            wifi_test_visible("Type the username.") && os_view_depth() == list_depth + 1 &&
                net_creds_find(WIFI_TEST_ENT) == NULL);

        lv_textarea_set_text(e_id, WIFI_TEST_ID);
        lv_textarea_set_text(e_user, WIFI_TEST_USER);
        click_text("Join");
        settle(5);
        step("the Enterprise join reaches the backend with its identity",
            !strcmp(sim_wifi_last_identity(), WIFI_TEST_ID));
        step("and with its username", !strcmp(sim_wifi_last_username(), WIFI_TEST_USER));
        const net_cred_t *ec = net_creds_find(WIFI_TEST_ENT);
        step("the Enterprise attempt is remembered whole",
            ec != NULL && !strcmp(ec->identity, WIFI_TEST_ID) && !strcmp(ec->username, WIFI_TEST_USER) &&
                !strcmp(ec->password, WIFI_TEST_PASS));
        wifi_test_wait_join();
        svc_net_wifi_join_state(&j);
        step("the Enterprise network joins", j.state == NET_JOIN_DONE);
        while (os_view_depth() > list_depth) {
            os_view_pop();
        }
        settle(30);

        /* A REJOIN IS ENTERPRISE TOO: the saved entry carries its names. */
        svc_net_wifi_disconnect();
        net_creds_set_auto(WIFI_TEST_ENT, true);
        net_creds_save();
        svc_net_wifi_join(WIFI_TEST_SSID, "");   /* clears the stub's record */
        step("a personal join reaches the backend with no username", sim_wifi_last_username()[0] == '\0');
        wifi_test_wait_join();
        svc_net_wifi_disconnect();
        /* The stub's cable mirrors the host's network, and a rejoin does not
         * start beside a cable (svc_net_wifi_autojoin()). */
        const bool eth_was = svc_net_eth_enabled();
        svc_net_eth_enable(false);
        svc_net_wifi_autojoin();
        settle(5);
        step("the automatic rejoin of a saved Enterprise network carries its names",
            !strcmp(sim_wifi_last_identity(), WIFI_TEST_ID) &&
                !strcmp(sim_wifi_last_username(), WIFI_TEST_USER));
        wifi_test_wait_join();
        svc_net_wifi_disconnect();
        svc_net_eth_enable(eth_was);
    }
    while (os_view_depth() > list_depth) {
        os_view_pop();
    }
    if (net_creds_forget(WIFI_TEST_ENT)) {
        net_creds_save();
    }

    if (result_copy[0]) {
        setenv("AETHER_WIFI_RESULT", result_copy, 1);
    } else {
        unsetenv("AETHER_WIFI_RESULT");
    }
    while (os_view_depth() > 1) {
        os_view_pop();
    }
    os_airplane_set(air_was);
    settle(30);
}
