/*
 * The microSD file service (docs/FILE-SERVICE.md): one task reads frames from
 * the serial port and answers each in turn, so requests are handled in the
 * order they were sent and a computer may send several before the first
 * answer comes back.
 *
 * Access is the person's to give, on the screen: ACCESS opens a question, and
 * until it is answered "Allow" every request but HELLO is refused. Access ends
 * when the device locks and after IDLE_MS without a request, so a cable left
 * plugged in does not keep the card open.
 *
 * The question can be turned off (os_filesvc_set_usb_ask()): ACCESS from the
 * cable is then granted at once on an unlocked device, and everything else
 * above still holds.
 *
 * TWO PORTS, ONE SESSION. The serial port and, on the device, the Bluetooth
 * peripheral's tunnel (svc_periph.h) each have a task and a parser; requests
 * are handled one at a time under s_handling, and each answer goes back
 * through the port its request came in on. Access belongs to the port that
 * was allowed: a request from the other one is refused until it asks, and
 * asking moves the session (and ends a transfer in progress).
 *
 * BLUETOOTH ASKS NOTHING. Its tunnel exists only while the person has
 * "Connect over Bluetooth" open on this unlocked screen and the peer has
 * either typed the pairing code shown there or was remembered from doing so:
 * that is the consent a question would ask for, given on the device itself.
 * A cable needs the question because it can be plugged in unseen. The
 * Bluetooth session's access ends with its encrypted link.
 *
 * A file is written as <path>.part, hashed as it arrives, and renamed over
 * <path> only once PUT_END's SHA-256 matches: a cable pulled halfway, or a
 * byte the line changed, never leaves a half-written app where the loader
 * would find it. A change under apps/ reads the apps again, so Home shows
 * what was installed or removed without a restart.
 */
#include "os_filesvc.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "board.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "filesvc_port.h"
#include "filesvc_proto.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "os_appload.h"
#include "os_busy.h"
#include "os_i18n.h"
#include "os_lock.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_power.h"
#include "os_ui.h"
#include "os_update.h"
#ifdef ESP_PLATFORM
#include "svc_periph.h"
#endif

#include "os_filesvc_i18n_F.inc"

#define ROOT        "/sdcard"
#define IDLE_MS     (10 * 60 * 1000)
#define ASK_MS      (60 * 1000)
#define TASK_STACK  (8 * 1024)
#define TASK_PRIO   3 /* below LVGL (OS_UI_TASK_PRIO): it takes os_ui_lock() */
#define FULL_MAX    (sizeof ROOT + FILESVC_PATH_MAX + 1) /* "/sdcard/" and a path */
#define OUT_MAX     (FILESVC_DATA_MAX + 256)

#define C_TEXT   0xe6edf3
#define C_MUTED  0x7d8590
#define C_ACCENT 0x1f6feb
#define C_LINK   0x58a6ff

static const char *TAG = "filesvc";

/* The line rates BAUD accepts: the ones measured on V1's CH343 bridge
 * (docs/FILE-SERVICE.md §2). A rate the client picks has to be heard within
 * CONFIRM_MS (BOOT_CONFIRM_MS when it was set for this start, which includes
 * booting), and the line goes back to FILESVC_BAUD_BASE after QUIET_MS with no
 * frame, so a client that left, or a rate that does not work, never leaves the
 * port deaf to the next one, which starts at the base rate. */
static const uint32_t BAUDS[] = {115200, 460800, 921600, 1500000, 3000000};
#define CONFIRM_MS      (5 * 1000)
#define BOOT_CONFIRM_MS (30 * 1000)
#define QUIET_MS        (30 * 1000)
#define NVS_NS          "filesvc"
#define NVS_NEXT        "next_baud"
#define NVS_ASK         "usb_ask"

static const filesvc_port_t *s_port;     /* the serial port: the line rate is its */
#ifdef ESP_PLATFORM
static const filesvc_port_t BLE_PORT;    /* the Bluetooth tunnel, below */
#endif
static const filesvc_port_t *s_cur;      /* the port of the request being handled */
static const filesvc_port_t *s_owner;    /* the port that was allowed access */
static SemaphoreHandle_t s_handling;
static filesvc_reader_t *s_rd;
static uint8_t *s_wire;
static uint8_t *s_out;
static size_t s_out_len;

static uint32_t s_baud = FILESVC_BAUD_BASE;
static uint32_t s_baud_pending;  /* BAUD answered: switch once the answer is out */
static int64_t s_confirm_by;     /* when the rate must have been heard; 0 = heard */
static int64_t s_heard_us;       /* the last frame */
static bool s_next_saved;        /* a next-start rate is in NVS */

static int s_access = FILESVC_ACCESS_NONE;
static int64_t s_last_us;
static int64_t s_last_wake_us; /* when a request last counted as activity */
static volatile int s_answer; /* -1 waiting, 0 no, 1 yes */
static volatile bool s_usb_ask = true; /* Settings: ask on the screen (NVS_ASK) */
static bool s_unasked;                 /* this access was granted without the question */

/* The file being written. */
static struct {
    FILE *f;
    char path[FULL_MAX];
    char part[FULL_MAX + sizeof ".part"];
    uint32_t size, done;
    bool under_apps;
    mbedtls_sha256_context sha;
} s_put;

/* The system image being installed: its bytes go straight to os_update. */
#define INSTALL_QUIET_MS (15 * 1000) /* no data for this long: the sender is gone */
#define NOTICE_MS        (20 * 1000) /* a notice the reset never came for goes away */
static struct {
    bool active;
    bool bluetooth;
    uint32_t size, done;
    int64_t last_us;
    fw_info_t info;
} s_inst;

/* The file last read, kept open: a file is read in many READs. */
static struct {
    FILE *f;
    char path[FULL_MAX];
} s_get;

static const char *T(int id)
{
    const char *s = F_STR[os_i18n_lang()][id];
    return s ? s : F_STR[OS_LANG_EN][id];
}

/* --- the request's payload ------------------------------------------------ */

typedef struct {
    const uint8_t *p;
    size_t n;
    bool bad;
} in_t;

static uint32_t in_u32(in_t *in)
{
    if (in->n < 4) {
        in->bad = true;
        return 0;
    }
    const uint32_t v = (uint32_t)in->p[0] | (uint32_t)in->p[1] << 8 | (uint32_t)in->p[2] << 16 |
                       (uint32_t)in->p[3] << 24;
    in->p += 4;
    in->n -= 4;
    return v;
}

static uint8_t in_u8(in_t *in)
{
    if (in->n < 1) {
        in->bad = true;
        return 0;
    }
    const uint8_t v = in->p[0];
    in->p++;
    in->n--;
    return v;
}

static uint16_t in_u16(in_t *in)
{
    if (in->n < 2) {
        in->bad = true;
        return 0;
    }
    const uint16_t v = (uint16_t)(in->p[0] | in->p[1] << 8);
    in->p += 2;
    in->n -= 2;
    return v;
}

/* A path: one length byte, then the bytes, relative to the card. Written to
 * `full` as the device's path. */
static bool in_path(in_t *in, bool allow_root, char full[FULL_MAX], const char **rel)
{
    if (in->n < 1 || in->n < 1u + in->p[0]) {
        in->bad = true;
        return false;
    }
    const size_t len = in->p[0];
    char path[FILESVC_PATH_MAX + 1];
    if (len > FILESVC_PATH_MAX) {
        in->bad = true;
        return false;
    }
    memcpy(path, in->p + 1, len);
    path[len] = '\0';
    in->p += 1 + len;
    in->n -= 1 + len;
    if (memchr(path, '\0', len) || !filesvc_path_ok(path, allow_root)) {
        in->bad = true;
        return false;
    }
    snprintf(full, FULL_MAX, len ? "%s/%s" : "%s", ROOT, path);
    if (rel) {
        *rel = full + sizeof ROOT; /* past "/sdcard/" */
    }
    return true;
}

/* --- the response ----------------------------------------------------------- */

static void out_begin(uint8_t status)
{
    s_out[0] = status;
    s_out_len = 1;
}

static void out_bytes(const void *p, size_t n)
{
    if (s_out_len + n <= OUT_MAX) {
        memcpy(s_out + s_out_len, p, n);
        s_out_len += n;
    }
}

static void out_u8(uint8_t v)
{
    out_bytes(&v, 1);
}

static void out_u16(uint16_t v)
{
    const uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    out_bytes(b, 2);
}

static void out_u32(uint32_t v)
{
    const uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    out_bytes(b, 4);
}

static void send(uint8_t type, uint8_t seq)
{
    const size_t n = filesvc_frame(type | FILESVC_RESPONSE, seq, s_out, s_out_len, s_wire);
    if (n) {
        s_cur->write(s_wire, n);
    }
}

static uint8_t errno_status(void)
{
    switch (errno) {
    case ENOENT:
    case ENOTDIR:
        return FILESVC_E_NOTFOUND;
    case EEXIST:
        return FILESVC_E_EXISTS;
    case ENOTEMPTY:
        return FILESVC_E_NOTEMPTY;
    default:
        return FILESVC_E_IO;
    }
}

/* --- on the screen ---------------------------------------------------------- */

static lv_obj_t *label(lv_obj_t *parent, const char *str, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, str);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    return l;
}

static void answer_cb(lv_event_t *e)
{
    s_answer = (int)(intptr_t)lv_event_get_user_data(e);
    os_modal_close();
}

static lv_obj_t *button(lv_obj_t *parent, const char *str, bool primary, int answer)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(100), primary ? OS_TOUCH_COMFY : OS_ROW_MIN);
    lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    if (primary) {
        lv_obj_set_style_bg_color(b, lv_color_hex(C_ACCENT), LV_PART_MAIN);
    } else {
        lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
    }
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, str);
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(primary ? 0xffffff : C_LINK), LV_PART_MAIN);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, answer_cb, LV_EVENT_CLICKED, (void *)(intptr_t)answer);
    return b;
}

/* Set when the person presses the scrim around the card: os_modal closes on
 * that tap, and a tap outside is a no. PRESSED, because CLICKED reaches
 * os_modal's handler first and it deletes the scrim. */
static bool s_dismissed;

static void scrim_pressed_cb(lv_event_t *e)
{
    if (lv_event_get_target(e) == lv_event_get_current_target(e)) {
        s_dismissed = true;
    }
}

static void show_question(void);

/* Only the person answers. Deny or a tap outside is a no; the card closed by
 * anything else (the shell starting up, an app's own modal, Esc) is not an
 * answer, so the question comes back once the screen has no other modal. */
static void watch_cb(lv_timer_t *t)
{
    if (s_answer < 0 && !os_modal_is_open()) {
        if (s_dismissed) {
            s_answer = 0;
        } else if (!os_lock_is_locked()) {
            show_question();
        }
    }
    if (s_answer >= 0) {
        lv_timer_delete(t);
    }
}

static bool s_ask_install; /* which question: an install, or access to the card */

static void question_install(lv_obj_t *c)
{
    char title[80];
    char body[256];
    snprintf(title, sizeof title, T(F_INST_TITLE), s_inst.info.version);
    snprintf(body, sizeof body, T(s_inst.bluetooth ? F_INST_BLE : F_INST_USB), esp_app_get_description()->version);
    label(c, AETHER_SYM_UPDATE, &aether_icons_40, C_LINK);
    label(c, title, &aether_font_32, C_TEXT);
    label(c, body, &aether_font_20, C_MUTED);
    button(c, T(F_INSTALL), true, 1);
    button(c, T(F_CANCEL), false, 0);
}

static void show_question(void)
{
    s_dismissed = false;
    lv_obj_t *c = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_add_event_cb(lv_obj_get_parent(c), scrim_pressed_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_set_style_pad_row(c, 16, LV_PART_MAIN);
    if (s_ask_install) {
        question_install(c);
        return;
    }
    label(c, AETHER_SYM_SDCARD, &aether_icons_40, C_LINK);
    label(c, T(F_ASK_TITLE), &aether_font_32, C_TEXT);
    label(c, T(F_ASK_BODY), &aether_font_20, C_MUTED);
    button(c, T(F_ALLOW), true, 1);
    button(c, T(F_DENY), false, 0);
}

static void ask_cb(void *arg)
{
    (void)arg;
    os_power_wake();
    show_question();
    lv_timer_create(watch_cb, 100, NULL);
}

static void close_cb(void *arg)
{
    (void)arg;
    os_modal_close();
}

static void rescan_cb(void *arg)
{
    (void)arg;
    os_appload_rescan();
}

static void on_ui(lv_async_cb_t cb)
{
    os_ui_lock();
    lv_async_call(cb, NULL);
    os_ui_unlock();
}

/* --- requests --------------------------------------------------------------- */

static void get_close(void)
{
    if (s_get.f) {
        fclose(s_get.f);
        s_get.f = NULL;
    }
}

static void put_abort(void)
{
    if (s_put.f) {
        fclose(s_put.f);
        s_put.f = NULL;
        remove(s_put.part);
        mbedtls_sha256_free(&s_put.sha);
    }
}

static void install_abort(os_update_err_t why)
{
    if (s_inst.active) {
        s_inst.active = false;
        os_update_stream_abort(why);
    }
}

/* --- the line rate --------------------------------------------------------- */

static void next_start_rate(uint32_t baud)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (baud) {
        nvs_set_i32(h, NVS_NEXT, (int32_t)baud);
    } else {
        nvs_erase_key(h, NVS_NEXT);
    }
    nvs_commit(h);
    nvs_close(h);
    s_next_saved = baud != 0;
}

static void set_rate(uint32_t baud, int confirm_ms)
{
    if (!s_port->set_baud || !s_port->set_baud(baud)) {
        ESP_LOGW(TAG, "%lu baud: refused by the port", (unsigned long)baud);
        return;
    }
    s_baud = baud;
    s_heard_us = esp_timer_get_time();
    s_confirm_by = baud == FILESVC_BAUD_BASE ? 0 : s_heard_us + (int64_t)confirm_ms * 1000;
}

/* After every read: a rate nobody confirmed, or nobody uses, ends. */
static void rate_tick(void)
{
    if (s_baud == FILESVC_BAUD_BASE) {
        return;
    }
    const int64_t now = esp_timer_get_time();
    if ((s_confirm_by && now > s_confirm_by) || now - s_heard_us > (int64_t)QUIET_MS * 1000) {
        if (s_next_saved) {
            next_start_rate(0);
        }
        set_rate(FILESVC_BAUD_BASE, 0);
        ESP_LOGI(TAG, "back to %u baud", (unsigned)FILESVC_BAUD_BASE);
    }
}

/* A frame arrived whole: the rate works. */
static void rate_heard(void)
{
    s_heard_us = esp_timer_get_time();
    if (s_confirm_by) {
        s_confirm_by = 0;
        ESP_LOGI(TAG, "%lu baud", (unsigned long)s_baud);
    }
    if (s_next_saved) {
        next_start_rate(0); /* used, or the page reopened without a reset */
    }
}

static void do_baud(in_t *in)
{
    const uint32_t baud = in_u32(in);
    const uint8_t flags = in_u8(in);
    bool known = false;
    for (size_t i = 0; i < sizeof BAUDS / sizeof BAUDS[0]; i++) {
        known |= BAUDS[i] == baud;
    }
    if (in->bad || !known || !s_cur->set_baud) {
        out_begin(FILESVC_E_REQUEST);
        return;
    }
    if ((flags & FILESVC_BAUD_NEXT_START) && baud != FILESVC_BAUD_BASE) {
        next_start_rate(baud);
    }
    s_baud_pending = baud; /* the answer goes out at the old rate */
    out_begin(FILESVC_OK);
}

static void do_hello(void)
{
    out_begin(FILESVC_OK);
    out_u16(FILESVC_PROTO);
    out_u16(FILESVC_DATA_MAX);
    out_u8((uint8_t)s_access);
    static const char *const BOARD[] = {"v1", "air", "v2"};
    const board_info_t *bi = board_info();
    const unsigned t = bi ? (unsigned)bi->target : 0;
    char json[512];
    uint64_t total = 0;
    uint64_t free_bytes = 0;
    const bool card = board_sd_mounted() && board_sd_usage(&total, &free_bytes);
    size_t k = (size_t)snprintf(json, sizeof json, "{\"board\":\"%s\",\"version\":\"%s\",\"card\":%s,",
        t < 3 ? BOARD[t] : "?", esp_app_get_description()->version, board_sd_mounted() ? "true" : "false");
    if (card && k < sizeof json) {
        k += (size_t)snprintf(json + k, sizeof json - k, "\"total\":%llu,\"free\":%llu,", (unsigned long long)total,
            (unsigned long long)free_bytes);
    }
#ifdef ESP_PLATFORM
    /* Over Bluetooth: the ATT MTU, so the client writes without response in
     * slices that fit one packet (FILE-SERVICE.md §2). */
    if (s_cur == &BLE_PORT && k < sizeof json) {
        svc_periph_state_t st;
        svc_periph_get(&st);
        k += (size_t)snprintf(json + k, sizeof json - k, "\"mtu\":%u,", (unsigned)st.p.mtu);
    }
#endif
    /* The largest system image INSTALL_BEGIN takes. */
    if (k < sizeof json) {
        k += (size_t)snprintf(json + k, sizeof json - k, "\"install\":%lu,", (unsigned long)os_update_slot_size());
    }
    if (s_cur->set_baud && k < sizeof json) {
        k += (size_t)snprintf(json + k, sizeof json - k, "\"baud\":%lu,\"bauds\":[", (unsigned long)s_baud);
        for (size_t i = 0; i < sizeof BAUDS / sizeof BAUDS[0] && k < sizeof json; i++) {
            k += (size_t)snprintf(json + k, sizeof json - k, "%s%lu", i ? "," : "", (unsigned long)BAUDS[i]);
        }
        if (k < sizeof json) {
            k += (size_t)snprintf(json + k, sizeof json - k, "],");
        }
    }
    if (k < sizeof json) {
        k += os_appload_describe(json + k, sizeof json - k);
    }
    if (k < sizeof json - 1) {
        json[k++] = '}';
    }
    out_bytes(json, k);
}

/* Access given without the question lasts only while the setting allows it. */
static bool access_stands(void)
{
    return s_access == FILESVC_ACCESS_GRANTED && !(s_unasked && s_usb_ask);
}

/* Puts the question on the screen and waits: OK, DENIED (a no, or no answer
 * in ASK_MS) or LOCKED. */
static uint8_t ask(void)
{
    s_answer = -1;
    on_ui(ask_cb);
    const int64_t until = esp_timer_get_time() + (int64_t)ASK_MS * 1000;
    bool locked = false;
    while (s_answer < 0 && esp_timer_get_time() < until && !(locked = os_lock_is_locked())) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (s_answer < 0) {
        s_answer = 0; /* also ends watch_cb */
        on_ui(close_cb);
    }
    if (locked) {
        return FILESVC_E_LOCKED;
    }
    return s_answer == 1 ? FILESVC_OK : FILESVC_E_DENIED;
}

static uint8_t do_access(void)
{
    if (os_lock_is_locked()) {
        return FILESVC_E_LOCKED;
    }
    if (access_stands() && s_owner == s_cur) {
        return FILESVC_OK;
    }
    if (s_inst.active && s_owner != s_cur) {
        return FILESVC_E_BUSY; /* the other port is installing the system */
    }
    /* The other port had the session: it ends here, transfer and all. */
    put_abort();
    get_close();
    s_owner = s_cur;
    s_unasked = false;
#ifdef ESP_PLATFORM
    if (s_cur == &BLE_PORT) {
        s_access = svc_periph_secure() ? FILESVC_ACCESS_GRANTED : FILESVC_ACCESS_NONE;
        ESP_LOGI(TAG, "access over Bluetooth: %s", s_access == FILESVC_ACCESS_GRANTED ? "granted" : "no link");
        return s_access == FILESVC_ACCESS_GRANTED ? FILESVC_OK : FILESVC_E_DENIED;
    }
#endif
    if (!s_usb_ask) {
        s_unasked = true;
        s_access = FILESVC_ACCESS_GRANTED;
        ESP_LOGI(TAG, "access allowed: the question is off in Settings");
        return FILESVC_OK;
    }
    s_access = FILESVC_ACCESS_ASKING;
    s_ask_install = false;
    const uint8_t said = ask();
    s_access = said == FILESVC_OK ? FILESVC_ACCESS_GRANTED : FILESVC_ACCESS_NONE;
    ESP_LOGI(TAG, "access %s", s_access == FILESVC_ACCESS_GRANTED ? "allowed" : "refused");
    return said;
}

static void entry(const char *dir, const char *name, bool *full)
{
    char path[FULL_MAX + 256];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    struct stat st;
    const bool ok = stat(path, &st) == 0;
    const size_t nlen = strnlen(name, 255);
    if (s_out_len + 10 + nlen > FILESVC_DATA_MAX) {
        *full = true;
        return;
    }
    out_u8(ok && S_ISDIR(st.st_mode) ? 1 : 0);
    out_u32(ok ? (uint32_t)st.st_size : 0);
    out_u32(ok ? (uint32_t)st.st_mtime : 0);
    out_u8((uint8_t)nlen);
    out_bytes(name, nlen);
}

static void do_list(in_t *in)
{
    char dir[FULL_MAX];
    if (!in_path(in, true, dir, NULL)) {
        out_begin(FILESVC_E_REQUEST);
        return;
    }
    const uint32_t start = in_u32(in);
    DIR *d = opendir(dir);
    if (!d) {
        out_begin(errno_status());
        return;
    }
    out_begin(FILESVC_OK);
    const size_t head = s_out_len;
    out_u8(0);  /* more */
    out_u16(0); /* count */
    uint16_t count = 0;
    uint32_t index = 0;
    bool full = false;
    const struct dirent *e;
    while ((e = readdir(d)) != NULL && !full) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || index++ < start) {
            continue;
        }
        entry(dir, e->d_name, &full);
        count += !full;
    }
    closedir(d);
    s_out[head] = full ? 1 : 0;
    s_out[head + 1] = (uint8_t)count;
    s_out[head + 2] = (uint8_t)(count >> 8);
}

static void do_stat(in_t *in)
{
    char path[FULL_MAX];
    struct stat st;
    if (!in_path(in, true, path, NULL)) {
        out_begin(FILESVC_E_REQUEST);
    } else if (stat(path, &st) != 0) {
        out_begin(errno_status());
    } else {
        out_begin(FILESVC_OK);
        out_u8(S_ISDIR(st.st_mode) ? 1 : 0);
        out_u32((uint32_t)st.st_size);
        out_u32((uint32_t)st.st_mtime);
    }
}

static void do_read(in_t *in)
{
    char path[FULL_MAX];
    if (!in_path(in, false, path, NULL)) {
        out_begin(FILESVC_E_REQUEST);
        return;
    }
    const uint32_t offset = in_u32(in);
    const uint16_t len = in_u16(in);
    if (in->bad || len > FILESVC_DATA_MAX) {
        out_begin(FILESVC_E_REQUEST);
        return;
    }
    if (!s_get.f || strcmp(s_get.path, path) != 0) {
        get_close();
        s_get.f = fopen(path, "rb");
        if (!s_get.f) {
            out_begin(errno_status());
            return;
        }
        strlcpy(s_get.path, path, sizeof s_get.path);
    }
    if (fseek(s_get.f, (long)offset, SEEK_SET) != 0) {
        get_close();
        out_begin(FILESVC_E_IO);
        return;
    }
    out_begin(FILESVC_OK);
    const size_t n = fread(s_out + s_out_len, 1, len, s_get.f);
    s_out_len += n;
}

static void do_put_begin(in_t *in)
{
    put_abort();
    const char *rel = NULL;
    if (!in_path(in, false, s_put.path, &rel)) {
        out_begin(FILESVC_E_REQUEST);
        return;
    }
    s_put.size = in_u32(in);
    if (in->bad) {
        out_begin(FILESVC_E_REQUEST);
        return;
    }
    s_put.under_apps = strncmp(rel, "apps/", 5) == 0;
    snprintf(s_put.part, sizeof s_put.part, "%s.part", s_put.path);
    get_close();
    s_put.f = fopen(s_put.part, "wb");
    if (!s_put.f) {
        out_begin(errno_status());
        return;
    }
    s_put.done = 0;
    mbedtls_sha256_init(&s_put.sha);
    mbedtls_sha256_starts(&s_put.sha, 0);
    out_begin(FILESVC_OK);
}

static void do_put_data(in_t *in)
{
    const uint32_t offset = in_u32(in);
    if (in->bad || !s_put.f || offset != s_put.done || in->n > s_put.size - s_put.done) {
        put_abort();
        out_begin(in->bad ? FILESVC_E_REQUEST : FILESVC_E_STATE);
        return;
    }
    if (fwrite(in->p, 1, in->n, s_put.f) != in->n) {
        put_abort();
        out_begin(FILESVC_E_IO);
        return;
    }
    mbedtls_sha256_update(&s_put.sha, in->p, in->n);
    s_put.done += (uint32_t)in->n;
    out_begin(FILESVC_OK);
}

static void do_put_end(in_t *in)
{
    if (in->n != 32 || !s_put.f || s_put.done != s_put.size) {
        put_abort();
        out_begin(in->n != 32 ? FILESVC_E_REQUEST : FILESVC_E_STATE);
        return;
    }
    uint8_t sha[32];
    mbedtls_sha256_finish(&s_put.sha, sha);
    mbedtls_sha256_free(&s_put.sha);
    const bool flushed = fflush(s_put.f) == 0;
    fsync(fileno(s_put.f));
    const bool closed = fclose(s_put.f) == 0;
    s_put.f = NULL;
    if (memcmp(sha, in->p, 32) != 0) {
        remove(s_put.part);
        out_begin(FILESVC_E_HASH);
        return;
    }
    if (!flushed || !closed) {
        remove(s_put.part);
        out_begin(FILESVC_E_IO);
        return;
    }
    /* FAT does not rename over a file. */
    remove(s_put.path);
    if (rename(s_put.part, s_put.path) != 0) {
        out_begin(errno_status());
        return;
    }
    out_begin(FILESVC_OK);
    if (s_put.under_apps) {
        on_ui(rescan_cb);
    }
}

/* FAT refuses a directory with something in it as "denied" (EACCES), not
 * ENOTEMPTY: look before saying which. */
static bool dir_has_entries(const char *path)
{
    DIR *d = opendir(path);
    if (!d) {
        return false;
    }
    const bool any = readdir(d) != NULL;
    closedir(d);
    return any;
}

static void do_delete(in_t *in)
{
    char path[FULL_MAX];
    const char *rel = NULL;
    struct stat st;
    if (!in_path(in, false, path, &rel)) {
        out_begin(FILESVC_E_REQUEST);
        return;
    }
    get_close();
    if (stat(path, &st) != 0) {
        out_begin(errno_status());
        return;
    }
    const bool dir = S_ISDIR(st.st_mode);
    const int r = dir ? rmdir(path) : remove(path);
    if (r != 0 && dir && dir_has_entries(path)) {
        out_begin(FILESVC_E_NOTEMPTY);
    } else {
        out_begin(r == 0 ? FILESVC_OK : errno_status());
    }
    if (r == 0 && strncmp(rel, "apps/", 5) == 0) {
        on_ui(rescan_cb);
    }
}

static void do_mkdir(in_t *in)
{
    char path[FULL_MAX];
    struct stat st;
    if (!in_path(in, false, path, NULL)) {
        out_begin(FILESVC_E_REQUEST);
    } else if (mkdir(path, 0777) == 0) {
        out_begin(FILESVC_OK);
    } else if (stat(path, &st) == 0) {
        out_begin(S_ISDIR(st.st_mode) ? FILESVC_OK : FILESVC_E_EXISTS);
    } else {
        out_begin(errno_status());
    }
}

static void do_rename(in_t *in)
{
    char from[FULL_MAX];
    char to[FULL_MAX];
    const char *rel_from = NULL;
    const char *rel_to = NULL;
    struct stat st;
    if (!in_path(in, false, from, &rel_from) || !in_path(in, false, to, &rel_to)) {
        out_begin(FILESVC_E_REQUEST);
        return;
    }
    get_close();
    if (stat(to, &st) == 0) {
        out_begin(FILESVC_E_EXISTS);
        return;
    }
    if (rename(from, to) != 0) {
        out_begin(errno_status());
        return;
    }
    out_begin(FILESVC_OK);
    if (!strncmp(rel_from, "apps/", 5) || !strncmp(rel_to, "apps/", 5)) {
        on_ui(rescan_cb);
    }
}

static void do_hash(in_t *in)
{
    char path[FULL_MAX];
    if (!in_path(in, false, path, NULL)) {
        out_begin(FILESVC_E_REQUEST);
        return;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        out_begin(errno_status());
        return;
    }
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    /* s_out is free until the answer: use it as the buffer. */
    size_t n;
    bool ok = true;
    while ((n = fread(s_out, 1, FILESVC_DATA_MAX, f)) > 0) {
        mbedtls_sha256_update(&sha, s_out, n);
    }
    ok = !ferror(f);
    fclose(f);
    uint8_t digest[32];
    mbedtls_sha256_finish(&sha, digest);
    mbedtls_sha256_free(&sha);
    out_begin(ok ? FILESVC_OK : FILESVC_E_IO);
    if (ok) {
        out_bytes(digest, sizeof digest);
    }
}

/* --- installing the system ------------------------------------------------- */

static uint8_t update_status(os_update_err_t err)
{
    switch (err) {
    case OS_UPD_OK:
        return FILESVC_OK;
    case OS_UPD_E_INCOMPATIBLE:
        return FILESVC_E_IMAGE;
    case OS_UPD_E_SPACE:
        return FILESVC_E_SPACE;
    case OS_UPD_E_POWER:
        return FILESVC_E_POWER;
    case OS_UPD_E_BUSY:
        return FILESVC_E_BUSY;
    default:
        return FILESVC_E_IO;
    }
}

/* ALWAYS ASKED, whatever the port and the setting for the card: replacing the
 * system is not reading a file. It needs no access to the card, nor a card. */
static uint8_t do_install_begin(in_t *in)
{
    const uint32_t size = in_u32(in);
    if (in->bad || in->n < (size_t)FW_IMAGE_HEAD_BYTES) {
        return FILESVC_E_REQUEST;
    }
    if (s_inst.active) {
        return FILESVC_E_BUSY;
    }
    if (os_lock_is_locked()) {
        return FILESVC_E_LOCKED;
    }
    s_inst.bluetooth = false;
#ifdef ESP_PLATFORM
    s_inst.bluetooth = s_cur == &BLE_PORT;
    if (s_inst.bluetooth && !svc_periph_secure()) {
        return FILESVC_E_ACCESS;
    }
#endif
    os_update_err_t err = os_update_stream_check(in->p, in->n, size, &s_inst.info);
    if (err != OS_UPD_OK) {
        return update_status(err);
    }
    s_ask_install = true;
    const uint8_t said = ask();
    if (said != FILESVC_OK) {
        return said;
    }
    put_abort();
    get_close();
    if (s_owner != s_cur) {
        s_access = FILESVC_ACCESS_NONE; /* it was the other port's, not this one's */
    }
    s_owner = s_cur;
    os_ui_lock();
    err = os_update_stream_begin(&s_inst.info, size, s_inst.bluetooth ? OS_UPD_VIA_BLUETOOTH : OS_UPD_VIA_USB);
    os_ui_unlock();
    if (err != OS_UPD_OK) {
        return update_status(err);
    }
    s_inst.active = true;
    s_inst.size = size;
    s_inst.done = 0;
    s_inst.last_us = esp_timer_get_time();
    return FILESVC_OK;
}

/* Allowed by the answer to INSTALL_BEGIN, so a lock meanwhile does not stop it. */
static uint8_t do_install_data(in_t *in)
{
    const uint32_t offset = in_u32(in);
    if (!s_inst.active || s_owner != s_cur) {
        return FILESVC_E_STATE;
    }
    if (in->bad || offset != s_inst.done || in->n > s_inst.size - s_inst.done) {
        install_abort(OS_UPD_E_READ);
        return FILESVC_E_STATE;
    }
    if (os_update_stream_write(in->p, in->n) != OS_UPD_OK) {
        install_abort(OS_UPD_E_WRITE);
        return FILESVC_E_IO;
    }
    s_inst.done += (uint32_t)in->n;
    s_inst.last_us = esp_timer_get_time();
    return FILESVC_OK;
}

static uint8_t do_install_end(void)
{
    if (!s_inst.active || s_owner != s_cur) {
        return FILESVC_E_STATE;
    }
    if (s_inst.done != s_inst.size) {
        install_abort(OS_UPD_E_READ);
        return FILESVC_E_STATE;
    }
    s_inst.active = false;
    if (os_update_stream_end() != OS_UPD_OK) {
        return FILESVC_E_IMAGE;
    }
    /* The new system listens at this rate from its start, so the client keeps
     * its port open and never has to reopen it: on V1 that would reset the
     * board before the new image is confirmed, and the bootloader would go
     * back to the old one. */
    if (s_cur->set_baud && s_baud != FILESVC_BAUD_BASE) {
        next_start_rate(s_baud);
    }
    return FILESVC_OK;
}

/* A cable pulled or a page closed: no request says so, only the silence. */
static void install_tick(void)
{
    if (s_inst.active && esp_timer_get_time() - s_inst.last_us > (int64_t)INSTALL_QUIET_MS * 1000) {
        ESP_LOGW(TAG, "install: nothing for %d s", INSTALL_QUIET_MS / 1000);
        install_abort(OS_UPD_E_READ);
    }
}

static void notice_end_cb(lv_timer_t *t)
{
    (void)t;
    if (!os_update_busy()) { /* else the curtain is os_update's now */
        os_busy_end();
    }
}

static void notice_cb(void *arg)
{
    (void)arg;
    if (os_busy_active()) {
        return;
    }
    os_busy_begin(AETHER_SYM_UPDATE, T(F_NOTE_TITLE), T(F_NOTE_WARN));
    os_busy_notice(T(F_NOTE_BODY));
    lv_timer_t *t = lv_timer_create(notice_end_cb, NOTICE_MS, NULL);
    lv_timer_set_repeat_count(t, 1);
}

/* The ROM loader needs nobody's leave, so neither does saying it is coming:
 * fixed words, for a few seconds, and nothing changes. */
static uint8_t do_notice(void)
{
    if (!s_cur->set_baud) {
        return FILESVC_E_REQUEST; /* only a cable leads to the ROM loader */
    }
    if (os_update_busy()) {
        return FILESVC_E_BUSY;
    }
    on_ui(notice_cb);
    return FILESVC_OK;
}

/* Every request but HELLO, ACCESS and the install's: allowed, unlocked, with a card. */
static uint8_t gate(void)
{
    const int64_t now = esp_timer_get_time();
    if (s_access == FILESVC_ACCESS_GRANTED &&
        (!access_stands() || os_lock_is_locked() || now - s_last_us > (int64_t)IDLE_MS * 1000)) {
        s_access = FILESVC_ACCESS_NONE;
        put_abort();
        get_close();
        ESP_LOGI(TAG, "access ended");
    }
    if (s_access != FILESVC_ACCESS_GRANTED || s_owner != s_cur) {
        return os_lock_is_locked() ? FILESVC_E_LOCKED : FILESVC_E_ACCESS;
    }
    /* A transfer is the person using the device: it counts as activity, so
     * the screen does not time out and lock (which ends access) in the middle
     * of a long copy. Once a second is enough for a timeout in seconds, and
     * the timeout counts again from the last request. */
    if (now - s_last_wake_us > (int64_t)1000 * 1000) {
        s_last_wake_us = now;
        if (os_power_screen_is_on()) {
            os_power_wake();
        }
    }
    s_last_us = now;
    return board_sd_mounted() ? FILESVC_OK : FILESVC_E_NOCARD;
}

static void handle(uint8_t type, uint8_t seq, const uint8_t *payload, size_t n)
{
    in_t in = {.p = payload, .n = n};
    if (s_cur == s_port) {
        rate_heard();
    }
    if (type == FILESVC_HELLO) {
        do_hello();
    } else if (type == FILESVC_BAUD) {
        do_baud(&in); /* before ACCESS: a page sets the rate first */
    } else if (type == FILESVC_ACCESS) {
        out_begin(do_access());
        s_last_us = esp_timer_get_time();
    } else if (type == FILESVC_INSTALL_BEGIN) {
        out_begin(do_install_begin(&in));
    } else if (type == FILESVC_INSTALL_DATA) {
        out_begin(do_install_data(&in));
    } else if (type == FILESVC_INSTALL_END) {
        out_begin(do_install_end());
    } else if (type == FILESVC_NOTICE) {
        out_begin(do_notice());
    } else {
        const uint8_t g = gate();
        if (g != FILESVC_OK) {
            out_begin(g);
            send(type, seq);
            return;
        }
        switch (type) {
        case FILESVC_LIST:
            do_list(&in);
            break;
        case FILESVC_STAT:
            do_stat(&in);
            break;
        case FILESVC_READ:
            do_read(&in);
            break;
        case FILESVC_PUT_BEGIN:
            do_put_begin(&in);
            break;
        case FILESVC_PUT_DATA:
            do_put_data(&in);
            break;
        case FILESVC_PUT_END:
            do_put_end(&in);
            break;
        case FILESVC_DELETE:
            do_delete(&in);
            break;
        case FILESVC_MKDIR:
            do_mkdir(&in);
            break;
        case FILESVC_RENAME:
            do_rename(&in);
            break;
        case FILESVC_HASH:
            do_hash(&in);
            break;
        default:
            out_begin(FILESVC_E_UNKNOWN);
            break;
        }
    }
    send(type, seq);
    if (s_baud_pending) {
        set_rate(s_baud_pending, CONFIRM_MS);
        s_baud_pending = 0;
    }
}

static void serve(const filesvc_port_t *port, filesvc_reader_t *rd)
{
    xSemaphoreTake(s_handling, portMAX_DELAY);
    s_cur = port;
#ifdef ESP_PLATFORM
    /* Over Bluetooth every request but the data of a copy is named: a session
     * that stalls says at which step. */
    if (port == &BLE_PORT && rd->type != FILESVC_PUT_DATA && rd->type != FILESVC_INSTALL_DATA) {
        ESP_LOGI(TAG, "Bluetooth request 0x%02x (%u bytes)", rd->type, (unsigned)rd->payload_len);
    }
#endif
    handle(rd->type, rd->seq, rd->payload, rd->payload_len);
    xSemaphoreGive(s_handling);
}

static void task(void *arg)
{
    (void)arg;
    uint8_t buf[256];
    for (;;) {
        const int n = s_port->read(buf, sizeof buf, 1000);
        for (int i = 0; i < n; i++) {
            if (filesvc_reader_feed(s_rd, buf[i]) && !(s_rd->type & FILESVC_RESPONSE)) {
                serve(s_port, s_rd);
            }
        }
        xSemaphoreTake(s_handling, portMAX_DELAY);
        rate_tick();
        install_tick();
        xSemaphoreGive(s_handling);
    }
}

#ifdef ESP_PLATFORM
/* --- the Bluetooth port: the peripheral's tunnel ------------------------- */

static int ble_read(uint8_t *buf, size_t cap, int timeout_ms)
{
    return (int)svc_periph_read(buf, cap, timeout_ms);
}

static void ble_write(const uint8_t *buf, size_t n)
{
    svc_periph_write(buf, n);
}

static const filesvc_port_t BLE_PORT = {.read = ble_read, .write = ble_write, .set_baud = NULL};
static filesvc_reader_t *s_rd_ble;

static void ble_task(void *arg)
{
    (void)arg;
    uint8_t buf[256];
    bool was_secure = false;
    for (;;) {
        const int n = BLE_PORT.read(buf, sizeof buf, 500);
        for (int i = 0; i < n; i++) {
            if (filesvc_reader_feed(s_rd_ble, buf[i]) && !(s_rd_ble->type & FILESVC_RESPONSE)) {
                serve(&BLE_PORT, s_rd_ble);
            }
        }
        /* The encrypted link is the session: when it goes, so does access,
         * and the next one starts from a clean parser. */
        const bool secure = svc_periph_secure();
        if (was_secure && !secure) {
            xSemaphoreTake(s_handling, portMAX_DELAY);
            filesvc_reader_init(s_rd_ble);
            if (s_inst.bluetooth) {
                install_abort(OS_UPD_E_READ);
            }
            if (s_owner == &BLE_PORT && s_access != FILESVC_ACCESS_NONE) {
                s_access = FILESVC_ACCESS_NONE;
                put_abort();
                get_close();
                ESP_LOGI(TAG, "Bluetooth session ended");
            }
            xSemaphoreGive(s_handling);
        }
        was_secure = secure;
    }
}
#endif

bool os_filesvc_usb_ask(void)
{
    return s_usb_ask;
}

void os_filesvc_set_usb_ask(bool ask)
{
    s_usb_ask = ask; /* the service's task reads it at the next request */
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_i32(h, NVS_ASK, ask);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "the USB question setting was not saved: 0x%x", (unsigned)err);
    }
}

bool os_filesvc_transfer(os_filesvc_transfer_t *out)
{
    /* A snapshot for a screen: the fields are words, read without the lock,
     * and a torn read shows one frame of a slightly wrong number. */
    if (!s_put.f || s_put.size == 0) {
        return false;
    }
    const char *rel = s_put.path + sizeof ROOT; /* past "/sdcard/" */
    snprintf(out->path, sizeof out->path, "%.*s", (int)(sizeof out->path - 1), rel);
    out->done = s_put.done;
    out->size = s_put.size;
#ifdef ESP_PLATFORM
    out->bluetooth = s_owner == &BLE_PORT;
#else
    out->bluetooth = false;
#endif
    return true;
}

static void *big(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    return p ? p : malloc(n);
}

void os_filesvc_start(void)
{
    if (s_port) {
        return;
    }
    /* Read first: Settings shows it even where there is no port to listen on. */
    nvs_handle_t h;
    int32_t next = 0;
    int32_t ask = 1;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, NVS_NEXT, &next);
        nvs_get_i32(h, NVS_ASK, &ask);
        nvs_close(h);
    }
    s_usb_ask = ask != 0;
    s_rd = big(sizeof *s_rd);
    s_wire = big(FILESVC_WIRE_MAX);
    s_out = big(OUT_MAX);
    if (!s_rd || !s_wire || !s_out) {
        ESP_LOGE(TAG, "no memory: not started");
        return;
    }
    const filesvc_port_t *port = filesvc_port(); /* NULL: it said why */
    if (!port) {
        return;
    }
    filesvc_reader_init(s_rd);
    s_handling = xSemaphoreCreateMutex();
    if (!s_handling) {
        return;
    }
    s_port = port;
    s_cur = port;
    /* A page that asked for a rate "from the next start" reopened the port,
     * which on V1 resets the board: this is that start. */
    if (next > 0) {
        s_next_saved = true;
        ESP_LOGI(TAG, "listening at %ld baud for this start", (long)next);
        set_rate((uint32_t)next, BOOT_CONFIRM_MS);
    }
    if (xTaskCreate(task, "filesvc", TASK_STACK, NULL, TASK_PRIO, NULL) != pdPASS) {
        ESP_LOGE(TAG, "no task");
        s_port = NULL;
        return;
    }
#ifdef ESP_PLATFORM
    s_rd_ble = big(sizeof *s_rd_ble);
    if (s_rd_ble) {
        filesvc_reader_init(s_rd_ble);
        if (xTaskCreate(ble_task, "filesvc_ble", TASK_STACK, NULL, TASK_PRIO, NULL) != pdPASS) {
            ESP_LOGE(TAG, "no Bluetooth task");
        }
    }
#endif
    ESP_LOGI(TAG, "listening (protocol %d)", FILESVC_PROTO);
}
