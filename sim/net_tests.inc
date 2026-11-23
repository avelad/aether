/* Known UI corpus; actual wire transports are tested by localhost responders
 * in test/host/test_discovery_live.py using the firmware's C parsers. */
static bool net_test_wait(void)
{
    for (unsigned i = 0; i < 2500 && svc_netscan_busy_mask(); ++i) {
        settle(1);
    }
    settle(300);
    return svc_netscan_busy_mask() == 0;
}
static const netscan_host_t *net_test_host(const netscan_snapshot_t *d, const char *ip)
{
    for (unsigned i = 0; i < d->host_count; ++i) {
        if (!strcmp(d->hosts[i].ip, ip)) {
            return &d->hosts[i];
        }
    }
    return NULL;
}
static int run_net_test(void)
{
    for (int f = 0; f < 3000 && !os_app_count(); ++f) {
        settle(1);
    }
    if (!os_app_count()) {
        return 1;
    }
    harness_unlock();
    os_lang_t was = os_i18n_lang();
    int rotation = os_ui_rotation_mode();
    os_i18n_set_lang(OS_LANG_EN);
    os_app_open("net");
    settle(300);
    int bad = 0;
#define NET_CHECK(test, message)            \
    do {                                    \
        if (!(test)) {                      \
            printf("E net: %s\n", message); \
            ++bad;                          \
        }                                   \
    } while (0)
    NET_CHECK(!svc_netscan_busy_mask(), "opening Net does not probe the network");
    NET_CHECK(click_text("Explore LAN"), "LAN starts by its button");
    settle(30);
    NET_CHECK(click_text("Services"), "Services tab opens during LAN");
    settle(30);
    NET_CHECK(click_text("Find services"), "Services overlaps LAN by its button");
    NET_CHECK(net_test_wait(), "both jobs finish");
    static netscan_snapshot_t lan, services, before;
    svc_netscan_snapshot(NETSCAN_SCAN, &lan);
    svc_netscan_snapshot(NETSCAN_MDNS, &services);
    NET_CHECK(lan.error == NETSCAN_ERROR_NONE && services.error == NETSCAN_ERROR_NONE, "bridge succeeds");
    NET_CHECK(
        lan.host_count == 5 && services.service_count == 5, "known corpus, duplicate UDP service removed");
    const netscan_host_t *nas = net_test_host(&lan, "192.0.2.40");
    const netscan_host_t *printer = net_test_host(&lan, "192.0.2.41");
    NET_CHECK(nas && nas->name_source == NETSCAN_NAME_NETBIOS && !strcmp(nas->name, "NAS-SALON"),
        "NetBIOS names a host without ICMP");
    NET_CHECK(nas && !strcmp(nas->friendly, "Servidor del salón") && !strcmp(nas->model, "Media Server"),
        "SSDP metadata stays separate");
    NET_CHECK(printer && printer->name_source == NETSCAN_NAME_DNS && !strcmp(printer->name, "printer.test"),
        "late mDNS cannot overwrite DNS");
    NET_CHECK(click_text("LAN"), "return to LAN results");
    settle(300);
    NET_CHECK(net_test_host(&lan, "192.0.2.42") &&
                  net_test_host(&lan, "192.0.2.42")->name_source == NETSCAN_NAME_MDNS,
        "mDNS outranks NetBIOS");
    for (unsigned r = 0; r < 2; ++r) {
        os_ui_set_rotation_mode(r ? 90 : 0);
        settle(350);
        NET_CHECK(click_text("NAS-SALON"), "host row opens by label");
        settle(350);
        NET_CHECK(find_by_text(lv_screen_active(), "Name obtained via") &&
                      find_by_text(lv_screen_active(), "NetBIOS"),
            "name source visible");
        NET_CHECK(find_by_text(lv_screen_active(), "Servidor del salón"), "friendly name visible");
        if (os_view_depth() > 1) {
            os_view_pop();
        }
        settle(100);
    }
    NET_CHECK(click_text("Services"), "Services tab opens");
    settle(300);
    NET_CHECK(find_by_text(lv_screen_active(), "mDNS · _ipps._tcp") &&
                  find_by_text(lv_screen_active(), "SSDP · MediaServer:1"),
        "protocols visible in service rows");
    before = lan;
    NET_CHECK(svc_netscan_start(NETSCAN_MDNS, NULL), "Services restarts independently");
    NET_CHECK(net_test_wait(), "Services finishes independently");
    svc_netscan_snapshot(NETSCAN_SCAN, &lan);
    NET_CHECK(!memcmp(before.hosts, lan.hosts, sizeof lan.hosts), "Services never changes LAN's snapshot");
    NET_CHECK(svc_netscan_start(NETSCAN_SCAN, NULL), "LAN restarts");
    settle(10);
    svc_netscan_cancel(NETSCAN_SCAN);
    NET_CHECK(net_test_wait(), "cancellation terminates the subprocess");
    svc_netscan_snapshot(NETSCAN_SCAN, &before);
    settle(300);
    svc_netscan_snapshot(NETSCAN_SCAN, &lan);
    NET_CHECK(!memcmp(before.hosts, lan.hosts, sizeof lan.hosts), "no late events after cancellation");
    NET_CHECK(svc_netscan_start(NETSCAN_SCAN, NULL), "LAN starts after cancellation");
    NET_CHECK(net_test_wait(), "fresh run finishes");
    svc_netscan_snapshot(NETSCAN_SCAN, &lan);
    NET_CHECK(lan.host_count == 5 && lan.service_count == 5, "restart resets prior results");
    os_ui_set_rotation_mode(rotation);
    os_i18n_set_lang(was);
    if (!bad) {
        puts(
            "I net: naming, SSDP metadata, protocol labels, both orientations, overlapping jobs, "
            "cancellation and restart passed");
    }
#undef NET_CHECK
    return bad ? 1 : 0;
}
