/* Real app callbacks and storage with independent NEC/RAW fixtures. RMT alone
 * is replaced; universal progress counts successful simulated transmissions. */
#include "svc_infrared.h"
extern void infrared_sim_inject(const uint32_t *, size_t);
extern unsigned infrared_sim_sent(void);
extern void infrared_sim_tx_delay(unsigned);
extern void infrared_sim_fail_rx(void);
extern size_t infrared_sim_string_count(void);
extern const char *infrared_sim_string(size_t, size_t);
static ir_model_t ir_test_model;
enum {
    I_CAPTURE,
    I_LISTEN,
    I_RECORD,
    I_STOP,
    I_NEW,
    I_SAVE,
    I_SEND,
    I_MANDOS,
    I_FILES,
    I_UNIVERSALS,
    I_POWER,
    I_PAUSE,
    I_RESPONDED,
    I_MATCH_SAVE,
    I_CLOSE,
    I_RAW,
    I_DECODE,
    I_ADD_BUTTON
};
static const char *IR_LABELS[2][18] = {
    {"Capture", "Listen", "Record RAW", "Stop", "New remote", "Save", "Send", "Remotes", "Files",
        "Universals", "Power", "Pause", "It responded", "Save button", "Close", "RAW", "Decode",
        "Add button"},
    {"Capturar", "Escuchar", "Grabar RAW", "Detener", "Nuevo mando", "Guardar", "Enviar", "Mandos",
        "Archivos", "Universales", "Encendido", "Pausar", "Ha respondido", "Guardar botón", "Cerrar", "RAW",
        "Decodificar", "Añadir botón"}};
static const char *ir_t(int index)
{
    return IR_LABELS[os_i18n_lang() == OS_LANG_ES][index];
}
static bool ir_wait_state(ir_state_t state, int frames)
{
    for (int i = 0; i < frames; i++) {
        settle(1);
        if (svc_ir_get(&ir_test_model) && ir_test_model.state == state) {
            return true;
        }
    }
    return false;
}
static bool ir_wait_text(const char *text, int frames)
{
    for (int i = 0; i < frames; i++) {
        settle(1);
        if (sg_find(lv_screen_active(), text) || sg_find(lv_layer_top(), text)) {
            return true;
        }
    }
    return false;
}
static void ir_shot(int orientation, const char *name)
{
    settle(60);
    int clips = s_clip_bad, touch = s_small_target, scroll = s_scroll_stuck;
    /* Validation deliberately scrolls lists. Photograph the initial screen. */
    const char *directory = getenv("AETHER_INFRARED_SHOTS");
    if (directory) {
        char path[384];
        snprintf(path, sizeof(path), "%s/%s-%s.bmp", directory, orientation ? "landscape" : "portrait", name);
        step("write infrared simulator screenshot", os_ui_sim_screenshot(path));
    }
    lv_obj_t *view = sg_find(lv_screen_active(), ir_t(I_CAPTURE));
    while (view) {
        lv_obj_t *parent = lv_obj_get_parent(view);
        if (parent && lv_obj_get_parent(parent) == lv_screen_active()) {
            break;
        }
        view = parent;
    }
    if (view) {
        check_clipping(view, "infrared");
        check_touch(view, "infrared", "app", 0);
        check_scroll(view, "infrared", 0);
    }
    check_clipping(lv_layer_top(), "infrared");
    check_touch(lv_layer_top(), "infrared", "modal", 0);
    audit_all_layers("infrared", name);
    step("infrared labels, actions and scrolling fit",
        view && clips == s_clip_bad && touch == s_small_target && scroll == s_scroll_stuck);
}
static void ir_field_set(unsigned index, const char *text)
{
    lv_obj_t *field = sg_field(lv_layer_top(), &index);
    step("infrared text field exists", field != NULL);
    if (field) {
        lv_textarea_set_text(field, text);
    }
}
/* The universal libraries: missing, offline, corrupt, throttled + cancel, then
 * downloaded from a local server and compared with the vendored files. */
static const char *ir_lang(const char *en, const char *es)
{
    return os_i18n_lang() == OS_LANG_ES ? es : en;
}
static bool ir_wait_library(ir_lib_state_t state, unsigned ready, int frames)
{
    for (int i = 0; i < frames; i++) {
        settle(1);
        if (svc_ir_get(&ir_test_model) && ir_test_model.universals.state == state &&
            (ir_test_model.universals.ready & ready) == ready) {
            return true;
        }
    }
    return false;
}
static bool ir_wait_gone(const char *text, int frames)
{
    for (int i = 0; i < frames; i++) {
        settle(1);
        if (!sg_find(lv_screen_active(), text)) {
            return true;
        }
    }
    return false;
}
static void ir_serve_from(const char *folder)
{
    char base[192];
    ir_universal_url(0, base, sizeof(base));
    base[strlen(base) - strlen("tv.ir")] = 0;
    char rule[512];
    snprintf(rule, sizeof(rule), "%s=>%s/%s/", base, getenv("AETHER_IR_SERVER"), folder);
    setenv("AETHER_SIM_HTTP_REWRITE", rule, 1);
}
static void ir_network(bool online)
{
    if (online) {
        unsetenv("AETHER_SIM_OFFLINE");
        setenv("AETHER_LAN_FIXTURE", "1", 1);
    } else {
        unsetenv("AETHER_LAN_FIXTURE");
        setenv("AETHER_SIM_OFFLINE", "1", 1);
    }
    /* net_stub caches its answer for a second; keep the UI pumping meanwhile. */
    for (time_t until = time(NULL) + 2; time(NULL) < until;) {
        settle(5);
    }
}
static bool ir_same_as_vendored(size_t i)
{
    char a[256];
    char b[256];
    snprintf(a, sizeof(a), "/sdcard/infrared/universals/%s.ir", ir_universal_assets[i].name);
    snprintf(b, sizeof(b), "%s/%s.ir", getenv("AETHER_IR_ASSETS"), ir_universal_assets[i].name);
    FILE *fa = fopen(a, "rb");
    FILE *fb = fopen(b, "rb");
    bool same = fa && fb;
    while (same) {
        int ca = fgetc(fa);
        int cb = fgetc(fb);
        same = ca == cb;
        if (ca == EOF || cb == EOF) {
            break;
        }
    }
    if (fa) {
        fclose(fa);
    }
    if (fb) {
        fclose(fb);
    }
    return same;
}
static void ir_remove_universals(void)
{
    for (size_t i = 0; i < IR_UNIVERSAL_COUNT; i++) {
        char path[128];
        snprintf(path, sizeof(path), "/sdcard/infrared/universals/%s.ir", ir_universal_assets[i].name);
        remove(path);
        strcat(path, ".part");
        remove(path);
    }
}
static void ir_library_test(int orientation)
{
    const char *download = ir_lang("Download", "Descargar");
    const char *retry = ir_lang("Try again", "Reintentar");
    step("library server and assets given", getenv("AETHER_IR_SERVER") && getenv("AETHER_IR_ASSETS"));
    step("universals open without libraries", sg_click(ir_t(I_UNIVERSALS)));
    step("missing card shown",
        ir_wait_text(ir_lang("Universal code libraries aren't on the card.",
                         "Las bibliotecas de códigos universales no están en la tarjeta."),
            600));
    step("rows say not downloaded", ir_wait_text(ir_lang("Not downloaded", "Sin descargar"), 100));
    ir_shot(orientation, "12a-library-missing");

    ir_network(false);
    step("download while offline", sg_click(download));
    step("offline download fails", ir_wait_library(IR_LIB_FAILED, 0, 2000) &&
                                       ir_test_model.universals.error == OS_FETCH_E_OFFLINE);
    ir_shot(orientation, "12b-library-offline");

    ir_network(true);
    ir_serve_from("bad");
    step("retry against a corrupted file", sg_click(retry));
    step("corrupted library rejected", ir_wait_library(IR_LIB_FAILED, 0, 3000) &&
                                           ir_test_model.universals.error == OS_FETCH_E_CORRUPT &&
                                           !(ir_test_model.universals.ready & 1));
    struct stat st;
    step("nothing of the corrupt file is left", stat("/sdcard/infrared/universals/tv.ir", &st) &&
                                                    stat("/sdcard/infrared/universals/tv.ir.part", &st));

    ir_serve_from("slow");
    step("retry against a slow server", sg_click(retry));
    step("first library lands mid-download", ir_wait_library(IR_LIB_DOWNLOADING, 1, 5000));
    ir_shot(orientation, "12c-library-downloading");
    step("cancel the download", sg_click(ir_lang("Cancel", "Cancelar")));
    step("cancel returns to not downloaded", ir_wait_library(IR_LIB_IDLE, 1, 5000) &&
                                                 ir_test_model.universals.error == OS_FETCH_E_CANCELLED &&
                                                 ir_test_model.universals.ready != IR_LIB_ALL);

    /* The service is idle; let the view leave its download state before tapping. */
    step("view leaves the download",
        ir_wait_gone(ir_lang("Downloading libraries…", "Descargando bibliotecas…"), 600));
    settle(30);
    ir_serve_from("good");
    if (orientation) {
        /* Landscape shows the selected device; a missing one brings the card. */
        static const char *names[2][IR_UNIVERSAL_COUNT] = {
            {"Television", "Audio system", "Projector", "Air conditioner"},
            {"Televisor", "Equipo de audio", "Proyector", "Aire acondicionado"}};
        unsigned missing = 0;
        while (missing < IR_UNIVERSAL_COUNT && (ir_test_model.universals.ready & (1u << missing))) {
            missing++;
        }
        step("pick a device not downloaded",
            missing < IR_UNIVERSAL_COUNT && sg_click(names[os_i18n_lang() == OS_LANG_ES][missing]));
    }
    ir_shot(orientation, "12d-library-partial");
    step("download the rest", sg_click(download));
    step("every library on the card", ir_wait_library(IR_LIB_IDLE, IR_LIB_ALL, 5000) &&
                                          ir_test_model.universals.error == OS_FETCH_OK);
    for (size_t i = 0; i < IR_UNIVERSAL_COUNT; i++) {
        step("downloaded library equals the vendored file", ir_same_as_vendored(i));
    }
    step("card gone once complete", ir_wait_gone(ir_lang("Not downloaded", "Sin descargar"), 600));
    unsetenv("AETHER_SIM_HTTP_REWRITE");
    unsetenv("AETHER_LAN_FIXTURE");
    step("mandos tab after library test", sg_click(ir_t(I_MANDOS)));
    settle(80);
}
static bool ir_modal_gone(int frames)
{
    for (int i = 0; i < frames; i++) {
        settle(1);
        if (!os_modal_is_open()) {
            return true;
        }
    }
    return false;
}
static int run_infrared_test(void)
{
    for (int i = 0; i < 3000 && !os_app_count(); i++) {
        settle(1);
    }
    if (!os_app_count() || !board_sd_mounted()) {
        return 1;
    }
    harness_unlock();
    os_i18n_set_lang(getenv("AETHER_INFRARED_SPANISH") ? OS_LANG_ES : OS_LANG_EN);
    os_ui_set_keyboard_landscape(false);
    os_ui_keyboard_landscape_apply(board_keyboard_attached());
    const os_app_t *app = os_app_find("infrared");
    step("infrared requires SD", app && app->needs_sd);
    uint32_t nec[67] = {9000, 4500};
    const uint32_t wire = 0xed12ff00;
    for (int i = 0; i < 32; i++) {
        nec[2 + i * 2] = 560;
        nec[3 + i * 2] = (wire & (1u << i)) ? 1690 : 560;
    }
    nec[66] = 560;
    for (int orientation = 0; orientation < 2; orientation++) {
        os_app_home();
        settle(60);
        os_ui_set_rotation_mode(orientation ? 90 : 0);
        settle(80);
        mkdir("/sdcard/infrared", 0777);
        remove("/sdcard/infrared/library.tsv");
        remove("/sdcard/infrared/library.tsv.bak");
        ir_remove_universals();
        os_app_open("infrared");
        step("infrared opens", !strcmp(os_app_current(), "infrared"));
        step("infrared service initializes", ir_wait_state(IR_IDLE, 3000));
        settle(120);
        ir_shot(orientation, "01-mandos");
        ir_library_test(orientation);
        step("capture tab opens", sg_click(ir_t(I_CAPTURE)));
        settle(80);
        ir_shot(orientation, "02-capture");
        step("listen starts", sg_click(ir_t(I_LISTEN)));
        step("wait for listening", ir_wait_state(IR_LISTENING, 1000));
        settle(120);
        step("no phantom IR signal", svc_ir_get(&ir_test_model) && ir_test_model.state == IR_LISTENING);
        ir_shot(orientation, "03-listen");
        infrared_sim_inject(nec, 67);
        step("known NEC arrives", ir_wait_state(IR_CAPTURED, 1500));
        step("independent NEC address and command", !strcmp(ir_test_model.protocol, "NEC") &&
                                                        ir_test_model.address == 0 &&
                                                        ir_test_model.command == 0x12);
        step("save choices appear", ir_wait_text(ir_t(I_NEW), 1000));
        ir_shot(orientation, "04-review");
        step("new remote form opens", sg_click(ir_t(I_NEW)));
        settle(80);
        ir_field_set(0, "TV salón");
        ir_field_set(1, "Encendido");
        ir_shot(orientation, "05-save");
        os_ui_set_rotation_mode(orientation ? 0 : 90);
        settle(160);
        unsigned index = 0;
        lv_obj_t *f = sg_field(lv_layer_top(), &index);
        step("rotation preserves remote draft", f && !strcmp(lv_textarea_get_text(f), "TV salón"));
        index = 1;
        f = sg_field(lv_layer_top(), &index);
        step("rotation preserves button draft", f && !strcmp(lv_textarea_get_text(f), "Encendido"));
        os_ui_set_rotation_mode(orientation ? 90 : 0);
        settle(160);
        step("save learned button", sg_click(ir_t(I_SAVE)));
        step("save form closes", ir_modal_gone(1500));
        step("saved remote controls appear", ir_wait_text(ir_t(I_ADD_BUTTON), 1000));
        unsigned sent = infrared_sim_sent();
        step("send named button", sg_click("Encendido"));
        settle(200);
        step("named button reaches transmit seam", infrared_sim_sent() > sent);
        ir_shot(orientation, "06-remote");
        svc_ir_get(&ir_test_model);
        step("one saved remote and button",
            ir_test_model.library.remote_count == 1 && ir_test_model.library.button_count == 1);
        char path[224];
        snprintf(path, sizeof(path), "/sdcard/infrared/%s", ir_test_model.library.buttons[0].file);
        ir_reader_t *reader = ir_reader_open(path);
        ir_signal_t stored = {0};
        step("saved IR is a Flipper record", reader && ir_reader_next(reader, &stored) == 1 &&
                                                 stored.message.protocol == InfraredProtocolNEC &&
                                                 stored.message.command == 0x12);
        ir_signal_clear(&stored);
        ir_reader_close(reader);
        const char *extra_names[] = {"Volumen +", "Volumen −", "Silencio"};
        for (unsigned extra = 0; extra < 3; extra++) {
            step("add button captures into selected remote", sg_click(ir_t(I_ADD_BUTTON)));
            step("add button listens", ir_wait_state(IR_LISTENING, 1000));
            uint32_t more[67] = {9000, 4500};
            unsigned command = 0x13 + extra;
            uint32_t bits = 0x0000ff00u | (command << 16) | ((command ^ 255u) << 24);
            for (int i = 0; i < 32; i++) {
                more[2 + i * 2] = 560;
                more[3 + i * 2] = (bits & (1u << i)) ? 1690 : 560;
            }
            more[66] = 560;
            infrared_sim_inject(more, 67);
            step("additional NEC captured", ir_wait_state(IR_CAPTURED, 1000));
            settle(100);
            char add[128];
            snprintf(add, sizeof(add), "%sTV salón", os_i18n_lang() == OS_LANG_ES ? "Añadir a " : "Add to ");
            step("existing remote save form", sg_click(add));
            settle(80);
            unsigned second = 1;
            step("existing remote only asks for button", sg_field(lv_layer_top(), &second) == NULL);
            ir_field_set(0, extra_names[extra]);
            step("save additional button", sg_click(ir_t(I_SAVE)));
            step("additional button saved", ir_modal_gone(1200));
            settle(100);
        }
        svc_ir_get(&ir_test_model);
        step("four-button remote uses two-column controls", ir_test_model.library.button_count == 4);
        ir_shot(orientation, "06a-four-buttons");

        step("capture tab for RAW", sg_click(ir_t(I_CAPTURE)));
        settle(60);
        step("RAW recording starts", sg_click(ir_t(I_RECORD)));
        step("recording state", ir_wait_state(IR_RECORDING, 1000));
        const uint32_t raw[] = {2000, 1000, 450, 350, 800, 700, 600};
        infrared_sim_inject(raw, 7);
        settle(160);
        step("RAW waveform kept", svc_ir_get(&ir_test_model) && ir_test_model.pulses == 7);
        ir_shot(orientation, "07-record");
        step("stop RAW recording", sg_click(ir_t(I_STOP)));
        step("RAW review", ir_wait_state(IR_CAPTURED, 1000));
        settle(80);
        step("RAW remains undecoded", !strcmp(ir_test_model.protocol, "RAW"));
        ir_shot(orientation, "08-raw-review");
        step("save RAW to new remote", sg_click(ir_t(I_NEW)));
        settle(80);
        ir_field_set(0, "Ventilador");
        ir_field_set(1, "Velocidad");
        step("save RAW", sg_click(ir_t(I_SAVE)));
        step("RAW save finishes", ir_modal_gone(1000));
        settle(120);

        /* A hand-authored multi-button .ir fixture, including RAW. */
        FILE *fixture = fopen("/sdcard/infrared/import.ir", "w");
        const char *text =
            "Filetype: IR signals file\nVersion: 1\n#\nname: Volumen +\ntype: parsed\nprotocol: "
            "NEC\naddress: 00 00 00 00\ncommand: 13 00 00 00\n#\nname: Raw fixture\ntype: raw\nfrequency: "
            "38000\nduty_cycle: 0.330000\ndata: 2000 1000 450 350 800 700 600\n";
        step("write independent multi-button file", fixture && fputs(text, fixture) >= 0);
        if (fixture) {
            fclose(fixture);
        }
        os_app_home();
        settle(80);
        os_app_open("infrared");
        step("reopen loads saved library", ir_wait_state(IR_IDLE, 1500));
        settle(140);
        svc_ir_get(&ir_test_model);
        step("remotes persist", ir_test_model.library.remote_count == 2);
        step("files tab opens", sg_click(ir_t(I_FILES)));
        settle(180);
        ir_shot(orientation, "09-files");
        step("multi-button file opens", sg_click("import.ir"));
        settle(180);
        step("file has both buttons", svc_ir_get(&ir_test_model) && ir_test_model.file_button_count == 2);
        sent = infrared_sim_sent();
        step("send parsed file button", sg_click("Volumen +"));
        settle(120);
        step("parsed file transmits", infrared_sim_sent() > sent);
        step("send RAW file button", sg_click("Raw fixture"));
        settle(140);
        ir_shot(orientation, "10-file");
        step("RAW detail opens", sg_click("RAW"));
        settle(140);
        ir_shot(orientation, "11-raw");
        step("offline decode runs", sg_click(ir_t(I_DECODE)));
        settle(180);
        step("unknown timings remain RAW",
            svc_ir_get(&ir_test_model) && !strcmp(ir_test_model.protocol, "RAW"));
        if (os_modal_is_open()) {
            sg_click(ir_t(I_CLOSE));
        }

        step("mandos tab returns", sg_click(ir_t(I_MANDOS)));
        settle(80);
        step("universals entry opens", sg_click(ir_t(I_UNIVERSALS)));
        settle(80);
        ir_shot(orientation, "12-universals");
        if (!orientation) {
            step("select TV universal", sg_click(os_i18n_lang() == OS_LANG_ES ? "Televisor" : "Television"));
            settle(80);
        }
        step("universal Power starts", sg_click(ir_t(I_POWER)));
        step("universal worker runs", ir_wait_state(IR_UNIVERSAL, 1500));
        settle(130);
        step("pause universal", sg_click(ir_t(I_PAUSE)));
        settle(100);
        svc_ir_get(&ir_test_model);
        size_t stopped = ir_test_model.universal_progress;
        settle(150);
        svc_ir_get(&ir_test_model);
        step("pause freezes transmitted-code counter",
            ir_test_model.paused && stopped == ir_test_model.universal_progress && stopped > 0);
        ir_shot(orientation, "13-universal-paused");
        step("manual response selects code", sg_click(ir_t(I_RESPONDED)));
        step("code selected", ir_wait_state(IR_MATCH, 1000));
        settle(100);
        ir_shot(orientation, "14-match");
        step("selected code can be saved", sg_click(ir_t(I_MATCH_SAVE)));
        settle(80);
        step("new remote from universal", sg_click(ir_t(I_NEW)));
        settle(80);
        ir_field_set(0, "Universal TV");
        step("save universal code", sg_click(ir_t(I_SAVE)));
        step("universal code saved", ir_modal_gone(1500));
        settle(100);
        svc_ir_get(&ir_test_model);
        step("universal becomes a regular remote",
            ir_test_model.library.remote_count == 3 && ir_test_model.library.button_count == 6);
        os_app_home();
        settle(100);
        svc_ir_get(&ir_test_model);
        step("leaving stops IR activity", ir_test_model.state == IR_IDLE);
    }
    os_app_open("infrared");
    step("IR reopens for cancellation regression", ir_wait_state(IR_IDLE, 1500));
    settle(120);
    infrared_sim_tx_delay(1000);
    ir_request_t start = {.command = IR_UNIVERSAL_START, .device = 0};
    snprintf(start.key, sizeof(start.key), "Power");
    step("start delayed first universal", svc_ir_submit(&start) != 0);
    bool attempted = false;
    for (int i = 0; i < 500; i++) {
        settle(1);
        if (svc_ir_get(&ir_test_model) && ir_test_model.universal_current == 1 &&
            ir_test_model.state == IR_UNIVERSAL) {
            attempted = true;
            break;
        }
    }
    step("candidate published before long TX completes", attempted && ir_test_model.universal_progress == 0);
    step("confirm response during first TX",
        svc_ir_submit(&(ir_request_t){.command = IR_UNIVERSAL_FOUND}) != 0);
    step("early response retains candidate", ir_wait_state(IR_MATCH, 1500));
    /* First Power record in the pinned TV library: SIRC, address 01, command 15. */
    step("early selected code matches independent library record",
        !strcmp(ir_test_model.protocol, "SIRC") && ir_test_model.address == 1 &&
            ir_test_model.command == 0x15 && ir_test_model.universal_progress == 0);
    unsigned before_burst = infrared_sim_sent(), queued = 0;
    for (int i = 0; i < 7; i++) {
        ir_request_t send = {.command = IR_SEND_PENDING};
        for (int attempt = 0; attempt < 20; attempt++) {
            if (svc_ir_submit(&send)) {
                queued++;
                break;
            }
            settle(1);
        }
    }
    step("queue a burst of send taps", queued == 7);
    os_app_home();
    step("close cancels queued transmissions", ir_wait_state(IR_IDLE, 2000));
    settle(80);
    step("no queued send escapes cancellation", infrared_sim_sent() == before_burst);
    os_app_open("infrared");
    step("reopen after send burst", ir_wait_state(IR_IDLE, 1500));
    settle(120);
    infrared_sim_tx_delay(2);
    step("capture menu for overflow regression", sg_click(ir_t(I_CAPTURE)));
    settle(80);
    step("RAW starts for overflow regression", sg_click(ir_t(I_RECORD)));
    step("overflow capture active", ir_wait_state(IR_RECORDING, 1000));
    infrared_sim_fail_rx();
    step("RX overflow reported", ir_wait_state(IR_FAILED, 1000));
    settle(120);
    step("RX error modal can be closed", sg_click(ir_t(I_CLOSE)));
    settle(80);
    step("RX failure returns to capture menu", sg_find(lv_screen_active(), ir_t(I_LISTEN)) != NULL);
    os_app_home();
    settle(80);
    for (size_t lang = 0; lang < OS_LANG_COUNT; lang++) {
        for (size_t id = 0; id < infrared_sim_string_count(); id++) {
            const char *text = infrared_sim_string(lang, id);
            audit_text(text, &aether_font_20, "infrared", LANG_NAME[lang], "translation");
            audit_text(text, &aether_font_26, "infrared", LANG_NAME[lang], "translation");
            audit_text(text, &aether_font_32, "infrared", LANG_NAME[lang], "translation");
        }
    }
    step("infrared font audit clean", s_audit_bad == 0 && s_theme_bad == 0);
    printf("infrared UI: %s\n", s_story_fail ? "FAILED" : "all checks passed");
    return s_story_fail ? 1 : 0;
}
