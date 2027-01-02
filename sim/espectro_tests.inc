/* Extended bands come from Momentum/Unleashed's frequency validator, not
 * from the application's table. Single-carrier fixtures exercise every new
 * interval and the final sample beyond 512 steps. */
#include "esp_timer.h"
#include "svc_sdr.h"
uint16_t board_sim_spectrum_frequencies(uint32_t *out, uint16_t cap);
uint32_t board_sim_lora_spectrum_rbw_hz(void);
void board_sim_spectrum_carrier(uint32_t hz);

/* Steps the SDR is sweeping, from its own snapshot. */
static uint16_t espectro_sdr_steps(void)
{
    board_spectrum_snapshot_t snap;
    for (int f = 0; f < 200; f++) {
        if (svc_sdr_read(&snap, 4) && snap.n) {
            return snap.n;
        }
        settle(1);
    }
    return 0;
}

static lv_obj_t *espectro_canvas(lv_obj_t *o)
{
    if (lv_obj_check_type(o, &lv_canvas_class)) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *found = espectro_canvas(lv_obj_get_child(o, i));
        if (found) {
            return found;
        }
    }
    return NULL;
}

static void espectro_shot(int wide, const char *name)
{
    const char *dir = getenv("AETHER_ESPECTRO_SHOTS");
    if (!dir) {
        return;
    }
    char path[512];
    snprintf(path, sizeof path, "%s/%s-%s-%s.bmp", dir,
        getenv("AETHER_PANEL") ? getenv("AETHER_PANEL") : "amoled", wide ? "landscape" : "portrait", name);
    settle(15);
    step("capture Espectro", os_ui_sim_screenshot(path));
}

static bool espectro_tap_text(const char *text, int64_t *longest)
{
    lv_obj_t *label = find_by_text(lv_screen_active(), text);
    if (!label) {
        label = find_by_text(lv_layer_top(), text);
    }
    if (!label) {
        return false;
    }
    lv_obj_scroll_to_view_recursive(label, LV_ANIM_OFF);
    lv_obj_update_layout(label);
    lv_area_t area;
    lv_obj_get_coords(label, &area);
    const int x = (area.x1 + area.x2) / 2, y = (area.y1 + area.y2) / 2;
    os_ui_sim_touch(x, y, true);
    for (int frame = 0; frame < 140; frame++) {
        if (frame == 40) {
            os_ui_sim_touch(x, y, false);
        }
        const int64_t started = esp_timer_get_time();
        settle(1);
        const int64_t elapsed = esp_timer_get_time() - started;
        if (elapsed > *longest) {
            *longest = elapsed;
        }
    }
    return true;
}

static bool espectro_wide(void)
{
    return lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
}

/* Pause and Options are icons on the bar, both ways up. */
static const char *espectro_options(void)
{
    return LV_SYMBOL_SETTINGS;
}
static const char *espectro_pause(void)
{
    return LV_SYMBOL_PAUSE;
}
static const char *espectro_resume(void)
{
    return LV_SYMBOL_PLAY;
}

/* The vertical centre of the control that carries this text, or -1. */
static int espectro_mid_y(const char *text)
{
    lv_obj_t *l = find_by_text(lv_screen_active(), text);
    if (!l) {
        return -1;
    }
    lv_obj_update_layout(l);
    lv_area_t a;
    lv_obj_get_coords(l, &a);
    return (a.y1 + a.y2) / 2;
}

static void espectro_change_band(const char *from, const char *to)
{
    const bool wide = espectro_wide();
    int64_t longest = 0;
    step("tap the band selector for a return trip",
        espectro_tap_text(wide ? from : espectro_options(), &longest));
    step("tap the band on the options sheet", espectro_tap_text(to, &longest));
    printf("Espectro transition to %s: longest UI pass %lld us\n", to, (long long)longest);
    step("the simulator keeps responding within 100 ms during the change", longest < 100000);
    step("band selection closes its sheet", !os_modal_is_open());
}

/* The LR2021's half: which bands each hardware offers, which radio measures
 * each, and that the keyboard coming or going moves an open band to its other
 * radio. AETHER_SIM_LORA=lr2021 fits the chip; AETHER_KEYBOARD is read on
 * every call, so the story plugs and pulls the accessory itself. */
static bool espectro_sweep_is(uint32_t first, uint32_t last, uint16_t n)
{
    uint32_t f[576];
    const uint16_t got = board_sim_spectrum_frequencies(f, 576);
    return got == n && f[0] == first && f[got - 1] == last;
}

/* The app looks at the hardware once a second and the shell's gates do too,
 * so a change is waited for by the condition, up to three seconds of wall
 * clock, never by a frame count. */
#define ESPECTRO_WAIT(cond)                                    \
    do {                                                       \
        const int64_t until_ = esp_timer_get_time() + 3000000; \
        while (!(cond) && esp_timer_get_time() < until_)       \
            settle(10);                                        \
    } while (0)

bool esp_nets_lane(void);
bool esp_nets_on(void);
uint16_t esp_occ_top_permille(void);

/* Occupancy on the LR2021, both ways up: the nRF24's screen, with the
 * threshold where the nRF24 has its cadence, and the Wi-Fi layer on it and on
 * the LR2021's dBm band. Starts with no keyboard and band 0 open. */
static void espectro_lr2021_occupancy(int wide)
{
    os_ui_set_rotation_mode(wide ? 90 : 0);
    settle(80);
    os_app_open("launcher");
    settle(40);
    nvs_handle_t h;
    if (nvs_open("espectro", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "band", 0);
        nvs_set_i32(h, "nets", 1);
        nvs_commit(h);
        nvs_close(h);
    }
    os_app_open("espectro");
    settle(80);
    step("no keyboard: 2.4 GHz occupancy runs on the LR2021",
        board_lora_occ_running() && !board_nrf_running() && says("LR2021") &&
            espectro_sweep_is(2400000000u, 2525000000u, 126));
    board_nrf_snapshot_t o;
    step("the LR2021 fills the occupancy snapshot",
        board_lora_occ_read(&o) && o.running && o.denom > 0 && o.max_permille > 0);
    step("the measured room fits the absolute scale's first step",
        board_lora_occ_read(&o) && o.max_permille <= 100 && esp_occ_top_permille() == 100);
    /* A crowded room: channel 6 busy on ~18 % of slots. The absolute top
     * must hold the busiest channel instead of clipping it. */
    setenv("AETHER_SIM_24_BUSY", "18", 1);
    os_app_open("launcher");
    settle(20);
    os_app_open("espectro");
    settle(80);
    ESPECTRO_WAIT(board_lora_occ_read(&o) && o.max_permille > 100 && esp_occ_top_permille() > 100);
    step("a crowded room steps the absolute top to hold the busiest channel",
        board_lora_occ_read(&o) && o.max_permille > 100 && esp_occ_top_permille() == 200 &&
            o.max_permille <= esp_occ_top_permille());
    espectro_shot(wide, "lr2021-occupancy-crowded");
    step("waterfall", click_text("Cascada"));
    settle(80);
    espectro_shot(wide, "lr2021-occupancy-crowded-waterfall");
    step("bars", click_text("Barras"));
    settle(20);
    unsetenv("AETHER_SIM_24_BUSY");
    os_app_open("launcher");
    settle(20);
    os_app_open("espectro");
    settle(80);
    step("a new history starts back at the first step", esp_occ_top_permille() == 100);
    step("the Wi-Fi fixture fills the lane", esp_nets_lane());
    step("the telemetry names who covers the channel",
        !says("Sin receptor Wi-Fi") && !says("Ninguna en 2,4 GHz"));
    espectro_shot(wide, "lr2021-occupancy");
    step("waterfall", click_text("Cascada"));
    settle(80);
    espectro_shot(wide, "lr2021-occupancy-waterfall");
    step("bars", click_text("Barras"));
    settle(20);
    step("open Options", click_text(espectro_options()));
    settle(20);
    step("the LR2021 offers a threshold, not a cadence",
        says("Umbral") && says("-80 dBm") && !says("Cadencia"));
    /* Every group keeps its chips: the sheet's table once ran out at 16 and
     * the last groups came up empty. */
    step("every group of the sheet has its chips",
        says("Absoluta") && says("ISM") && (wide || says("Ocultar")));
    step("its footnote says what the threshold means and what it costs",
        says("-64 dBm es el fijo del nRF24") && says("Meshtastic"));
    espectro_shot(wide, "lr2021-occupancy-options");
    {
        const int f0 = s_audit_bad, c0 = s_clip_bad;
        audit_all_layers("espectro", "es");
        check_clipping(lv_layer_top(), "espectro");
        step("occupancy options text fits", f0 == s_audit_bad && c0 == s_clip_bad);
    }
    step("pick -64 dBm", click_text("-64 dBm"));
    settle(5);
    step("a new threshold starts a new window", board_lora_occ_read(&o) && o.denom < 40);
    step("pick -80 dBm again", click_text("-80 dBm"));
    settle(5);
    os_modal_close();
    settle(20);
    {
        const int f0 = s_audit_bad, c0 = s_clip_bad;
        audit_all_layers("espectro", "es");
        check_clipping(lv_screen_active(), "espectro");
        step("occupancy text fits and glyphs resolve", f0 == s_audit_bad && c0 == s_clip_bad);
    }

    /* The dBm band carries the same layer. */
    step("open the band sheet", click_text(wide ? "2,4 GHz" : espectro_options()));
    settle(20);
    step("the dBm band names itself beside occupancy", says("2,4 GHz · dBm"));
    step("select 2.4 GHz in dBm", click_text("2,4 GHz · dBm"));
    settle(80);
    step("2.4 GHz dBm is the LR2021's 101-step sweep", board_lora_spectrum_running() &&
                                                           !board_lora_occ_running() &&
                                                           espectro_sweep_is(2400000000u, 2500000000u, 101));
    step("the dBm view reads the networks too", says("Redes aquí") || !wide);
    step("the dBm telemetry names who covers the peak",
        !says("Sin receptor Wi-Fi") && !says("Ninguna en 2,4 GHz"));
    espectro_shot(wide, "lr2021-dbm-wifi");
    step("waterfall", click_text("Cascada"));
    settle(80);
    espectro_shot(wide, "lr2021-dbm-wifi-waterfall");
    step("bars", click_text("Barras"));
    settle(20);
    {
        const int f0 = s_audit_bad, c0 = s_clip_bad;
        audit_all_layers("espectro", "es");
        check_clipping(lv_screen_active(), "espectro");
        step("dBm Wi-Fi text fits", f0 == s_audit_bad && c0 == s_clip_bad);
    }
    if (wide) {
        step("sideways the Wi-Fi switch is on the bar", click_text("Wi-Fi"));
        settle(20);
    } else {
        step("upright it is in Options", click_text(espectro_options()) && (settle(20), 1) &&
                                             says("Redes Wi-Fi") && click_text("Ocultar"));
        settle(20);
        espectro_shot(wide, "lr2021-dbm-options");
        os_modal_close();
        settle(20);
    }
    step("hiding the layer empties the lane", !esp_nets_on() && !esp_nets_lane());
    {
        /* Hidden, not deleted: says() would still find the column's tag. */
        lv_obj_t *tag = find_by_text(lv_screen_active(), "Redes aquí");
        step("and the telemetry's networks go with it", !tag || lv_obj_is_hidden(lv_obj_get_parent(tag)));
    }
    if (wide) {
        click_text("Wi-Fi");
    } else if (click_text(espectro_options())) {
        settle(20);
        click_text("Mostrar");
        os_modal_close();
    }
    settle(20);
    step("showing it brings the lane back", esp_nets_on() && esp_nets_lane());
    step("back to the occupancy band", click_text(wide ? "2,4 GHz · dBm" : espectro_options()));
    settle(20);
    click_text("2,4 GHz");
    settle(80);
    step("occupancy again", board_lora_occ_running());
    os_app_open("launcher");
    settle(20);
}

/* The active tab is the one whose word is in the full text colour. */
static bool espectro_tab_is(const char *text)
{
    lv_obj_t *l = find_by_text(lv_screen_active(), text);
    return l && lv_color_eq(lv_obj_get_style_text_color(l, LV_PART_MAIN), lv_color_hex(OS_C_TEXT));
}

/* Leaves the view on screen and comes back: the app always opens on Bars. */
static void espectro_reopens_on_bars(const char *from)
{
    step("the view to leave is the active tab", espectro_tab_is(from) && !espectro_tab_is("Barras"));
    os_app_open("launcher");
    settle(40);
    os_app_open("espectro");
    settle(80);
    step("reopened, it is on Bars", espectro_tab_is("Barras") && !espectro_tab_is(from));
}

/* V1's SX1262 alone: no 2.4 GHz, its own 100-1100 MHz and every
 * sub-GHz band under its own filters. */
static void espectro_sx1262_story(void)
{
    const char *kbd_was = getenv("AETHER_KEYBOARD");
    char kbd_saved[8] = "";
    if (kbd_was) {
        snprintf(kbd_saved, sizeof kbd_saved, "%s", kbd_was);
    }
    os_ui_set_rotation_mode(90);
    setenv("AETHER_KEYBOARD", "0", 1);
    os_app_open("launcher");
    settle(150);
    step("Espectro is on Home without the keyboard", os_app_hardware_present(os_app_find("espectro")));
    nvs_handle_t h;
    if (nvs_open("espectro", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "band", 0); /* 2.4 GHz, which nothing here measures */
        nvs_commit(h);
        nvs_close(h);
    }
    os_app_open("espectro");
    settle(80);
    step("no 2.4 GHz: it opens on the SX1262's 100-1100 MHz",
        board_lora_spectrum_running() && !board_lora_occ_running() && says("SX1262") &&
            board_sim_lora_spectrum_rbw_hz() == 467000 && espectro_sweep_is(100000000u, 1100000000u, 401));
    step("the SX1262 offers the zoom", says("Zoom"));
    espectro_shot(1, "sx1262-panorama");
    step("open the band sheet", click_text("Panorama"));
    settle(20);
    step("its own bands only",
        says("315 MHz") && says("433 MHz") && says("868 MHz") && says("915 MHz") && !says("2,4 GHz") &&
            !says("1,5–2,74 GHz") && !says("2,4 GHz · dBm"));
    espectro_shot(1, "sx1262-bands");
    step("select 433 MHz", click_text("433 MHz"));
    settle(80);
    step("the SX1262 takes 433 MHz under its 58.6 kHz filter",
        board_lora_spectrum_running() && says("SX1262") && board_sim_lora_spectrum_rbw_hz() == 58600 &&
            espectro_sweep_is(433050000u, 434775000u, 70));
    step("its footnote names the SX1262",
        click_text(espectro_options()) && says("El SX1262 mide la potencia en dBm."));
    os_modal_close();
    settle(20);
    os_ui_set_rotation_mode(0);
    settle(80);
    espectro_shot(0, "sx1262-433");
    step("open the SX1262's zoom", click_text("Zoom"));
    settle(80);
    {
        board_lora_fft_info_t zi;
        step("the zoom hands the SX1262 from the sweep to the P4's FFT",
            board_lora_fft_running() && !board_lora_spectrum_running() && board_lora_fft_read(&zi) &&
                zi.rate_hz == 250000 && zi.passband_hz == 100000 && says("SX1262") && !says("LR2021"));
        const int f0 = s_audit_bad, c0 = s_clip_bad;
        audit_all_layers("espectro", "es");
        check_clipping(lv_screen_active(), "espectro");
        step("the SX1262's zoom text fits", f0 == s_audit_bad && c0 == s_clip_bad);
        espectro_shot(0, "sx1262-zoom");
        os_ui_set_rotation_mode(90);
        settle(80);
        step("sideways it keeps the SX1262's FFT", board_lora_fft_running() && says("SX1262"));
        espectro_shot(1, "sx1262-zoom");
        step("narrow the span in Options",
            click_text(espectro_options()) && (settle(20), 1) && click_text("±62,5 kHz"));
        settle(30);
        os_modal_close();
        settle(20);
        step("all of ±62.5 kHz is inside the SX1262's filter",
            board_lora_fft_read(&zi) && zi.rate_hz == 125000 && zi.passband_hz == 62500);
        espectro_shot(1, "sx1262-zoom-narrow");
        step("widen it again",
            click_text(espectro_options()) && (settle(20), 1) && click_text("±125 kHz"));
        settle(20);
        os_modal_close();
        settle(20);
        os_ui_set_rotation_mode(0);
        settle(80);
        step("back to the waterfall", click_text("Cascada"));
        settle(80);
        step("leaving the zoom gives the SX1262 back to the sweep",
            !board_lora_fft_running() && board_lora_spectrum_running());
    }
    {
        const int f0 = s_audit_bad, c0 = s_clip_bad;
        audit_all_layers("espectro", "es");
        check_clipping(lv_screen_active(), "espectro");
        step("SX1262 text fits and glyphs resolve", f0 == s_audit_bad && c0 == s_clip_bad);
    }
    os_ui_set_rotation_mode(90);
    setenv("AETHER_KEYBOARD", "1", 1);
    ESPECTRO_WAIT(board_subghz_spectrum_running());
    settle(20);
    step("plugging the keyboard moves 433 MHz to the CC1101",
        board_subghz_spectrum_running() && !board_lora_spectrum_running() && says("CC1101"));
    step("open the band sheet", click_text("433 MHz"));
    settle(20);
    step("with the keyboard the SX1262's sweep stands beside its panorama",
        says("100–1100 MHz") && says("Panorama") && !says("87,5–1500 MHz"));
    espectro_shot(1, "sx1262-both-bands");
    os_modal_close();
    os_app_open("launcher");
    settle(50);
    if (kbd_was) {
        setenv("AETHER_KEYBOARD", kbd_saved, 1);
    } else {
        unsetenv("AETHER_KEYBOARD");
    }
}

static void espectro_lr2021_story(void)
{
    const char *kbd_was = getenv("AETHER_KEYBOARD");
    char kbd_saved[8] = "";
    if (kbd_was) {
        snprintf(kbd_saved, sizeof kbd_saved, "%s", kbd_was);
    }
    os_ui_set_rotation_mode(90);
    setenv("AETHER_KEYBOARD", "0", 1);
    os_app_open("launcher");
    settle(150);
    step("Espectro is on Home without the keyboard", os_app_hardware_present(os_app_find("espectro")));
    nvs_handle_t h;
    if (nvs_open("espectro", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "band", 0);
        nvs_set_i32(h, "zspan", 0);
        nvs_commit(h);
        nvs_close(h);
    }
    /* The Wi-Fi fixture, which the occupancy story reads: three networks on
     * 1 (two of them) and 11, as a passive survey would list them. */
    FILE *feed = fopen("espectro-wifi-feed.txt", "w");
    if (feed) {
        fputs("W\t02:00:00:00:00:11\t-48\t1\t0\t3\t1\tCasa\n", feed);
        fputs("W\t02:00:00:00:00:12\t-71\t1\t0\t3\t1\tVecino\n", feed);
        fputs("W\t02:00:00:00:00:13\t-80\t11\t0\t3\t1\tBiblioteca\n", feed);
        fclose(feed);
    }
    const char *feed_was = getenv("AETHER_SCAN_FEED");
    setenv("AETHER_SCAN_FEED", "espectro-wifi-feed.txt", 1);
    os_radio_set(OS_RADIO_WIFI, true);
    svc_scan_start();
    settle(600);
    svc_scan_poll(lv_tick_get());
    step("the Wi-Fi fixture was observed", svc_scan_networks()->n >= 3);
    espectro_lr2021_occupancy(1);
    espectro_lr2021_occupancy(0);
    os_ui_set_rotation_mode(90);
    settle(80);
    if (nvs_open("espectro", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "band", 0);
        nvs_set_i32(h, "zspan", 0);
        nvs_commit(h);
        nvs_close(h);
    }
    os_app_open("espectro");
    settle(80);
    step("the keyboard's 2.4 GHz becomes the LR2021's occupancy",
        board_lora_occ_running() && !board_nrf_running() && says("LR2021") &&
            espectro_sweep_is(2400000000u, 2525000000u, 126));
    step("open the band sheet", click_text("2,4 GHz"));
    settle(20);
    step("no keyboard: its panorama is not offered", !says("87,5–1500 MHz") && says("1,5–2,74 GHz"));
    step("select the LR2021 panorama", click_text("Panorama"));
    settle(80);
    step("87.5-1500 MHz in one run of 2.5 MHz", espectro_sweep_is(87500000u, 1500000000u, 566));
    espectro_shot(1, "lr2021-panorama");
    step("open the band sheet", click_text("Panorama"));
    settle(20);
    step("select 1.5-2.74 GHz", click_text("1,5–2,74 GHz"));
    settle(80);
    step("1.5-2.74 GHz in 497 steps", espectro_sweep_is(1500000000u, 2740000000u, 497));
    espectro_shot(1, "lr2021-hf");
    step("open the band sheet", click_text("1,5–2,74 GHz"));
    settle(20);
    step("select 433 MHz", click_text("433 MHz"));
    settle(80);
    step("no keyboard: the LR2021 takes 433 MHz",
        board_lora_spectrum_running() && says("LR2021") && espectro_sweep_is(433050000u, 434775000u, 70));
    step("its footnote names the cost",
        click_text(espectro_options()) &&
            says("Es también la radio de Meshtastic, así que Meshtastic se pausa mientras barre."));
    os_modal_close();
    settle(20);
    step("the LR2021 offers the zoom", says("Zoom"));
    step("open the zoom", click_text("Zoom"));
    settle(80);
    board_lora_fft_info_t zi;
    step("the zoom hands the LR2021 from the sweep to its FFT",
        board_lora_fft_running() && !board_lora_spectrum_running() && board_lora_fft_read(&zi) &&
            zi.rate_hz == 250000 && zi.centre_hz >= 433050000u && zi.centre_hz <= 434775000u &&
            says("LR2021"));
    espectro_shot(1, "lr2021-zoom");
    {
        const int f0 = s_audit_bad, c0 = s_clip_bad;
        audit_all_layers("espectro", "es");
        check_clipping(lv_screen_active(), "espectro");
        step("zoom text fits and glyphs resolve", f0 == s_audit_bad && c0 == s_clip_bad);
    }
    const uint32_t zc = zi.centre_hz;
    step("step up by the filter's half-width", click_text(LV_SYMBOL_RIGHT));
    settle(30);
    step("the window moved 50 kHz", board_lora_fft_read(&zi) && zi.centre_hz == zc + 50000u);
    step("the bar is one row sideways too",
        abs(espectro_mid_y("Zoom") - espectro_mid_y(LV_SYMBOL_SETTINGS)) <= 2 &&
            espectro_mid_y(LV_SYMBOL_RIGHT) > espectro_mid_y(LV_SYMBOL_SETTINGS) + 60);
    step("narrow the span in Options",
        click_text(espectro_options()) && (settle(20), 1) && click_text("±62,5 kHz"));
    settle(30);
    os_modal_close();
    settle(20);
    step("±62.5 kHz runs at 125 kS/s", board_lora_fft_read(&zi) && zi.rate_hz == 125000);
    espectro_shot(1, "lr2021-zoom-narrow");
    os_ui_set_rotation_mode(0);
    settle(80);
    step("upright the zoom keeps the FFT", board_lora_fft_running() && says("CENTRO"));
    espectro_shot(0, "lr2021-zoom");
    {
        const int views = espectro_mid_y("Zoom"), opts = espectro_mid_y(LV_SYMBOL_SETTINGS);
        step("upright with the zoom the bar is one row", views > 0 && opts > 0 && abs(views - opts) <= 2);
        const int centre = espectro_mid_y("CENTRO"), right = espectro_mid_y(LV_SYMBOL_RIGHT);
        step("upright the zoom's arrows sit in the centre's card, not the bar",
            right > opts + 60 && centre > opts + 60);
        board_lora_fft_info_t zu;
        const uint32_t before = board_lora_fft_read(&zu) ? zu.centre_hz : 0;
        /* German's words are the widest of the six: the pill must still
         * leave Pause its gap, and Options must end inside the bar. */
        os_i18n_set_lang(OS_LANG_DE);
        os_app_open("launcher");
        settle(40);
        os_app_open("espectro");
        settle(80);
        lv_obj_t *wf = find_by_text(lv_screen_active(), "Wasserfall");
        lv_obj_t *zl = find_by_text(lv_screen_active(), "Zoom");
        lv_obj_t *pl = find_by_text(lv_screen_active(), LV_SYMBOL_PAUSE);
        lv_obj_t *ol = find_by_text(lv_screen_active(), LV_SYMBOL_SETTINGS);
        lv_area_t za = {0}, pa = {0}, oa = {0};
        if (zl && pl && ol) {
            lv_obj_get_coords(lv_obj_get_parent(lv_obj_get_parent(zl)), &za);
            lv_obj_get_coords(lv_obj_get_parent(pl), &pa);
            lv_obj_get_coords(lv_obj_get_parent(ol), &oa);
        }
        step("German's views leave Pause its gap and Options inside the bar",
            wf && zl && pl && ol && za.x2 + OS_CHIP_GAP <= pa.x1 &&
                oa.x2 <= lv_display_get_horizontal_resolution(NULL) - 16);
        espectro_shot(0, "lr2021-zoom-de");
        os_i18n_set_lang(OS_LANG_ES);
        os_app_open("launcher");
        settle(40);
        os_app_open("espectro");
        settle(80);
        step("upright ‹ steps the centre down by the filter's half-width",
            click_text(LV_SYMBOL_LEFT) && (settle(30), board_lora_fft_read(&zu)) && before &&
                zu.centre_hz + zu.passband_hz == before);
    }
    {
        const int f0 = s_audit_bad, c0 = s_clip_bad;
        audit_all_layers("espectro", "es");
        check_clipping(lv_screen_active(), "espectro");
        step("upright zoom text fits", f0 == s_audit_bad && c0 == s_clip_bad);
    }
    os_ui_set_rotation_mode(90);
    settle(80);
    espectro_reopens_on_bars("Zoom");
    step("reopening leaves the zoom's FFT", !board_lora_fft_running() && board_lora_spectrum_running());
    step("open the zoom again", click_text("Zoom"));
    settle(80);
    step("back to the waterfall", click_text("Cascada"));
    settle(80);
    step("leaving the zoom gives the LR2021 back to the sweep",
        !board_lora_fft_running() && board_lora_spectrum_running());
    setenv("AETHER_KEYBOARD", "1", 1);
    ESPECTRO_WAIT(board_subghz_spectrum_running());
    settle(20);
    step("plugging the keyboard moves 433 MHz to the CC1101",
        board_subghz_spectrum_running() && !board_lora_spectrum_running() && says("CC1101"));
    step("open the band sheet", click_text("433 MHz"));
    settle(20);
    step("both: the LR2021's views stand beside the keyboard's",
        says("2,4 GHz · dBm") && says("87,5–1500 MHz") && says("Panorama"));
    espectro_shot(1, "both-bands");
    step("select the nRF24's 2.4 GHz", click_text("2,4 GHz"));
    settle(80);
    step("the nRF24 owns 2.4 GHz with the keyboard", board_nrf_running());
    setenv("AETHER_KEYBOARD", "0", 1);
    ESPECTRO_WAIT(board_lora_spectrum_running());
    settle(20);
    step("pulling the keyboard keeps the app and moves occupancy to the LR2021",
        !strcmp(os_app_current(), "espectro") && !board_nrf_running() && board_lora_occ_running() &&
            says("LR2021") && espectro_sweep_is(2400000000u, 2525000000u, 126));
    const int fonts = s_audit_bad, clips = s_clip_bad;
    audit_all_layers("espectro", "es");
    check_clipping(lv_screen_active(), "espectro");
    step("LR2021 text fits and glyphs resolve", fonts == s_audit_bad && clips == s_clip_bad);
    os_app_open("launcher");
    settle(50);
    if (kbd_was) {
        setenv("AETHER_KEYBOARD", kbd_saved, 1);
    } else {
        unsetenv("AETHER_KEYBOARD");
    }
    if (!feed_was) {
        unsetenv("AETHER_SCAN_FEED");
    }
}

/* The co-processor's receiver: its band opens on svc_sdr, reads in dBFS and
 * restarts when its capture width or its stretch changes. The simulator's
 * bursts are made up (svc_sdr.c), the arithmetic is the device's. */
static void espectro_sdr_story(int wide)
{
    os_ui_set_rotation_mode(wide ? 90 : 0);
    settle(80);
    os_app_open("launcher");
    settle(40);
    nvs_handle_t h;
    if (nvs_open("espectro", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "band", 10); /* ESP_BAND_SDR */
        nvs_set_i32(h, "sdrw", 0);
        nvs_set_i32(h, "sdrr", 0);
        nvs_commit(h);
        nvs_close(h);
    }
    os_app_open("espectro");
    settle(120);
    step("the SDR band sweeps on the co-processor", svc_sdr_running() && says(svc_sdr_chip()->tag) && says("dBFS"));
    const bool c5 = svc_sdr_chip()->c5; /* AETHER_SIM_BOARD=v2 or air */
    step("the whole lower band in 2 MHz steps", espectro_sdr_steps() == (c5 ? 304 : 426));
    board_spectrum_snapshot_t snap;
    step("a sweep reaches the snapshot", svc_sdr_read(&snap, 4) && snap.sweeps > 0);
    espectro_shot(wide, "sdr");
    if (wide) {
        audit_all_layers("espectro", "es");
    }
    step("waterfall", click_text("Cascada"));
    settle(120);
    espectro_shot(wide, "sdr-waterfall");
    espectro_reopens_on_bars("Cascada");
    step("open Options", click_text(espectro_options()));
    settle(20);
    step("the sheet offers the capture width", says("Ancho de captura") && says("40 MHz") && says("10 MHz"));
    espectro_shot(wide, "sdr-options");
    step("limit it to the ISM band", click_text("ISM 2,4"));
    settle(60);
    step("the sweep restarts on 2400-2483.5 MHz", svc_sdr_running() && espectro_sdr_steps() == 335);
    settle(80);
    espectro_shot(wide, "sdr-ism");
    if (c5) {
        step("open Options again", click_text(espectro_options()));
        settle(20);
        step("the C5 says where it starts", says("2095–2700") && !says("1850–2700"));
        espectro_shot(wide, "sdr-options-c5");
        step("choose 5 GHz", click_text("Wi-Fi 5 GHz"));
        settle(80);
        step("the sweep restarts on 5150-5895 MHz", svc_sdr_running() && espectro_sdr_steps() == 374);
        step("a 5 GHz sweep reaches the snapshot", svc_sdr_read(&snap, 4) && snap.sweeps > 0);
        /* Step i is 5150 + 2 i MHz: channel 100 fills 5491-5509, and 5600 is empty. */
        step("channel 100 stands where it is", snap.n == 374 && snap.max[175] > snap.max[225] + 10);
        espectro_shot(wide, "sdr-wifi5");
        step("open Options for the upper band", click_text(espectro_options()));
        settle(20);
        /* The narrowest capture needs the most bursts, 148, to reach the top. */
        step("choose the narrowest capture", click_text("10 MHz"));
        settle(80);
        step("open Options once more", click_text(espectro_options()));
        settle(20);
        step("choose the whole upper band", click_text("4720–6200"));
        settle(400);
        step("the sweep restarts on 4720-6200 MHz", svc_sdr_running() && espectro_sdr_steps() == 371);
        /* Step i is 4720 + 4 i MHz: 5500 and 5956 are full, 5600 and 6100 empty. */
        step("both ends of it are heard",
            svc_sdr_read(&snap, 4) && snap.sweeps > 0 && snap.n == 371 && snap.max[195] > snap.max[220] + 10 &&
                snap.max[309] > snap.max[345] + 10 && snap.max[370] > -128);
        espectro_shot(wide, "sdr-high");
    }
    if (nvs_open("espectro", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "sdrr", 0);
        nvs_set_i32(h, "band", 0);
        nvs_commit(h);
        nvs_close(h);
    }
    os_app_open("launcher");
    settle(40);
    step("leaving the app stops the SDR", !svc_sdr_running());
}

static int run_espectro_test(void)
{
    s_story_fail = 0;
    if (!harness_boot()) {
        return 1;
    }
    harness_unlock();
    const os_lang_t lang_was = os_i18n_lang();
    const int rotation_was = os_ui_rotation_mode();
    const bool keyboard_was = os_ui_keyboard_landscape();
    os_ui_set_keyboard_landscape(false);
    os_ui_keyboard_landscape_apply(board_keyboard_attached());
    os_i18n_set_lang(OS_LANG_ES);
    for (int wide = 0; wide < 2; wide++) {
        os_app_open("launcher");
        os_ui_set_rotation_mode(wide ? 90 : 0);
        settle(100);
        nvs_handle_t h;
        if (nvs_open("espectro", NVS_READWRITE, &h) == ESP_OK) {
            nvs_set_i32(h, "band", 0);
            nvs_commit(h);
            nvs_close(h);
        }
        os_app_open("espectro");
        settle(80);
        step("open band selector", click_text(wide ? "2,4 GHz" : espectro_options()));
        settle(20);
        step("select extended panorama", click_text("Panorama"));
        settle(100);
        uint32_t freqs[576];
        const uint16_t n = board_sim_spectrum_frequencies(freqs, 576);
        step("all 532 frequencies reach the radio", n == 532);
        bool bands = n == 532;
        if (bands) {
            bands = freqs[0] == 281000000u && freqs[107] == 361000000u && freqs[108] == 378000000u &&
                    freqs[246] == 481000000u && freqs[247] == 749000000u && freqs[531] == 962000000u;
            for (int i = 0; i < n; i++) {
                const uint32_t f = freqs[i];
                bands =
                    bands && ((f >= 281000000u && f <= 361000000u) || (f >= 378000000u && f <= 481000000u) ||
                                 (f >= 749000000u && f <= 962000000u));
            }
        }
        step("extended endpoints and excluded gaps match the reference", bands);
        static const uint32_t carriers[] = {
            350000000u,
            378000000u,
            480000000u,
            749000000u,
            950000000u,
            962000000u,
        };
        for (unsigned i = 0; i < sizeof carriers / sizeof carriers[0]; i++) {
            board_sim_spectrum_carrier(carriers[i]);
            settle(80);
            char label[32];
            snprintf(label, sizeof label, "%u,000 MHz", carriers[i] / 1000000u);
            step("carrier in the added range remains the visible peak", says(label));
            step("show waterfall", click_text("Cascada"));
            settle(80);
            lv_obj_t *canvas = espectro_canvas(lv_screen_active());
            const lv_image_dsc_t *image = canvas ? lv_canvas_get_image(canvas) : NULL;
            bool hot = false;
            int hot_x = -1;
            if (image && image->header.w && image->header.h) {
                const lv_obj_t *stage = lv_obj_get_parent(canvas);
                step("waterfall fits the stage", lv_obj_get_width(canvas) <= lv_obj_get_width(stage));
                for (uint32_t x = 0; x < image->header.w; x++) {
                    const lv_color32_t c = lv_canvas_get_px(canvas, x, 0);
                    if (c.red > 180) {
                        hot = true;
                        hot_x = (int)x;
                    }
                }
            }
            step("the measured peak survives pixel aggregation", hot);
            if (hot_x >= 0) {
                lv_area_t bounds;
                lv_obj_get_coords(canvas, &bounds);
                const int scale = lv_obj_get_width(canvas) / image->header.w;
                const int x = bounds.x1 + hot_x * scale + scale / 2;
                tap(x, bounds.y1 + 8, 35);
                lv_obj_t *reading = find_by_text(lv_screen_active(), label);
                step("tap pins the strongest actual frequency in the column",
                    reading && (lv_color_to_u32(lv_obj_get_style_text_color(reading, LV_PART_MAIN)) &
                                   0xffffff) == 0xe6edf3);
                tap(x, bounds.y1 + 8, 35);
            }
            if (i + 1 == sizeof carriers / sizeof carriers[0]) {
                espectro_shot(wide, "waterfall");
            }
            step("return to bars", click_text("Barras"));
            settle(20);
        }
        espectro_shot(wide, "bars");
        step("open waterfall for gap input", click_text("Cascada"));
        settle(80);
        lv_obj_t *gap_canvas = espectro_canvas(lv_screen_active());
        const lv_image_dsc_t *gap_image = gap_canvas ? lv_canvas_get_image(gap_canvas) : NULL;
        int gaps = 0, last_gap = -100;
        if (gap_image && gap_image->header.w) {
            lv_area_t bounds;
            lv_obj_get_coords(gap_canvas, &bounds);
            const int scale = lv_obj_get_width(gap_canvas) / gap_image->header.w;
            for (uint32_t x = 0; x < gap_image->header.w && gaps < 2; x++) {
                const lv_color32_t c = lv_canvas_get_px(gap_canvas, x, 0);
                /* RGB565's quantisation of the hatch background #161b22.
                 * Locate the drawn gap, rather than repeating plot geometry. */
                if (c.red != 16 || c.green != 24 || c.blue != 32 || (int)x - last_gap < 80) {
                    continue;
                }
                last_gap = (int)x;
                tap(bounds.x1 + (int)x * scale + scale / 2, bounds.y1 + 8, 35);
                step("gap tap names the correct excluded interval",
                    says(gaps == 0 ? "361 – 378 MHz" : "481 – 749 MHz"));
                step("gap explanation describes the sweep exclusion",
                    says("Este tramo queda fuera de los rangos del barrido ampliado."));
                espectro_shot(wide, gaps == 0 ? "gap-low" : "gap-high");
                gaps++;
            }
        }
        step("both gaps can be tapped", gaps == 2);
        const int fonts = s_audit_bad, clips = s_clip_bad;
        audit_all_layers("espectro", "es");
        check_clipping(lv_screen_active(), "espectro");
        step("text fits and glyphs resolve", fonts == s_audit_bad && clips == s_clip_bad);
        os_ui_set_rotation_mode(wide ? 0 : 90);
        settle(100);
        lv_obj_t *canvas = espectro_canvas(lv_screen_active());
        step("rotation preserves all frequencies", board_sim_spectrum_frequencies(freqs, 576) == 532);
        step("rotated plot retains its gap explanation", says("481 – 749 MHz"));
        settle(80);
        canvas = espectro_canvas(lv_screen_active());
        const lv_image_dsc_t *image = canvas ? lv_canvas_get_image(canvas) : NULL;
        step("rotated plot has pixels", image && image->header.w && image->header.h);
        {
            /* A real finger at the very edges of a tab: all of its 88 px
             * answer, not only the word. */
            lv_obj_t *wl = find_by_text(lv_screen_active(), "Cascada");
            lv_obj_t *bl = find_by_text(lv_screen_active(), "Barras");
            lv_area_t wa = {0}, ba = {0};
            if (wl) {
                lv_obj_get_coords(lv_obj_get_parent(wl), &wa);
            }
            if (bl) {
                lv_obj_get_coords(lv_obj_get_parent(bl), &ba);
            }
            tap((wa.x1 + wa.x2) / 2, wa.y1 + 4, 35);
            settle(20);
            lv_obj_t *cv = espectro_canvas(lv_screen_active());
            step("a tap at the top edge of the waterfall tab selects it", wl && cv && !lv_obj_is_hidden(cv));
            tap((ba.x1 + ba.x2) / 2, ba.y2 - 4, 35);
            settle(20);
            cv = espectro_canvas(lv_screen_active());
            step("a tap at the bottom edge of the bars tab selects it", bl && cv && lv_obj_is_hidden(cv));
            lv_obj_t *pl = find_by_text(lv_screen_active(), LV_SYMBOL_PAUSE);
            lv_area_t pa = {0};
            if (pl) {
                lv_obj_get_coords(lv_obj_get_parent(pl), &pa);
            }
            tap((pa.x1 + pa.x2) / 2, pa.y1 - 8, 35);
            settle(20);
            step("a tap just above Pause pauses", pl && says(LV_SYMBOL_PLAY));
            tap((pa.x1 + pa.x2) / 2, pa.y2 + 8, 35);
            settle(20);
            step("a tap just below it resumes", says(LV_SYMBOL_PAUSE));
        }
        for (int trip = 0; trip < 3; trip++) {
            step("select bars or waterfall before a return trip",
                click_text(trip == 1 ? "Cascada" : "Barras"));
            settle(20);
            espectro_change_band("Panorama", "2,4 GHz");
            step("2.4 GHz owns the radio after panorama",
                board_nrf_running() && !board_subghz_spectrum_running() && says("nRF24L01+"));
            step("pause responds after returning to 2.4 GHz",
                click_text(espectro_pause()) && says(espectro_resume()));
            step("resume responds after returning to 2.4 GHz",
                click_text(espectro_resume()) && says(espectro_pause()));
            espectro_shot(!wide, "return-24");
            espectro_change_band("2,4 GHz", "Panorama");
            step("panorama owns the radio after 2.4 GHz",
                !board_nrf_running() && board_subghz_spectrum_running() && says("CC1101") &&
                    board_sim_spectrum_frequencies(freqs, 576) == 532);
        }
        os_app_open("launcher");
        board_sim_spectrum_carrier(0);
    }
    espectro_sdr_story(0);
    espectro_sdr_story(1);
    if (board_lora_spectrum_available()) {
        espectro_lr2021_story();
    } else if (board_lora_sweep_available()) {
        espectro_sx1262_story();
    }
    os_ui_set_keyboard_landscape(keyboard_was);
    os_ui_keyboard_landscape_apply(board_keyboard_attached());
    os_ui_set_rotation_mode(rotation_was);
    os_i18n_set_lang(lang_was);
    printf("Espectro: %d failure(s)\n", s_story_fail);
    return s_story_fail ? 1 : 0;
}
