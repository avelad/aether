/* What an app remembers when it is opened again (docs/COMPONENTS.md §3), and
 * what the Wi-Fi app says when it has no networks. */
int sim_net_surveys(void);

static void reopen(const char *app)
{
    os_app_open("launcher");
    settle(40);
    os_app_open(app);
    settle(80);
}

/* The order stays, on the chip, and across a restart: it is in NVS. */
static void reopen_keeps_order(const char *app, const char *by)
{
    char what[96];
    os_app_open(app);
    settle(80);
    snprintf(what, sizeof what, "%s: order by %s", app, by);
    step(what, click_text("Ordenar") && (settle(20), click_text(by)));
    settle(20);
    reopen(app);
    snprintf(what, sizeof what, "%s: reopened, still by %s", app, by);
    step(what, says(by) && !says("Ordenar"));
    os_sort_save(app, 0);
    reopen(app);
    snprintf(what, sizeof what, "%s: the usual order has no name on the chip", app);
    step(what, says("Ordenar"));
}

static void reopen_wifi_empty(void)
{
    static const char *const TABS[] = {"Canales", "Tiempo", "Valoración", "Redes"};
    os_app_open("wifi");
    settle(80);
    step("wifi: no receiver says so", says("Sin receptor"));
    for (int i = 0; i < 4; i++) {
        step("wifi: every section says why it is empty",
            click_text(TABS[i]) && (settle(20), says("Sin receptor")));
    }
    svc_net_wifi_join("Casa", "una-clave-larga");
    bool joining = false;
    for (int i = 0; i < 1000 && !joining; i++) {
        svc_net_poll();
        settle(1);
        joining = says("Conectando a una red");
    }
    step("wifi: joining says so", joining);
    net_status_t net = {0};
    for (int i = 0; i < 1500 && !(svc_net_wifi_status(&net) && net.connected); i++) {
        svc_net_poll();
        settle(1);
    }
    step("the simulated join ends connected", net.connected);
    settle(800);
    step("wifi: on a network it is searching", says("Buscando redes") && says("Con una red conectada"));
    const int asked = sim_net_surveys();
    settle(800); /* two of its ticks */
    step("wifi: open, it asks for surveys", sim_net_surveys() > asked);
    os_app_open("launcher");
    settle(40);
    const int left = sim_net_surveys();
    settle(800); /* two of its ticks */
    step("wifi: closed, it asks for none", sim_net_surveys() == left);
}

static void reopen_wifi_and_ble(void)
{
    FILE *feed = fopen("reopen-feed.txt", "w");
    if (feed) {
        fputs("W\t02:00:00:00:00:11\t-48\t1\t0\t3\t1\tCasa\n", feed);
        fputs("W\t02:00:00:00:00:12\t-71\t36\t0\t3\t1\tVecino\n", feed);
        fputs("B\\ta0:9e:1a:44:2b:07\\t-67\\t1\\t02010605030d180a180a09506f6c617220483130020af4\\n", feed);
        fclose(feed);
    }
    setenv("AETHER_SCAN_FEED", "reopen-feed.txt", 1);
    svc_scan_stop();
    svc_scan_start();
    os_app_open("wifi");
    settle(200);
    step("wifi: both networks", says("Casa") && says("Vecino"));
    step("wifi: only 5 GHz", click_text("5 GHz") && (settle(200), !says("Casa") && says("Vecino")));
    step("wifi: leave it on Channels", click_text("Canales"));
    settle(40);
    reopen("wifi");
    step("wifi: reopened on the whole list", says("Casa") && says("Vecino"));

    os_app_open("ble");
    settle(80);
    step("ble: open the filter", click_text("Filtrar"));
    settle(20);
    char named[32];
    const scan_filter_t only = {.named = true};
    snprintf(named, sizeof named, "Con nombre · %d", (int)scan_dev_count_passing(svc_scan_devices(), &only));
    step("ble: filter by name", click_text(named));
    os_modal_close();
    settle(20);
    step("ble: the chip names the filter", !says("Filtrar"));
    reopen("ble");
    step("ble: reopened without a filter", says("Filtrar"));
}

static int run_reopen_test(void)
{
    s_story_fail = 0;
    for (int f = 0; f < 3000 && !os_app_count(); f++) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    os_i18n_set_lang(OS_LANG_ES);
    os_radio_set(OS_RADIO_BT, true);
    os_radio_set(OS_RADIO_WIFI, true);
    settle(60);
    reopen_wifi_empty();
    reopen_wifi_and_ble();
    reopen_keeps_order("ble", "Nombre");
    reopen_keeps_order("files", "Tamaño");
    reopen_keeps_order("gallery", "Más recientes");
    printf("reopen: %s\n", s_story_fail ? "FAIL" : "ok");
    return s_story_fail ? 1 : 0;
}
