#include "../components/app_nfc/nfc_file.h"
/* A fake board, so the UI can be looked at without one.
 *
 * The fakes are deliberately obvious rather than clever: the point is to
 * exercise layout and logic, not to emulate a device. Where a fake could
 * flatter the real thing it does nothing and says so, because a simulator that
 * pretends to have hardware is worse than one that admits it does not.
 *
 * What is REAL here, because the host has the same thing:
 *   - the microSD points at sim/sdcard/, so Files, Gallery, Music and Notes
 *     work on real files you can drop in from the Finder;
 *   - the speaker and the microphone are the host's, through SDL (audio_sim.c);
 *   - the camera is the host's, through AVFoundation (camera_sim.m), and only
 *     on macOS — SDL2 has no video capture;
 *   - Wi-Fi and Bluetooth are the host's radios, through sim/bridge.
 *
 * What is invented, and says so:
 *   - GNSS replays a canned NMEA capture, so GPS Info and Maps have a fix;
 *   - the battery reports a plausible, slowly-draining charge;
 *   - haptics do nothing at all.
 *
 * Every one of the real ones degrades to a fake when the host has no such
 * device — or, for the camera, when macOS will not grant access.
 */
#include <sys/stat.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <pthread.h>
#include <unistd.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "board.h"
#include "flipper_nfc_felica.h"
#include "flipper_nfc_ul_unlock.h"
#include "board_sim.h"
#include "nfc_file.h"
#include "nfc_read_mode.h"
#include "esp_system.h"   /* esp_restart, for board_restart */

static atomic_bool s_front_led_on;
static atomic_bool s_front_led_quiesced;
static pthread_mutex_t s_front_led_mutex = PTHREAD_MUTEX_INITIALIZER;

bool board_front_led_available(void)
{
    return board_info()->target != BOARD_TARGET_T_DISPLAY_P4 && !atomic_load(&s_front_led_quiesced);
}

bool board_front_led_set(bool on)
{
    pthread_mutex_lock(&s_front_led_mutex);
    const bool ok = board_front_led_available();
    if (ok) {
        atomic_store(&s_front_led_on, on);
    }
    pthread_mutex_unlock(&s_front_led_mutex);
    return ok;
}

void board_front_led_quiesce(void)
{
    pthread_mutex_lock(&s_front_led_mutex);
    atomic_store(&s_front_led_quiesced, true);
    atomic_store(&s_front_led_on, false);
    pthread_mutex_unlock(&s_front_led_mutex);
}

bool board_sim_front_led_on(void)
{
    return atomic_load(&s_front_led_on);
}

bool sim_audio_has_mic(void);   /* audio_sim.c */
#include "libs/tjpgd/tjpgd.h"

/* Decoder plumbing: TJPGD hands the caller's pointer back through jd->device. */
typedef struct {
    const uint8_t *data;
    size_t len, pos;
    uint8_t *out;
    uint32_t w, h;
} jpeg_src_t;

/* --- which panel this run is ------------------------------------------
 *
 * The board ships with two panels: 540x1168, and one 5 % larger in both axes
 * -- and 5 % is exactly the margin a fixed pixel offset eats: pinned to the small one, the simulator
 * cannot show a layout leaving a band of dead screen on the big one; pinned to
 * the big one, it cannot show one overflowing the small one. Both failures are
 * silent, so neither panel can be the only one anybody ever looks at.
 *
 * The default is the AMOLED and the golden suite pins the TFT (test/ui/run.sh),
 * so between what a person opens and what CI compares, both get exercised —
 * and the goldens, all captured at 540x1168, do not churn.
 */
static board_panel_t s_panel = BOARD_PANEL_UNKNOWN;

board_panel_t sim_panel(void)
{
    if (s_panel == BOARD_PANEL_UNKNOWN) {
        const char *p = getenv("AETHER_PANEL");
        s_panel =
            (p && (!strcasecmp(p, "tft") || !strcasecmp(p, "hi8561"))) ? BOARD_PANEL_TFT : BOARD_PANEL_AMOLED;
    }
    return s_panel;
}

void sim_panel_size(int *w, int *h)
{
    bool tft = (sim_panel() == BOARD_PANEL_TFT);
    if (w) {
        *w = tft ? 540 : 568;
    }
    if (h) {
        *h = tft ? 1168 : 1232;
    }
}

static board_info_t INFO = {
    .target = 0,
    .model = "T-Display-P4 (simulator)",
    .panel = BOARD_PANEL_AMOLED,
    .screen_w = 568,
    .screen_h = 1232,
    .has_keyboard = false,
    .has_mic = false,
    .sd_mounted = true,
};

esp_err_t board_init(void)
{
    /* Board identity for variant-specific UI checks. Peripherals remain host
     * fixtures; this does not simulate the V2/AIR electronics. */
    const char *variant = getenv("AETHER_SIM_BOARD");
    if (variant && strcmp(variant, "v2") == 0) {
        INFO.target = BOARD_TARGET_T_DISPLAY_P4_V2;
        INFO.model = "T-Display-P4 V2 (simulator)";
    } else if (variant && strcmp(variant, "air") == 0) {
        INFO.target = BOARD_TARGET_T_DISPLAY_P4_AIR;
        INFO.model = "T-Display-P4 AIR (simulator)";
    }
    /* Whether this Mac has a microphone at all, asked once. It was hardwired
     * false, which meant the Recorder said "no microphone" on a machine that
     * plainly has one. */
    INFO.has_mic = sim_audio_has_mic();
    INFO.panel = sim_panel();
    sim_panel_size(&INFO.screen_w, &INFO.screen_h);
    printf("I sim: panel %s, %dx%d\n", INFO.panel == BOARD_PANEL_TFT ? "HI8561 TFT" : "RM69A10 AMOLED",
        INFO.screen_w, INFO.screen_h);
    return ESP_OK;
}
const board_info_t *board_info(void)
{
    return &INFO;
}

/* The simulator feeds the same raw levels as the V2/AIR GPIO reader. */
static _Atomic bool s_volume_up, s_volume_down;
void board_sim_volume_keys(bool up, bool down)
{
    s_volume_up = up;
    s_volume_down = down;
}
bool board_volume_keys_start(void)
{
    return INFO.target == BOARD_TARGET_T_DISPLAY_P4_V2 || INFO.target == BOARD_TARGET_T_DISPLAY_P4_AIR;
}
bool board_volume_keys_read(bool *up, bool *down)
{
    if (!up || !down || !board_volume_keys_start()) {
        return false;
    }
    *up = s_volume_up;
    *down = s_volume_down;
    return true;
}
esp_lcd_panel_handle_t board_display_panel(void)
{
    return NULL;
}

/* --- screen: owned by os_ui_sim through SDL, so these are inert ------- */
esp_err_t board_set_brightness(uint8_t percent)
{
    (void)percent;
    return ESP_OK;
}
/* Declared in os_ui_sim.c: the simulator's stand-in for a backlight. */
void os_ui_sim_set_blank(bool blank);

/* The panel really goes dark now. It was a no-op, which meant the auto-off
 * timeout could be "working" with nothing to see -- and screen off is the one
 * behaviour on this device that cannot be checked by reading the code. */
void board_screen_off(bool off)
{
    os_ui_sim_set_blank(off);
}
bool board_display_resume(void)
{
    return false;
}
bool board_display_set_flush_done_cb(void (*cb)(void *ctx), void *ctx)
{
    (void)cb;
    (void)ctx;
    return true;
}
int board_screen_bpp(void)
{
    return 16;
}
bool board_screen_ready(void)
{
    return true;
}
bool board_screen_flush(int x1, int y1, int x2, int y2, const void *px)
{
    (void)x1;
    (void)y1;
    (void)x2;
    (void)y2;
    (void)px;
    return true;
}
void board_backlight_on(void)
{
}
bool board_touch_read(int *x, int *y)
{
    (void)x;
    (void)y;
    return false;
}
int board_touch_read_multi(board_touch_point_t *pts, int max)
{
    (void)pts;
    (void)max;
    return 0;
}

/* --- microSD: a directory on the host --------------------------------
 *
 * "Mounted" follows whether that directory exists, rather than being hardwired
 * true. It was hardwired, which meant the no-card state — the SD-gated tiles
 * and everything that explains them — could not be reached in the simulator at
 * all, and so had never once been looked at. Point AETHER_SIM_SD at a path
 * that is not there to get it. */
static bool sd_present(void)
{
    const char *p = getenv("AETHER_SIM_SD");
    struct stat st;
    return stat(p ? p : "/sdcard", &st) == 0 && S_ISDIR(st.st_mode);
}
/* A MAC for the simulator, and it has to be STABLE.
 *
 * Meshtastic's node number is derived from this, and everyone else's node list
 * is keyed on that number — so a simulator that made one up per run would show
 * up on the mesh as a new ghost node every time it started, which is exactly
 * the failure board.h warns about.
 *
 * Locally-administered (bit 1 of the first byte) and obviously synthetic, so it
 * cannot be mistaken for a real LILYGO unit in a capture. AETHER_SIM_MAC
 * overrides it — two simulators on one mesh would otherwise collide, and
 * testing that collision is a legitimate thing to want.
 */
bool board_mac(uint8_t out[6])
{
    if (out == NULL) {
        return false;
    }

    static const uint8_t fallback[6] = {0x02, 0x00, 0x5A, 0x11, 0x1D, 0x02};
    memcpy(out, fallback, 6);

    const char *env = getenv("AETHER_SIM_MAC");
    if (env != NULL) {
        unsigned b[6];
        if (sscanf(env, "%2x:%2x:%2x:%2x:%2x:%2x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) == 6) {
            for (int i = 0; i < 6; i++) {
                out[i] = (uint8_t)b[i];
            }
        }
        /* A malformed override keeps the fallback rather than half-applying:
         * a partly-parsed MAC is a different node, silently. */
    }
    return true;
}

bool board_sd_mounted(void)
{
    return sd_present();
}
/* AETHER_SIM_SD_EXFAT=1, with AETHER_SIM_SD at a path that is not there.
 * Formatting makes that folder after two seconds; with "bad", it fails. */
static uint32_t s_format_at;
static bool s_format_failed;
bool board_sd_exfat(void)
{
    return getenv("AETHER_SIM_SD_EXFAT") != NULL && !sd_present();
}
bool board_sd_format_start(void)
{
    if (!board_sd_exfat() || s_format_at) {
        return false;
    }
    s_format_at = lv_tick_get() + 2000;
    s_format_failed = false;
    return true;
}
board_sd_format_t board_sd_format_state(void)
{
    if (s_format_at && (int32_t)(lv_tick_get() - s_format_at) >= 0) {
        s_format_at = 0;
        const char *p = getenv("AETHER_SIM_SD");
        s_format_failed = !strcmp(getenv("AETHER_SIM_SD_EXFAT"), "bad") || !p || mkdir(p, 0755) != 0;
    }
    if (s_format_at) {
        return BOARD_SD_FORMAT_BUSY;
    }
    return s_format_failed ? BOARD_SD_FORMAT_FAILED : BOARD_SD_FORMAT_IDLE;
}
bool board_sd_poll(void)
{
    return sd_present();
}
bool board_sd_usage(uint64_t *total, uint64_t *freeb)
{
    if (!sd_present()) {
        return false;
    }
    if (total) {
        *total = 32ULL * 1000 * 1000 * 1000;
    }
    if (freeb) {
        *freeb = 21ULL * 1000 * 1000 * 1000;
    }
    return true;
}

/* --- RTC: the host clock --------------------------------------------- */
bool board_rtc_available(void)
{
    return true;
}
static atomic_bool s_rtc_valid = true;
static atomic_uint s_rtc_writes;
void board_sim_rtc_valid(bool valid)
{
    atomic_store(&s_rtc_valid, valid);
}
unsigned board_sim_rtc_writes(void)
{
    return atomic_load(&s_rtc_writes);
}

bool board_rtc_read(board_rtc_time_t *out)
{
    const char *valid = getenv("AETHER_RTC_VALID");
    if (!out || !atomic_load(&s_rtc_valid) || (valid && !strcmp(valid, "0"))) {
        return false;
    }
    time_t now = time(NULL);
    struct tm g;
    gmtime_r(&now, &g);
    out->year = g.tm_year + 1900;
    out->month = g.tm_mon + 1;
    out->day = g.tm_mday;
    out->hour = g.tm_hour;
    out->minute = g.tm_min;
    out->second = g.tm_sec;
    return true;
}

/* The RTC's hardware alarm, emulated by actually comparing against the clock
 * rather than by returning false.
 *
 * A stub that never fires would let svc_alarms arm the chip, poll it forever
 * and look correct, because on the host its esp_timer path fires anyway — the
 * hardware backstop would be the one thing never exercised. This matches the
 * PCF8563's real semantics: minute and hour always compared, weekday optional,
 * and the match LATCHES until something clears it, so a slow poll cannot miss
 * the minute. */
static bool s_rtc_alarm_armed;
static bool s_rtc_alarm_latched;
static int s_rtc_alarm_h, s_rtc_alarm_m, s_rtc_alarm_wday;
static bool s_rtc_alarm_use_wday;

bool board_rtc_alarm_set(int hour, int minute, int wday, bool use_wday)
{
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59) {
        return false;
    }
    if (use_wday && (wday < 0 || wday > 6)) {
        return false;
    }
    s_rtc_alarm_h = hour;
    s_rtc_alarm_m = minute;
    s_rtc_alarm_wday = wday;
    s_rtc_alarm_use_wday = use_wday;
    s_rtc_alarm_armed = true;
    s_rtc_alarm_latched = false;
    printf("I sim: RTC alarm armed for %02d:%02d%s\n", hour, minute, use_wday ? " on one weekday" : " daily");
    return true;
}

bool board_rtc_alarm_clear(void)
{
    s_rtc_alarm_armed = false;
    s_rtc_alarm_latched = false;
    return true;
}

bool board_rtc_alarm_fired(void)
{
    if (!s_rtc_alarm_armed) {
        return false;
    }
    if (s_rtc_alarm_latched) {
        return true;     /* latched, as the chip does */
    }

    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    if (lt.tm_hour != s_rtc_alarm_h || lt.tm_min != s_rtc_alarm_m) {
        return false;
    }
    if (s_rtc_alarm_use_wday && lt.tm_wday != s_rtc_alarm_wday) {
        return false;
    }

    s_rtc_alarm_latched = true;
    printf("I sim: RTC alarm matched %02d:%02d\n", lt.tm_hour, lt.tm_min);
    return true;
}

bool board_rtc_write(const board_rtc_time_t *t)
{
    (void)t;
    atomic_fetch_add(&s_rtc_writes, 1);
    return true;
}

/* --- the LoRa antenna switch ------------------------------------------
 *
 * No radio here, but the state is real: Settings draws which antenna is
 * selected from it, and a stub that always answered "internal" would make that
 * control look broken on the host. Not persisted, exactly as on the board --
 * the safety rule is that a reboot always lands on the on-board antenna. */
static board_lora_ant_t s_sim_ant = BOARD_ANT_INTERNAL;

bool board_lora_set_antenna(board_lora_ant_t which)
{
    if (INFO.target != BOARD_TARGET_T_DISPLAY_P4) {
        return which == BOARD_ANT_INTERNAL;
    }
    s_sim_ant = which;
    printf("I sim: LoRa antenna -> %s\n",
        which == BOARD_ANT_EXTERNAL ? "external (MMCX)" : "internal (on-board)");
    return true;
}

board_lora_ant_t board_lora_antenna(void)
{
    return s_sim_ant;
}

/* svc_mesh displays the fitted chip while mesh_phy_fake supplies traffic. */
board_lora_kind_t board_lora_kind(void)
{
    const char *sim_radio = getenv("AETHER_SIM_LORA");
    if (sim_radio && !strcmp(sim_radio, "lr2021") && INFO.target == BOARD_TARGET_T_DISPLAY_P4) {
        return BOARD_LORA_LR2021;
    }
    return INFO.target == BOARD_TARGET_T_DISPLAY_P4 ? BOARD_LORA_SX1262 : BOARD_LORA_LR2021;
}

bool board_lora_supports_region(uint8_t region_code)
{
    const board_lora_kind_t kind = board_lora_kind();
    if (region_code == 13) {
        return kind == BOARD_LORA_LR2021 &&
               (INFO.target == BOARD_TARGET_T_DISPLAY_P4_V2 || INFO.target == BOARD_TARGET_T_DISPLAY_P4);
    }
    if (region_code == 2) {
        return kind == BOARD_LORA_LR2021 || kind == BOARD_LORA_SX1262;
    }
    if (region_code == 29) {
        return kind == BOARD_LORA_LR2021 || kind == BOARD_LORA_SX1262;
    }
    if (region_code == 3 || region_code == 32) {
        return kind != BOARD_LORA_NONE;
    }
    return false;
}

bool board_lora_prepare_region(uint8_t region_code)
{
    return board_lora_supports_region(region_code);
}

bool board_lora_supports_frequency(uint32_t freq_hz, uint32_t bandwidth_hz)
{
    if (!freq_hz || !bandwidth_hz) {
        return false;
    }
    const uint64_t low = (uint64_t)freq_hz - bandwidth_hz / 2u;
    const uint64_t high = (uint64_t)freq_hz + (bandwidth_hz - bandwidth_hz / 2u);
    if (freq_hz >= 2400000000u) {
        return board_lora_kind() == BOARD_LORA_LR2021 &&
               (INFO.target == BOARD_TARGET_T_DISPLAY_P4 || INFO.target == BOARD_TARGET_T_DISPLAY_P4_V2) &&
               low >= 2400000000u && high <= 2483500000u;
    }
    if (freq_hz >= 430000000u && freq_hz <= 440000000u) {
        return board_lora_supports_region(2);
    }
    return freq_hz >= 863000000u && freq_hz <= 870000000u && board_lora_kind() != BOARD_LORA_NONE;
}

bool board_lora_supports_bandwidth(uint32_t freq_hz, uint32_t bandwidth_hz)
{
    if (freq_hz >= 2400000000u) {
        return board_lora_kind() == BOARD_LORA_LR2021 && (bandwidth_hz == 406250u || bandwidth_hz == 812500u);
    }
    return bandwidth_hz == 31250u || bandwidth_hz == 41700u || bandwidth_hz == 62500u ||
           bandwidth_hz == 125000u || bandwidth_hz == 250000u || bandwidth_hz == 500000u;
}

int8_t board_lora_max_power_dbm_for_frequency(uint32_t freq_hz)
{
    return freq_hz >= 2400000000u ? 5 : (freq_hz < 700000000u ? 20 : 22);
}

/* --- GNSS: a canned capture, replayed --------------------------------- */

/* The same Madrid-ish 3D fix the parser is tested against, so GPS Info shows
 * satellites and Maps has somewhere to centre. */
static const char *NMEA =
    "$GPRMC,093000.000,A,4025.1234,N,00341.5678,W,2.70,259.4,210726,,,A*XX\r\n"
    "$GPGGA,093000.000,4025.1234,N,00341.5678,W,1,09,0.94,667.3,M,49.2,M,,*XX\r\n"
    "$GPGSA,A,3,28,07,30,08,,,,,,,,,1.80,0.94,1.53*XX\r\n"
    "$GPGSV,2,1,05,28,68,045,48,07,35,120,32,30,22,200,25,08,15,310,20*XX\r\n"
    "$GPGSV,2,2,05,05,05,090,00*XX\r\n"
    "$GLGSV,1,1,02,86,55,190,44,66,12,300,18*XX\r\n";

static bool s_gps_on;
static atomic_bool s_gps_fix = true;
static atomic_bool s_gps_position_override;
static atomic_int_least32_t s_gps_lat, s_gps_lon;
static const char *NMEA_NOFIX =
    "$GPRMC,093000.000,V,,,,,,,210726,,,N*XX\r\n"
    "$GPGGA,093000.000,,,,,0,00,99.99,,,,,,*XX\r\n"
    "$GPGSA,A,1,,,,,,,,,,,,,99.99,99.99,99.99*XX\r\n";

void board_sim_gnss_fix(bool valid)
{
    atomic_store(&s_gps_fix, valid);
}
void board_sim_gnss_position(int32_t lat, int32_t lon)
{
    atomic_store(&s_gps_lat, lat);
    atomic_store(&s_gps_lon, lon);
    atomic_store(&s_gps_position_override, true);
}

bool board_gps_available(void)
{
    return true;
}
bool board_gps_start(void)
{
    s_gps_on = true;
    return true;
}
void board_gps_stop(void)
{
    s_gps_on = false;
}
bool board_gps_restart(board_gps_restart_t m)
{
    (void)m;
    return true;
}
bool board_gps_set_constellations(board_gnss_set_t s)
{
    (void)s;
    return true;
}
bool board_gps_set_rate_hz(int hz)
{
    (void)hz;
    return true;
}

size_t board_gps_read(char *buf, size_t cap)
{
    if (!s_gps_on || !buf || cap == 0) {
        return 0;
    }
    const char *capture = atomic_load(&s_gps_fix) ? NMEA : NMEA_NOFIX;
    char moving[768];
    if (atomic_load(&s_gps_fix) && atomic_load(&s_gps_position_override)) {
        const double lat = atomic_load(&s_gps_lat) / 1e7, lon = atomic_load(&s_gps_lon) / 1e7;
        const int la = (int)fabs(lat), lo = (int)fabs(lon);
        const double lm = (fabs(lat) - la) * 60, om = (fabs(lon) - lo) * 60;
        const char ns = lat < 0 ? 'S' : 'N', ew = lon < 0 ? 'W' : 'E';
        const char *sats = strchr(strchr(NMEA, '\n') + 1, '\n') + 1;
        snprintf(moving, sizeof moving,
            "$GPRMC,093000.000,A,%02d%07.4f,%c,%03d%07.4f,%c,0,0,210726,,,A*XX\r\n"
            "$GPGGA,093000.000,%02d%07.4f,%c,%03d%07.4f,%c,1,09,0.94,667.3,M,49.2,M,,*XX\r\n%s",
            la, lm, ns, lo, om, ew, la, lm, ns, lo, om, ew, sats);
        capture = moving;
    }
    size_t n = strlen(capture);
    if (n > cap) {
        n = cap;
    }
    memcpy(buf, capture, n);
    return n;
}

/* --- camera ----------------------------------------------------------
 *
 * On a Mac it is the real one, through AVFoundation in camera_sim.m, or the
 * still picture AETHER_SIM_CAMERA names. Anywhere else these stand and the
 * viewfinder stays blank: better an empty viewfinder than a fake photo nobody
 * asked for. */
/* The PPA is an ESP32-P4 2D engine. Its fit -- scale to contain, turn, centre
 * -- is done here in software with board.cpp's arithmetic (nearest neighbour,
 * `turn_deg` clockwise), so the camera preview and the thumbnails that go
 * through it draw on a Mac too. Slow next to the engine, which is the one
 * difference and not one the simulator measures. */
bool board_ppa_init(void)
{
    return true;
}
void board_ppa_deinit(void)
{
}
size_t board_ppa_align(void)
{
    return 128;
}
bool board_ppa_fit(const void *src, uint32_t sw, uint32_t sh, void *dst, size_t dst_size, uint32_t dw,
    uint32_t dh, int turn_deg)
{
    if (!src || !dst || !sw || !sh || !dw || !dh) {
        return false;
    }
    if (dst_size < (size_t)dw * dh * 2) {
        return false;
    }
    if (turn_deg != 0 && turn_deg != 90 && turn_deg != 180 && turn_deg != 270) {
        return false;
    }
    const bool swap = (turn_deg == 90 || turn_deg == 270);
    const uint32_t rw = swap ? sh : sw;
    const uint32_t rh = swap ? sw : sh;
    const float sx = (float)dw / (float)rw, sy = (float)dh / (float)rh;
    const float scale = sx < sy ? sx : sy;          /* contain, never crop */
    uint32_t ow = (uint32_t)(rw * scale + 0.5f), oh = (uint32_t)(rh * scale + 0.5f);
    if (!ow) {
        ow = 1;
    }
    if (!oh) {
        oh = 1;
    }
    if (ow > dw) {
        ow = dw;
    }
    if (oh > dh) {
        oh = dh;
    }
    const uint32_t ox = (dw - ow) / 2, oy = (dh - oh) / 2;
    const uint16_t *in = src;
    uint16_t *out = dst;
    for (uint32_t y = 0; y < oh; y++) {
        uint32_t ry = (uint32_t)((float)y / scale);
        if (ry >= rh) {
            ry = rh - 1;
        }
        for (uint32_t x = 0; x < ow; x++) {
            uint32_t rx = (uint32_t)((float)x / scale);
            if (rx >= rw) {
                rx = rw - 1;
            }
            uint32_t px, py;                  /* the source pixel, turned back */
            switch (turn_deg) {
            case 90:
                px = ry;
                py = sh - 1 - rx;
                break;
            case 180:
                px = sw - 1 - rx;
                py = sh - 1 - ry;
                break;
            case 270:
                px = sw - 1 - ry;
                py = rx;
                break;
            default:
                px = rx;
                py = ry;
                break;
            }
            out[(size_t)(oy + y) * dw + ox + x] = in[(size_t)py * sw + px];
        }
    }
    return true;
}
/* Declined too, so the simulator's display keeps rotating with lv_draw_rotate. */
bool board_ppa_rotate(const void *src, uint32_t w, uint32_t h, uint32_t src_stride, void *dst,
    size_t dst_size, uint32_t dst_stride, int bpp, int ccw_deg)
{
    (void)src;
    (void)w;
    (void)h;
    (void)src_stride;
    (void)dst;
    (void)dst_size;
    (void)dst_stride;
    (void)bpp;
    (void)ccw_deg;
    return false;
}

#ifndef __APPLE__
bool board_camera_start(void)
{
    return false;
}
bool board_camera_get(board_frame_t *out)
{
    (void)out;
    return false;
}
void board_camera_put(board_frame_t *f)
{
    (void)f;
}
void board_camera_stop(void)
{
}
#endif

/* On a Mac this is ImageIO, in camera_sim.m. Anywhere else there is no encoder
 * to hand, and the camera has no frames to encode either -- so the stub stands
 * and the shutter says it could not save, which is the truth on that host. */
#ifndef __APPLE__
bool board_jpeg_encode_rgb565(
    const void *px, uint32_t w, uint32_t h, int quality, uint8_t **out, size_t *out_len)
{
    (void)px;
    (void)w;
    (void)h;
    (void)quality;
    (void)out;
    (void)out_len;
    return false;
}
#endif

/* No hardware decoder here, so map tiles and JPEG photos will not draw. Said
 * plainly rather than faked: a grey tile is a truthful simulator. */
/* A real decoder, because with this returning false Maps could draw nothing
 * but the built-in tile, and panning, the LRU and every tile on the card would
 * go unexercised on the host.
 *
 * TJPGD does the work — the decoder LVGL already vendors and the simulator
 * already compiles, so this costs no new dependency. It is a *software*
 * decoder, which is the honest difference from the board: the P4 has a hardware
 * JPEG unit and can hold a screenful of tiles at a pan, while this cannot. That
 * gap is a performance one, not a correctness one, and performance is not
 * something the simulator claims to prove.
 *
 * TJPGD is configured (by LVGL, not by us) for RGB888 output, so the pixels are
 * narrowed to RGB565 on the way out. */
static size_t jpeg_in(JDEC *jd, uint8_t *buf, size_t n)
{
    jpeg_src_t *s = jd->device;
    size_t left = s->len - s->pos;
    if (n > left) {
        n = left;
    }
    if (buf) {
        memcpy(buf, s->data + s->pos, n);
    }
    s->pos += n;
    return n;
}

static int jpeg_out(JDEC *jd, void *bitmap, JRECT *rect)
{
    jpeg_src_t *s = jd->device;
    const uint8_t *px = bitmap;
    for (uint16_t y = rect->top; y <= rect->bottom; y++) {
        if (y >= s->h) {
            break;
        }
        uint16_t *dst = (uint16_t *)s->out + (size_t)y * s->w + rect->left;
        const uint8_t *row = px + (size_t)(y - rect->top) * (size_t)(rect->right - rect->left + 1) * 3;
        for (uint16_t x = rect->left; x <= rect->right; x++) {
            if (x >= s->w) {
                break;
            }
            /* TJPGD's "RGB888" is B,G,R in memory order — its YCbCr loop
             * labels the three stores B, G, R in that sequence, and that
             * matches LVGL's LV_COLOR_FORMAT_RGB888 rather than the name.
             * Reading it as R,G,B compiles and decodes cleanly while swapping
             * red and blue, which is invisible on greys and nearly invisible
             * on the mostly-beige map tiles anyone would check first. */
            *dst++ = (uint16_t)(((row[2] & 0xF8) << 8) | ((row[1] & 0xFC) << 3) | (row[0] >> 3));
            row += 3;
        }
    }
    return 1;
}

bool board_jpeg_decode_rgb565(
    const void *jpeg, size_t len, uint8_t **out, size_t *out_len, uint32_t *w, uint32_t *h)
{
    if (!jpeg || len == 0 || !out) {
        return false;
    }

    uint8_t pool[8192];        /* TJPGD recommends 4 KB; double it for headroom */
    JDEC jd;
    jpeg_src_t src = {.data = jpeg, .len = len, .pos = 0};

    if (jd_prepare(&jd, jpeg_in, pool, sizeof pool, &src) != JDR_OK) {
        return false;
    }

    src.w = jd.width;
    src.h = jd.height;
    size_t n = (size_t)jd.width * (size_t)jd.height * 2;
    src.out = malloc(n);
    if (!src.out) {
        return false;
    }

    if (jd_decomp(&jd, jpeg_out, 0) != JDR_OK) {
        free(src.out);
        return false;
    }

    *out = src.out;
    if (out_len) {
        *out_len = n;
    }
    if (w) {
        *w = jd.width;
    }
    if (h) {
        *h = jd.height;
    }
    return true;
}

/* --- battery: plausible and slowly draining --------------------------- */

/* AETHER_BATTERY picks the power state, because the status bar draws five of
 * them and a stub that only ever discharges photographs one:
 *   (unset)   on battery, 87 %          low      on battery, 9 %
 *   charging  on a cable, 64 %          full     on a cable, 100 %
 *   settling  on a cable, not charging  nobat    cable, no battery / switch off */
static const char *sim_bat_state(void)
{
    const char *e = getenv("AETHER_BATTERY");
    return e ? e : "";
}

int board_battery_percent(void)
{
    board_battery_t b;
    return board_battery_read(&b) && b.present ? b.percent : -1;
}

bool board_battery_read(board_battery_t *out)
{
    if (!out) {
        return false;
    }
    const char *st = sim_bat_state();
    memset(out, 0, sizeof *out);
    if (!strcmp(st, "nobat")) {
        out->present = false;
        out->external = true;
        out->percent = out->health = out->cycles = out->minutes_left = -1;
        out->current_ma = out->power_mw = out->voltage_mv = -1;
        out->capacity_mah = out->full_mah = out->design_mah = -1;
        return true;
    }
    out->present = true;
    out->percent = 87;
    out->health = 98;
    out->cycles = 12;
    out->charging = false;
    out->external = false;
    out->full = false;
    out->minutes_left = 214;
    if (!strcmp(st, "low")) {
        out->percent = 9;
        out->minutes_left = 23;
    } else if (!strcmp(st, "charging")) {
        out->external = out->charging = true;
        out->percent = 64;
        out->minutes_left = 72;
    } else if (!strcmp(st, "full")) {
        out->external = out->full = true;
        out->percent = 100;
        out->minutes_left = -1;
    } else if (!strcmp(st, "settling")) {
        out->external = true;
        out->percent = 81;
        out->minutes_left = -1;
    }
    /* Enough of the gauge for the battery screen to be worth looking at up
     * here. The draw wanders a little so the screen can be seen to be live --
     * a stub that answers the same number for ever cannot show that the timer
     * is running, which is the part of that screen most likely to be wrong. */
    static int tick;
    out->current_ma = out->external && !out->charging ? 0 : (out->charging ? 412 : 300) + (tick++ % 7) * 9;
    out->power_mw = out->current_ma * 39 / 10;
    out->voltage_mv = out->charging ? 3940 : 3782;
    out->has_temp = true;
    out->temp_c10 = 312;
    out->capacity_mah = 1540 * out->percent / 100;
    out->full_mah = 1540;
    out->design_mah = 1600;
    return true;
}

/* --- the keyboard accessory -------------------------------------------- */

/* THE MAC HAS NO EXPANSION HEADER, so the answer is no and the screen has to
 * be worth looking at anyway -- which is exactly the state the screen was
 * built for. Set AETHER_KEYBOARD=1 to see the other half. */
static bool kbd_here(void)
{
    const char *e = getenv("AETHER_KEYBOARD");
    return e && *e && *e != '0';
}

static int s_kbd_bl = 0;

bool board_keyboard_attached(void)
{
    return kbd_here();
}
bool board_keyboard_probe(void)
{
    return kbd_here();
}
bool board_keyboard_present(void)
{
    return kbd_here();
}

/* MIFARE Classic dictionary read: no RF on the Mac. It SIMULATES a sweep -- the
 * progress advances a sector per poll and it finishes with a plausible dump and
 * two closed sectors -- so the Crypto1 UI can be photographed. The real cipher
 * and its transport live on the board; see components/crypto1 and board_nfc.cpp. */
static int s_mfc_step;
static bool s_mfc_run, s_mfc_recovery;
static unsigned s_type4_ticks;
static bool s_type4_running;
static bool s_nfc_operation;
static uint32_t s_nfc_stopping_until;
static uint8_t s_mfc_sectors = 16;
static void nfc_magic_observe(board_nfc_tag_t *tag)
{
    if (tag->kind != BOARD_NFC_A ||
        (tag->type != BOARD_NFC_T_CLASSIC && tag->type != BOARD_NFC_T_ULTRALIGHT)) {
        return;
    }
    const char *kind = getenv("AETHER_NFC_READ_MAGIC");
    tag->magic_checked = !kind || strcmp(kind, "unavailable");
    tag->magic_kind = kind && !strcmp(kind, "gen1a")      ? BOARD_NFC_MAGIC_GEN1A
                      : kind && !strcmp(kind, "gen1b")    ? BOARD_NFC_MAGIC_GEN1B
                      : kind && !strcmp(kind, "gen2")     ? BOARD_NFC_MAGIC_GEN2
                      : kind && !strcmp(kind, "gen4")     ? BOARD_NFC_MAGIC_GEN4
                      : kind && !strcmp(kind, "possible") ? BOARD_NFC_MAGIC_POSSIBLE_GEN2
                                                          : BOARD_NFC_MAGIC_NONE;
}
bool board_nfc_mfc_start(const uint8_t *keys, uint16_t nkeys)
{
    (void)keys;
    (void)nkeys;
    if (s_nfc_operation || s_mfc_run || s_nfc_stopping_until > lv_tick_get()) {
        return false;
    }
    s_mfc_step = 0;
    s_mfc_recovery = false;
    const char *type = getenv("AETHER_NFC_CLASSIC");
    s_mfc_sectors = type && !strcmp(type, "mini") ? 5 : type && !strcmp(type, "4k") ? 40 : 16;
    s_mfc_run = true;
    return true;
}
bool board_nfc_mfc_read_selected(const board_nfc_tag_t *tag, const uint8_t *keys, uint16_t nkeys)
{
    return tag && tag->type == BOARD_NFC_T_CLASSIC && board_nfc_mfc_start(keys, nkeys);
}
bool board_nfc_mfc_recover_start(
    const board_nfc_tag_t *tag, const uint8_t *dump, size_t len, const uint8_t *keys, uint16_t nkeys)
{
    (void)dump;
    (void)len;
    if (!tag) {
        return false;
    }
    bool ok = board_nfc_mfc_start(keys, nkeys);
    s_mfc_recovery = ok;
    unsigned sectors = nfc_classic_sectors(tag->blocks);
    if (sectors) {
        s_mfc_sectors = sectors;
    }
    return ok;
}
board_nfc_mfc_progress_t board_nfc_mfc_progress(void)
{
    board_nfc_mfc_progress_t p = {0};
    p.sectors = s_mfc_sectors;
    p.key_count = 20;
    if (!s_mfc_run) {
        p.state = BOARD_NFC_MFC_IDLE;
        return p;
    }
    const int st = s_mfc_step++;
    if (s_mfc_recovery) {
        p.phase = st < 4 ? 1 : st < 8 ? 2 : st < s_mfc_sectors + 2 ? 3 : 4;
        p.nonces = 8;
        p.recovered = p.phase == 4 ? 2 : 0;
        p.external_required = getenv("AETHER_NFC_RECOVERY_EXTERNAL") != NULL;
    }
    if (st < 2) {
        p.state = BOARD_NFC_MFC_WAIT;
    } else if (st < s_mfc_sectors + 2) {
        p.state = BOARD_NFC_MFC_RUNNING;
        p.cur_sector = (uint8_t)(st - 2);
        p.opened = (uint8_t)(st - 2);
        p.key_index = (uint16_t)((st * 3) % 20);
    } else {
        p.state = BOARD_NFC_MFC_DONE;
        p.cur_sector = s_mfc_sectors - 1;
        p.opened =
            (getenv("AETHER_NFC_COMPLETE") || (s_mfc_recovery && !getenv("AETHER_NFC_RECOVERY_EXTERNAL")))
                ? s_mfc_sectors
                : s_mfc_sectors - 2;
    }
    if (s_mfc_recovery && p.phase == 2) {
        p.key_index = (st - 4) * 25;
    }
    return p;
}
uint8_t board_nfc_mfc_result(uint8_t *dump, size_t cap, uint8_t *ka, uint8_t *kb, uint64_t *fa, uint64_t *fb,
    uint64_t *valid_blocks, board_nfc_tag_t *tag)
{
    const unsigned blocks = nfc_classic_blocks(s_mfc_sectors);
    uint64_t open = (UINT64_C(1) << s_mfc_sectors) - 1;
    bool complete =
        getenv("AETHER_NFC_COMPLETE") || (s_mfc_recovery && !getenv("AETHER_NFC_RECOVERY_EXTERNAL"));
    if (!complete) {
        open &= ~(UINT64_C(1) << 1) & ~(UINT64_C(1) << 3);
    }
    if (valid_blocks) {
        memset(valid_blocks, 0, 32);
        for (unsigned b = 0; b < blocks; b++) {
            if ((open >> nfc_classic_sector(b)) & 1) {
                nfc_classic_mark(valid_blocks, b);
            }
        }
        /* Independent UI fixture: known keys can accompany an unread block. */
        if (getenv("AETHER_NFC_UNREAD_BLOCK")) {
            valid_blocks[0] &= ~UINT64_C(2);
        }
    }
    if (dump) {
        for (size_t i = 0; i < cap && i < blocks * 16; i++) {
            dump[i] = (uint8_t)i;
        }
    }
    uint64_t found_b = complete ? open : s_mfc_recovery ? (UINT64_C(1) | UINT64_C(4)) : 0;
    if (fa) {
        *fa = open;
    }
    if (fb) {
        *fb = found_b;
    }
    if (ka) {
        memset(ka, 255, s_mfc_sectors * 6);
    }
    if (kb) {
        memset(kb, complete ? 255 : 0, s_mfc_sectors * 6);
    }
    if (tag) {
        /* Preserve the UID already reported by the host discovery fixture. */
        tag->blocks = blocks;
        tag->block_size = 16;
        tag->key_a_mask = open;
        tag->key_b_mask = found_b;
        nfc_magic_observe(tag);
    }
    s_mfc_run = false;
    return s_mfc_sectors;
}

esp_err_t board_set_keyboard_backlight(uint8_t percent)
{
    if (!kbd_here()) {
        return ESP_ERR_INVALID_STATE;
    }
    s_kbd_bl = percent > 100 ? 100 : percent;
    return ESP_OK;
}

int board_keyboard_backlight(void)
{
    return kbd_here() ? s_kbd_bl : -1;
}

bool board_set_keyboard_led(int index, bool on)
{
    (void)on;
    return kbd_here() && index >= 0 && index <= 2;
}

/* The Mac's keyboard is not the matrix, so no modifier is ever down; and the
 * NFC stub has no chip to be on. The LED service still runs its whole policy
 * against these, which is what keeps it compiling and ticking up here. */
uint8_t board_keyboard_modifiers(void)
{
    return 0;
}
board_radio_state_t board_nfc_activity(uint32_t *e)
{
    if (e) {
        *e = 0;
    }
    return BOARD_RADIO_IDLE;
}

/* The Mac's own keyboard is not this one, and wiring it through would test the
 * wrong thing: what os_input needs proving is that it drains a matrix and
 * routes the two OS keys, and a stub that never has an event proves the empty
 * path costs nothing. */
/* THE MAC'S KEYBOARD IS NOT THIS ONE, and wiring it through would test the
 * wrong thing. What needs proving up here is the ROUTING -- that a character
 * reaches the focused field, that Tab moves to the next one, that Backspace
 * takes one back -- and that is exactly what a scripted queue proves. The
 * electrical half only exists on the board.
 *
 * Each key is queued as a press and a release, because the repeat logic in
 * os_input keys off both and a queue that only pressed would leave it holding. */
#define SIM_KEYQ 256
static board_key_event_t s_keyq[SIM_KEYQ];
static int s_keyq_head, s_keyq_tail;

/* Press without releasing, so the auto-repeat can be exercised: it only starts
 * once a key has been held past its delay, which a press-and-release pair can
 * never reach. */
void sim_key_hold(int key, char ch)
{
    const int next = (s_keyq_head + 1) % SIM_KEYQ;
    if (next == s_keyq_tail) {
        return;
    }
    s_keyq[s_keyq_head].key = (board_key_t)key;
    s_keyq[s_keyq_head].ch = ch;
    s_keyq[s_keyq_head].down = true;
    s_keyq_head = next;
}

void sim_key_push(int key, char ch)
{
    for (int i = 0; i < 2; i++) {
        const int next = (s_keyq_head + 1) % SIM_KEYQ;
        if (next == s_keyq_tail) {
            return;              /* full; drop the rest */
        }
        s_keyq[s_keyq_head].key = (board_key_t)key;
        s_keyq[s_keyq_head].ch = ch;
        s_keyq[s_keyq_head].down = (i == 0);
        s_keyq_head = next;
    }
}

bool board_read_key(board_key_event_t *out)
{
    if (!out || s_keyq_tail == s_keyq_head) {
        return false;
    }
    *out = s_keyq[s_keyq_tail];
    s_keyq_tail = (s_keyq_tail + 1) % SIM_KEYQ;
    return true;
}

/* --- NFC ---------------------------------------------------------------------
 *
 * The Mac has no reader, so the store half of the app is what runs up here: a
 * scripted tag lets the Read screen and its save path be screenshotted, and
 * everything on the Saved screen (the list, the swipe-to-delete) works against
 * real files on the sim's /sdcard. AETHER_NFC=<uid-hex> presents one tag once;
 * unset means an empty field, the ordinary resting state. */
static bool s_nfc_field;
static bool s_nfc_given;
static board_nfc_read_mode_t s_nfc_mode;
static bool s_felica_running;
static unsigned s_felica_ticks;
static uint8_t s_felica_key[16];

bool board_nfc_read_start_mode(board_nfc_read_mode_t mode)
{
    if ((unsigned)mode >= BOARD_NFC_READ_MODE_COUNT) {
        return false;
    }
    if (!kbd_here() && INFO.target != BOARD_TARGET_T_DISPLAY_P4_AIR) {
        return false;
    }
    if (s_nfc_operation || s_mfc_run || (int32_t)(s_nfc_stopping_until - lv_tick_get()) > 0) {
        return false;
    }
    s_nfc_field = true;
    s_nfc_mode = mode;
    s_nfc_given = false;
    return true;
}
bool board_nfc_read_start(void)
{
    return board_nfc_read_start_mode(BOARD_NFC_READ_AUTO);
}

static int nfc_hexnib(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

bool board_nfc_poll(board_nfc_tag_t *out)
{
    if (!s_nfc_field || out == NULL || s_nfc_given) {
        return false;
    }
    const char *uid = getenv("AETHER_NFC");
    if (!uid || !*uid) {
        return false;
    }
    memset(out, 0, sizeof *out);
    uint8_t n = 0;
    for (const char *p = uid; p[0] && p[1] && n < 10; p += 2) {
        int hi = nfc_hexnib(p[0]), lo = nfc_hexnib(p[1]);
        if (hi < 0 || lo < 0) {
            break;
        }
        out->uid[n++] = (uint8_t)((hi << 4) | lo);
    }
    out->uid_len = n;
    out->kind = BOARD_NFC_A;
    /* AETHER_NFC_CLASSIC presents a MIFARE Classic (SAK 0x08) instead of an
     * NTAG, so the "Leer datos" dictionary flow can be photographed. */
    if (getenv("AETHER_NFC_HYBRID")) {
        const board_nfc_tag_t faces[] = {
            {.kind = BOARD_NFC_A,
                .type = BOARD_NFC_T_TYPE4,
                .uid_len = 7,
                .uid = {4, 0xa1, 0x36, 0x0c, 0x79, 0x58, 0x80},
                .atqa = 0x44,
                .sak = 0x20},
            {.kind = BOARD_NFC_A,
                .type = BOARD_NFC_T_CLASSIC,
                .uid_len = 4,
                .uid = {4, 0x82, 0xcd, 0x31},
                .atqa = 4,
                .sak = 8},
        };
        for (size_t i = 0; i < sizeof faces / sizeof *faces; i++) {
            if (!nfc_read_mode_matches(s_nfc_mode, faces[i].kind, faces[i].type)) {
                continue;
            }
            *out = faces[i];
            nfc_magic_observe(out);
            s_nfc_given = true;
            return true;
        }
        return false;
    } else if (getenv("AETHER_NFC_V_FILE")) {
        uint8_t data[8192];
        size_t count;
        if (!nfc_file_load(getenv("AETHER_NFC_V_FILE"), out, data, sizeof data, &count)) {
            return false;
        }
        if (getenv("AETHER_NFC_V_PARTIAL")) {
            out->writable = false;
        }
    } else if (getenv("AETHER_NFC_ST25TB_FILE")) {
        uint8_t data[512];
        size_t count;
        if (!nfc_file_load(getenv("AETHER_NFC_ST25TB_FILE"), out, data, sizeof data, &count)) {
            return false;
        }
    } else if (getenv("AETHER_NFC_F_FILE")) {
        uint8_t data[NFC_F_DUMP_BYTES];
        size_t count;
        if (!nfc_file_load(getenv("AETHER_NFC_F_FILE"), out, data, sizeof data, &count)) {
            return false;
        }
    } else if (getenv("AETHER_NFC_TYPE4_FILE")) {
        out->type = BOARD_NFC_T_TYPE4;
        out->atqa = 0x44;
        out->sak = 0x20;
        if (getenv("AETHER_NFC_DESFIRE_DISCOVERY")) {
            out->type = BOARD_NFC_T_DESFIRE;
        }
        if (getenv("AETHER_NFC_TYPE4_B")) {
            out->kind = BOARD_NFC_B;
            out->uid_len = 4;
            out->atqa = 0;
            out->sak = 0;
            const uint8_t p[] = {0x11, 0x22, 0x33, 0x44, 0, 0x81, 0x80};
            memcpy(out->protocol_data, p, sizeof p);
        }
    } else if (getenv("AETHER_NFC_CLASSIC")) {
        out->type = BOARD_NFC_T_CLASSIC;
        out->atqa = 0x0004;
        const char *type = getenv("AETHER_NFC_CLASSIC");
        out->sak = !strcmp(type, "mini") ? 0x09 : !strcmp(type, "4k") ? 0x18 : 0x08;
        out->writable = false;
    } else {
        out->type = BOARD_NFC_T_ULTRALIGHT;
        out->atqa = 0x0044;
        out->sak = 0x00;
        out->writable = true;
        const uint8_t version[8] = {0, 4, 4, 2, 1, 0, 0x0f, 3};
        memcpy(out->version, version, 8);
        out->blocks = 45;
        out->block_size = 4;
    }
    if (!nfc_read_mode_matches(s_nfc_mode, out->kind, out->type)) {
        return false;
    }
    nfc_magic_observe(out);
    s_nfc_given = true;
    return true;
}

size_t board_nfc_read_dump(uint8_t *buf, size_t cap)
{
    if (getenv("AETHER_NFC_ST25TB_FILE")) {
        board_nfc_tag_t tag;
        size_t count;
        return nfc_file_load(getenv("AETHER_NFC_ST25TB_FILE"), &tag, buf, cap, &count) ? count : 0;
    }
    if (getenv("AETHER_NFC_F_FILE")) {
        board_nfc_tag_t tag;
        size_t count;
        return nfc_file_load(getenv("AETHER_NFC_F_FILE"), &tag, buf, cap, &count) ? count : 0;
    }
    if (getenv("AETHER_NFC_V_FILE")) {
        board_nfc_tag_t tag;
        size_t count;
        if (!nfc_file_load(getenv("AETHER_NFC_V_FILE"), &tag, buf, cap, &count)) {
            return 0;
        }
        return getenv("AETHER_NFC_V_PARTIAL") && count > 16 ? 16 : count;
    }
    if (!buf || cap == 0 || getenv("AETHER_NFC_CLASSIC") || getenv("AETHER_NFC_TYPE4_FILE") ||
        getenv("AETHER_NFC_HYBRID")) {
        return 0;
    }
    /* NTAG213 discovery does not know its hidden PWD/PACK pages. */
    const size_t n = cap < 172 ? cap : 172;
    for (size_t i = 0; i < n; i++) {
        buf[i] = (uint8_t)(0x40 + i);
    }
    return n;
}

static board_nfc_magic_progress_t s_magic_progress;
static bool s_magic_active;
static unsigned s_magic_ticks;
bool board_nfc_magic_detect_start(const uint8_t password[4], const uint8_t *keys, uint16_t nkeys)
{
    (void)password;
    (void)keys;
    (void)nkeys;
    if (s_nfc_operation || s_mfc_run || (int32_t)(s_nfc_stopping_until - lv_tick_get()) > 0) {
        return false;
    }
    memset(&s_magic_progress, 0, sizeof s_magic_progress);
    s_magic_ticks = 0;
    s_magic_active = s_nfc_operation = true;
    s_magic_progress.state = BOARD_NFC_MAGIC_DETECTING;
    const char *kind = getenv("AETHER_NFC_MAGIC");
    s_magic_progress.target.kind = kind && !strcmp(kind, "gen1a")      ? BOARD_NFC_MAGIC_GEN1A
                                   : kind && !strcmp(kind, "gen1b")    ? BOARD_NFC_MAGIC_GEN1B
                                   : kind && !strcmp(kind, "gen2")     ? BOARD_NFC_MAGIC_GEN2
                                   : kind && !strcmp(kind, "possible") ? BOARD_NFC_MAGIC_POSSIBLE_GEN2
                                                                       : BOARD_NFC_MAGIC_GEN4;
    board_nfc_tag_t *t = &s_magic_progress.target.tag;
    t->kind = BOARD_NFC_A;
    t->type = BOARD_NFC_T_CLASSIC;
    t->uid_len = 4;
    t->uid[0] = 1;
    t->uid[1] = 2;
    t->uid[2] = 3;
    t->uid[3] = 4;
    t->atqa = 4;
    t->sak = 8;
    t->blocks = 64;
    t->block_size = 16;
    t->key_a_mask = t->key_b_mask = 0xffff;
    t->valid_blocks[0] = UINT64_MAX;
    s_magic_progress.target.config_size = 32;
    return true;
}
bool board_nfc_magic_clone_start(const board_nfc_tag_t *source, const uint8_t *dump, size_t length)
{
    if (s_nfc_operation || s_mfc_run || s_magic_progress.state != BOARD_NFC_MAGIC_READY || !source || !dump ||
        !length) {
        return false;
    }
    s_magic_progress.state = BOARD_NFC_MAGIC_WRITING;
    s_magic_progress.total = source->blocks;
    s_magic_progress.verified = 0;
    s_magic_progress.percent = 0;
    s_magic_ticks = 0;
    s_magic_active = s_nfc_operation = true;
    return true;
}
board_nfc_magic_progress_t board_nfc_magic_progress(void)
{
    if (s_magic_active) {
        unsigned tick = s_magic_ticks++;
        if (s_magic_progress.state == BOARD_NFC_MAGIC_DETECTING ||
            s_magic_progress.state == BOARD_NFC_MAGIC_READING_KEYS) {
            if (tick == 1 && s_magic_progress.target.kind == BOARD_NFC_MAGIC_GEN2) {
                s_magic_progress.state = BOARD_NFC_MAGIC_READING_KEYS;
            }
            if (tick >= 3) {
                s_magic_progress.state =
                    getenv("AETHER_NFC_MAGIC_NO_KEYS") ? BOARD_NFC_MAGIC_UNSUPPORTED : BOARD_NFC_MAGIC_READY;
                s_magic_active = s_nfc_operation = false;
            }
        } else if (s_magic_progress.state == BOARD_NFC_MAGIC_WRITING) {
            if (getenv("AETHER_NFC_MAGIC_SWAP")) {
                s_magic_progress.state = BOARD_NFC_MAGIC_ERROR;
                s_magic_active = s_nfc_operation = false;
            } else {
                s_magic_progress.verified = s_magic_progress.total * (tick > 4 ? 4 : tick) / 4;
                s_magic_progress.percent = tick > 4 ? 100 : tick * 25;
                if (tick >= 4) {
                    s_magic_progress.state =
                        getenv("AETHER_NFC_MAGIC_PARTIAL") ? BOARD_NFC_MAGIC_PARTIAL : BOARD_NFC_MAGIC_DONE;
                    if (s_magic_progress.state == BOARD_NFC_MAGIC_PARTIAL) {
                        s_magic_progress.verified /= 2;
                        s_magic_progress.percent = 50;
                    }
                    s_magic_active = s_nfc_operation = false;
                }
            }
        }
    }
    return s_magic_progress;
}

static unsigned s_v_ticks;
static bool s_v_running;
static board_nfc_v_keys_t s_v_keys;
static board_nfc_tag_t s_v_source;
bool board_nfc_v_start(const board_nfc_tag_t *expected, const board_nfc_v_keys_t *keys)
{
    if (s_nfc_operation || s_mfc_run || s_nfc_stopping_until > lv_tick_get()) {
        return false;
    }
    s_v_source = expected ? *expected : (board_nfc_tag_t){0};
    s_v_keys = keys ? *keys : (board_nfc_v_keys_t){0};
    s_v_ticks = 0;
    s_v_running = s_nfc_operation = true;
    return true;
}
board_nfc_data_state_t board_nfc_v_status(unsigned *percent)
{
    if (!s_v_running) {
        return BOARD_NFC_DATA_IDLE;
    }
    if (percent) {
        *percent = s_v_ticks < 4 ? s_v_ticks * 25 : 100;
    }
    return s_v_ticks++ < 4 ? BOARD_NFC_DATA_READING : BOARD_NFC_DATA_DONE;
}
bool board_nfc_v_result(board_nfc_tag_t *tag, uint8_t *dump, size_t cap, size_t *size)
{
    if (!s_v_running || !tag || !dump || !size) {
        return false;
    }
    char path[512];
    snprintf(path, sizeof path, "%s/slix2.nfc",
        getenv("AETHER_NFC_FIXTURES") ? getenv("AETHER_NFC_FIXTURES") : "../test/host/fixtures");
    bool ok = nfc_file_load(path, tag, dump, cap, size) &&
              (!s_v_source.uid_len || !memcmp(s_v_source.uid, tag->uid, 8));
    if (ok) {
        tag->slix_privacy = !s_v_source.uid_len && (s_v_keys.mask & 4);
        tag->slix_password_mask = s_v_keys.mask;
        memcpy(tag->slix_passwords, s_v_keys.passwords, sizeof tag->slix_passwords);
    }
    memset(&s_v_keys, 0, sizeof s_v_keys);
    s_v_running = s_nfc_operation = false;
    return ok;
}
bool board_nfc_v_write_start(
    const board_nfc_tag_t *source, const uint8_t *dump, size_t size, const board_nfc_v_keys_t *keys)
{
    (void)keys;
    return board_nfc_write_start(source, dump, size);
}
bool board_nfc_v_emulation_available(void)
{
    return INFO.target != BOARD_TARGET_T_DISPLAY_P4_AIR;
}

bool board_nfc_felica_start(const board_nfc_tag_t *expected, const uint8_t key[16])
{
    if (!expected || !key || !getenv("AETHER_NFC_F_FILE") || s_nfc_operation) {
        return false;
    }
    memcpy(s_felica_key, key, sizeof s_felica_key);
    s_felica_ticks = 0;
    s_felica_running = s_nfc_operation = true;
    return true;
}

board_nfc_data_state_t board_nfc_felica_status(unsigned *percent)
{
    if (!s_felica_running) {
        return BOARD_NFC_DATA_IDLE;
    }
    if (s_felica_ticks < 4) {
        if (percent) {
            *percent = s_felica_ticks * 25;
        }
        s_felica_ticks++;
        return BOARD_NFC_DATA_READING;
    }
    for (unsigned i = 0; i < sizeof s_felica_key; i++) {
        if (s_felica_key[i] != 0x10 + i) {
            return BOARD_NFC_DATA_ERROR;
        }
    }
    if (percent) {
        *percent = 100;
    }
    return BOARD_NFC_DATA_DONE;
}

bool board_nfc_felica_result(board_nfc_tag_t *tag, uint8_t *dump, size_t cap, size_t *size)
{
    const char *path = getenv("AETHER_NFC_F_FILE");
    if (!s_felica_running || !path || !nfc_file_load(path, tag, dump, cap, size)) {
        return false;
    }
    s_felica_running = s_nfc_operation = false;
    tag->felica_key_known = true;
    uint8_t *ck = dump + NFC_F_KEY_SLOT * NFC_F_RECORD_BYTES;
    ck[0] = ck[1] = 0;
    memcpy(ck + 2, s_felica_key, sizeof s_felica_key);
    memset(s_felica_key, 0, sizeof s_felica_key);
    return true;
}

static unsigned s_ul_ticks;
static bool s_ul_running;
static bool s_ul_dictionary;
static bool s_ul_auth_error, s_ul_reader;
static unsigned s_ul_reader_ticks;
static board_nfc_tag_t s_ul_source;
static size_t s_ul_key_size;
bool board_nfc_ultralight_start(const board_nfc_tag_t *expected, const uint8_t *key, size_t key_size)
{
    if (!expected || s_nfc_operation || s_nfc_stopping_until > lv_tick_get()) {
        return false;
    }
    const char *pwd = getenv("AETHER_NFC_UL_EXPECT");
    s_ul_auth_error = false;
    if (pwd && strlen(pwd) == 8) {
        s_ul_auth_error = key_size != 4 || !key;
        for (unsigned i = 0; !s_ul_auth_error && i < 4; i++) {
            s_ul_auth_error = key[i] != 16 * nfc_hexnib(pwd[i * 2]) + nfc_hexnib(pwd[i * 2 + 1]);
        }
    }
    s_ul_source = *expected;
    s_ul_key_size = key_size;
    s_ul_ticks = 0;
    s_ul_dictionary = false;
    s_ul_running = s_nfc_operation = true;
    return true;
}
bool board_nfc_ultralight_dictionary_start(const board_nfc_tag_t *expected)
{
    if (!board_nfc_ultralight_start(expected, NULL, 0)) {
        return false;
    }
    s_ul_dictionary = true;
    return true;
}
bool board_nfc_ultralight_reader_start(const board_nfc_tag_t *tag, const uint8_t *dump, size_t size)
{
    if (s_nfc_operation || !flipper_ul_capture_ready(tag, dump, size)) {
        return false;
    }
    s_ul_reader_ticks = 0;
    s_ul_reader = s_nfc_operation = true;
    return true;
}
board_nfc_data_state_t board_nfc_ultralight_reader_status(void)
{
    if (!s_ul_reader) {
        return BOARD_NFC_DATA_IDLE;
    }
    const char *reader = getenv("AETHER_NFC_UL_READER");
    if (s_ul_reader_ticks++ < 3 || !reader) {
        return BOARD_NFC_DATA_READING;
    }
    return !strcmp(reader, "error") ? BOARD_NFC_DATA_ERROR : BOARD_NFC_DATA_DONE;
}
bool board_nfc_ultralight_reader_result(uint8_t password[4])
{
    if (board_nfc_ultralight_reader_status() != BOARD_NFC_DATA_DONE) {
        return false;
    }
    const uint8_t received[] = {0x12, 0x34, 0x56, 0x78};
    memcpy(password, received, sizeof received);
    s_ul_reader = s_nfc_operation = false;
    return true;
}
board_nfc_ultralight_progress_t board_nfc_ultralight_progress(void)
{
    board_nfc_ultralight_progress_t p = {0};
    if (s_ul_dictionary) {
        p.keys_total = 48;
        p.keys_tried = s_ul_ticks < 8 ? s_ul_ticks * 2 : getenv("AETHER_NFC_UL_DICT_MISS") ? 48 : 16;
        p.searching = s_ul_running && s_ul_ticks < 8;
        p.key_found = s_ul_ticks >= 8 && !getenv("AETHER_NFC_UL_DICT_MISS");
        p.exhausted = s_ul_ticks >= 8 && !p.key_found;
    }
    return p;
}
board_nfc_data_state_t board_nfc_ultralight_status(unsigned *percent)
{
    if (!s_ul_running) {
        return BOARD_NFC_DATA_IDLE;
    }
    unsigned total = s_ul_dictionary ? 12 : 4;
    if (percent) {
        *percent = s_ul_ticks < total ? s_ul_ticks * 100 / total : 100;
    }
    return s_ul_ticks++ < total ? BOARD_NFC_DATA_READING
           : s_ul_auth_error    ? BOARD_NFC_DATA_ERROR
                                : BOARD_NFC_DATA_DONE;
}
bool board_nfc_ultralight_result(board_nfc_tag_t *tag, uint8_t *dump, size_t cap, size_t *size)
{
    if (!s_ul_running || !tag || !dump || !size) {
        return false;
    }
    uint8_t type = s_ul_source.ultralight_type;
    if (!s_ul_source.ultralight_identified && !nfc_ul_version_type(s_ul_source.version, &type)) {
        type = 5;
    }
    *tag = s_ul_source;
    tag->ultralight_identified = true;
    tag->ultralight_type = type;
    tag->blocks = nfc_ul_pages(type);
    tag->block_size = 4;
    unsigned pages = tag->blocks;
    if (!s_ul_key_size && type == 2) {
        pages = 44;
    } else if (!s_ul_key_size && (type == 3 || type == 4 || (type >= 5 && type <= 7))) {
        pages -= 2;
    } else if (!s_ul_key_size && type >= 10) {
        pages = 229;
    }
    if (s_ul_dictionary) {
        pages = getenv("AETHER_NFC_UL_DICT_MISS") ? 4 : getenv("AETHER_NFC_UL_DICT_PARTIAL") ? 10 : 48;
    }
    *size = pages * 4u;
    if (cap < *size) {
        return false;
    }
    for (size_t i = 0; i < *size; i++) {
        dump[i] = (uint8_t)i;
    }
    if (*size >= 12) {
        memcpy(dump, tag->uid, 3);
        memcpy(dump + 4, tag->uid + 3, 4);
        dump[3] = 0x88 ^ dump[0] ^ dump[1] ^ dump[2];
        dump[8] = dump[4] ^ dump[5] ^ dump[6] ^ dump[7];
    }
    nfc_magic_observe(tag);
    s_ul_running = s_nfc_operation = false;
    return true;
}
bool board_nfc_type4_start(void)
{
    if (s_nfc_operation || s_mfc_run || (int32_t)(s_nfc_stopping_until - lv_tick_get()) > 0) {
        return false;
    }
    s_type4_ticks = 0;
    s_type4_running = s_nfc_operation = true;
    return true;
}
bool board_nfc_content_start(const board_nfc_tag_t *expected, const nfc_content_request_t *request)
{
    const char *mode = getenv("AETHER_NFC_CONTENT_EXPECT");
    if (mode && !strcmp(mode, "aes")) {
        if (!expected || expected->kind != BOARD_NFC_A || !request || request->key_count != 1) {
            return false;
        }
        const nfc_desfire_key_t *key = &request->keys[0];
        const uint8_t aid[] = {1, 2, 3};
        if (key->cipher != NFC_DESFIRE_AES || key->number || memcmp(key->application, aid, 3)) {
            return false;
        }
        for (unsigned i = 0; i < 16; i++) {
            if (key->bytes[i] != i) {
                return false;
            }
        }
    } else if (mode && !strcmp(mode, "ev2-write")) {
        if (!expected || expected->type != BOARD_NFC_T_DESFIRE || expected->uid_len != 7 || !request ||
            request->key_count != 1 || request->write_file != 1 || request->write_offset != 2 ||
            request->write_length != 4 || memcmp(request->write_data, "\xaa\xbb\xcc\xdd", 4)) {
            return false;
        }
        const nfc_desfire_key_t *key = &request->keys[0];
        if (key->cipher != NFC_DESFIRE_AES_EV2 || key->number ||
            memcmp(key->application, "\x01\x02\x03", 3)) {
            return false;
        }
        for (unsigned i = 0; i < 16; i++) {
            if (key->bytes[i] != i) {
                return false;
            }
        }
    } else if (mode && !strcmp(mode, "bac")) {
        if (!expected || !request || request->iso_pace ||
            memcmp(request->iso_bac_mrz, "L898902C<369080619406236", NFC_ISO_BAC_MRZ_SIZE)) {
            return false;
        }
    } else if (mode && !strcmp(mode, "pace")) {
        if (!expected || expected->kind != BOARD_NFC_B || !request || !request->iso_pace ||
            request->iso_bac_mrz[0] || memcmp(request->iso_pace_can, "123456", 6)) {
            return false;
        }
    } else if (mode && !strcmp(mode, "iso-directory")) {
        if (!expected || expected->kind != BOARD_NFC_B || !request || !request->iso_directory ||
            request->iso_aid_length || request->iso_pin_length) {
            return false;
        }
    } else if (mode && (!strcmp(mode, "iso") || !strcmp(mode, "iso-pin"))) {
        const uint8_t aid[] = {0xa0, 0, 0, 0, 1};
        if (!expected || !request || request->key_count || request->iso_aid_length != 5 ||
            memcmp(request->iso_aid, aid, 5) || request->iso_file != 0x1234) {
            return false;
        }
        if (!strcmp(mode, "iso-pin") && (request->iso_pin_ref != 0x81 || request->iso_pin_length != 4 ||
                                            memcmp(request->iso_pin, "1234", 4))) {
            return false;
        }
    }
    return board_nfc_type4_start();
}
board_nfc_data_state_t board_nfc_type4_status(unsigned *percent)
{
    if (!s_type4_running) {
        if (percent) {
            *percent = 0;
        }
        return BOARD_NFC_DATA_IDLE;
    }
    if (percent) {
        *percent = s_type4_ticks < 4 ? s_type4_ticks * 25 : 100;
    }
    return s_type4_ticks++ < 4 ? BOARD_NFC_DATA_READING : BOARD_NFC_DATA_DONE;
}
bool board_nfc_type4_result(
    board_nfc_tag_t *tag, uint8_t *document, size_t cap, size_t *size, nfc_passport_t *passport)
{
    const char *path = getenv("AETHER_NFC_TYPE4_FILE");
    bool ok = path && nfc_file_load(path, tag, document, cap, size);
    if (ok && passport) {
        *passport = (nfc_passport_t){0};
        if (getenv("AETHER_NFC_PASSPORT")) {
            *passport = (nfc_passport_t){.given = "LUCIA",
                .surname = "VEGA SALAS",
                .nationality = "ESP",
                .number = "DEMO00001",
                .birth = "14/05/92",
                .expiry = "22/09/31"};
            /* A passport whose data verifies but whose chip was not checked. */
            passport->hashes = passport->signature = passport->csca = NFC_CHECK_OK;
            passport->chip = NFC_CHECK_NOT_DONE;
            snprintf(passport->csca_name, sizeof passport->csca_name, "CSCA DEMO");
            if (getenv("AETHER_NFC_PASSPORT_LONG_NAME")) {
                snprintf(passport->surname, sizeof passport->surname, "DE LOS RIOS FERNANDEZ DE LA TORRE");
            }
            if (getenv("AETHER_NFC_PASSPORT_ID")) {
                /* A TD1 identity card: document and personal numbers, sex, and
                 * a chip that also passed Chip Authentication. */
                passport->id_card = true;
                snprintf(passport->number, sizeof passport->number, "BAA000589");
                snprintf(passport->personal, sizeof passport->personal, "99999999R");
                passport->sex = 'F';
                passport->chip = NFC_CHECK_OK;
            }
            const char *portrait = getenv("AETHER_NFC_PASSPORT_PHOTO");
            FILE *file = portrait ? fopen(portrait, "rb") : NULL;
            if (file) {
                uint8_t encoded[8192];
                size_t length = fread(encoded, 1, sizeof encoded, file);
                if (length && feof(file)) {
                    board_jpeg_decode_rgb565(encoded, length, &passport->pixels, &passport->bytes,
                        &passport->width, &passport->height);
                }
                fclose(file);
            }
        }
    }
    s_type4_running = s_nfc_operation = false;
    return ok;
}

static board_nfc_classic_snapshot_cb s_classic_snapshot;
static void *s_classic_snapshot_context;
static uint8_t s_classic_sync_data[4096];
static size_t s_classic_sync_length;
static bool s_classic_sync_running, s_classic_sync_update;
void board_nfc_stop(void)
{
    if (s_classic_snapshot) {
        const char *edit = getenv("AETHER_NFC_SYNC_EDIT");
        if (edit && *edit) {
            s_classic_sync_data[16] = (uint8_t)strtoul(edit, NULL, 16);
        }
        s_classic_snapshot(
            edit ? s_classic_sync_data : NULL, s_classic_sync_length, s_classic_snapshot_context);
        s_classic_snapshot = NULL;
    }
    s_classic_sync_running = false;
    if (s_magic_active) {
        s_magic_progress.state = s_magic_progress.state == BOARD_NFC_MAGIC_WRITING ? BOARD_NFC_MAGIC_PARTIAL
                                                                                   : BOARD_NFC_MAGIC_IDLE;
        s_magic_active = false;
    }
    if (s_mfc_run && getenv("AETHER_NFC_STOP_DELAY")) {
        s_nfc_stopping_until = lv_tick_get() + 1500;
    }
    s_nfc_field = false;
    s_mfc_run = false;
    s_nfc_operation = false;
    s_type4_running = false;
    s_ul_running = false;
    s_v_running = false;
    memset(&s_v_keys, 0, sizeof s_v_keys);
    s_felica_running = false;
    memset(s_felica_key, 0, sizeof s_felica_key);
    s_ul_reader = false;
}

/* Write: on the Mac there is no tag to write to. It reports "waiting" so the
 * write screen can be looked at, and never completes -- the same honesty as the
 * reader stub. AETHER_NFC_WRITE_OK=1 makes it report DONE after a moment, to
 * screenshot the success state. */
static int s_wr_ticks;
bool board_nfc_write_start(const board_nfc_tag_t *tag, const uint8_t *data, size_t len)
{
    (void)tag;
    (void)data;
    (void)len;
    if (!kbd_here() && INFO.target != BOARD_TARGET_T_DISPLAY_P4_AIR) {
        return false;
    }
    s_wr_ticks = 0;
    s_nfc_operation = true;
    return true;
}
bool board_nfc_ultralight_write_start(
    const board_nfc_tag_t *tag, const uint8_t *dump, size_t size, const uint8_t *key, size_t key_size)
{
    (void)key;
    (void)key_size;
    return board_nfc_write_start(tag, dump, size);
}
bool board_nfc_classic_sync_start(
    const board_nfc_tag_t *tag, const uint8_t *baseline, const uint8_t *modified, size_t length)
{
    if (length > sizeof s_classic_sync_data || !board_nfc_write_start(tag, baseline, length)) {
        return false;
    }
    s_classic_sync_length = length;
    s_classic_sync_running = true;
    s_classic_sync_update = modified == NULL;
    memcpy(s_classic_sync_data, modified ? modified : baseline, length);
    if (s_classic_sync_update) {
        s_classic_sync_data[16] = 0x42;
    }
    return true;
}
bool board_nfc_classic_sync_result(uint8_t *data, size_t length)
{
    if (!s_classic_sync_update || length != s_classic_sync_length) {
        return false;
    }
    memcpy(data, s_classic_sync_data, length);
    s_classic_sync_update = false;
    return true;
}
board_nfc_wr_state_t board_nfc_write_status(int *pct)
{
    s_wr_ticks++;
    if (s_classic_sync_running && s_wr_ticks > 4) {
        if (pct) {
            *pct = 100;
        }
        return getenv("AETHER_NFC_SYNC_WRONG") ? BOARD_NFC_WR_MISMATCH : BOARD_NFC_WR_DONE;
    }
    if (getenv("AETHER_NFC_WRITE_PARTIAL") && s_wr_ticks > 2) {
        if (pct) {
            *pct = 42;
        }
        s_nfc_operation = false;
        return BOARD_NFC_WR_PARTIAL;
    }
    const char *ok = getenv("AETHER_NFC_WRITE_OK");
    if (ok && *ok && *ok != '0' && s_wr_ticks > 20) {
        if (pct) {
            *pct = 100;
        }
        s_nfc_operation = false;
        return BOARD_NFC_WR_DONE;
    }
    if (pct) {
        *pct = 0;
    }
    return BOARD_NFC_WR_WAIT;
}

/* Emulate: no reader on the Mac, so it reports "waiting" (emitting, nobody
 * reading) so the emulate screen is reachable. */
bool board_nfc_classic_emulation_available(void)
{
    return INFO.target != BOARD_TARGET_T_DISPLAY_P4_AIR;
}
bool board_nfc_emulate_start(const board_nfc_tag_t *tag, const uint8_t *data, size_t len)
{
    (void)tag;
    (void)data;
    (void)len;
    s_nfc_operation = kbd_here() || INFO.target == BOARD_TARGET_T_DISPLAY_P4_AIR;
    return s_nfc_operation;
}
bool board_nfc_desfire_emulate_start(const board_nfc_tag_t *tag, const uint8_t *data, size_t length,
    const nfc_desfire_key_t *keys, size_t key_count)
{
    const uint8_t aid[] = {1, 2, 3};
    if (!keys || !key_count || key_count > 2 || keys[0].cipher != NFC_DESFIRE_AES_EV2 || keys[0].number ||
        memcmp(keys[0].application, aid, 3)) {
        return false;
    }
    if (getenv("AETHER_NFC_DESFIRE_WRITE_UI") && key_count != 2) {
        return false;
    }
    if (key_count == 2 && (keys[1].cipher != NFC_DESFIRE_AES_EV2 || keys[1].number != 1 ||
                              memcmp(keys[1].application, aid, 3))) {
        return false;
    }
    for (unsigned i = 0; i < 16; i++) {
        if (keys[0].bytes[i] != i || (key_count == 2 && keys[1].bytes[i] != i + 16)) {
            return false;
        }
    }
    return board_nfc_emulate_start(tag, data, length);
}
bool board_nfc_emulate_classic_saved(const board_nfc_tag_t *tag, const uint8_t *data, size_t length,
    board_nfc_classic_snapshot_cb completion, void *context)
{
    if (length > sizeof s_classic_sync_data || !board_nfc_emulate_start(tag, data, length)) {
        return false;
    }
    s_classic_snapshot = completion;
    s_classic_snapshot_context = context;
    s_classic_sync_length = length;
    memcpy(s_classic_sync_data, data, length);
    return true;
}
board_nfc_emu_state_t board_nfc_emulate_status(void)
{
    return BOARD_NFC_EMU_WAIT;
}

/* --- sensors: still, and level ---------------------------------------- */
/* The accelerometer is the one fake worth *driving*: a constant "flat on a
 * table" reads as a permanent 0 degrees, which makes the Level app look correct
 * without proving any of it. The arrow keys tip the imaginary device instead —
 * see sim/README.md. Two angles are enough to reach every attitude the Level
 * cares about:
 *
 *   pitch  0 = face up on a table, 90 = stood upright
 *   roll       rotation about the screen normal, what a surface level reads
 *
 * Tipping face-up by pitch then spinning by roll gives the gravity vector below.
 * Held upright (pitch 90, roll 0) it is (0, -1, 0), which is what the real part
 * should report — the assumption this whole file exists to make checkable. */
static float s_tilt_pitch;
static float s_tilt_roll;

void board_sim_tilt_nudge(float d_pitch, float d_roll)
{
    s_tilt_pitch += d_pitch;
    s_tilt_roll += d_roll;
    if (s_tilt_pitch < 0.0f) {
        s_tilt_pitch = 0.0f;
    }
    if (s_tilt_pitch > 180.0f) {
        s_tilt_pitch = 180.0f;
    }
    if (s_tilt_roll < -180.0f) {
        s_tilt_roll += 360.0f;
    }
    if (s_tilt_roll > 180.0f) {
        s_tilt_roll -= 360.0f;
    }
    printf("I sim: tilt pitch %.0f deg, roll %.0f deg\n", (double)s_tilt_pitch, (double)s_tilt_roll);
}

void board_sim_tilt_reset(void)
{
    s_tilt_pitch = s_tilt_roll = 0.0f;
    printf("I sim: tilt reset to flat\n");
}

/* One motion sample, in the frame board.h promises. Gravity follows the arrow
 * keys as above; the field is the earth's at Madrid (45 uT, dipping 55) seen
 * by a device whose +X points 40 degrees east of magnetic north, turned by the
 * same tilt -- so a compass tilted in the simulator must keep reading 40,
 * which is tilt compensation checked on the host. No gyro: the fusion then
 * runs on gravity alone, which is a mode it has to support anyway. */
#define SIM_BEARING_DEG 40.0f

bool board_read_motion(board_motion_t *m)
{
    if (!m) {
        return false;
    }
    memset(m, 0, sizeof *m);
    const float d2r = 3.14159265358979323846f / 180.0f;
    const float p = s_tilt_pitch * d2r, r = s_tilt_roll * d2r, h = SIM_BEARING_DEG * d2r;
    const float cp = cosf(p), sp = sinf(p), cr = cosf(r), sr = sinf(r);

    /* body = Rz(roll) * Rx(pitch) * world, world being North-West-Up. */
    m->accel_g[0] = sp * sr;
    m->accel_g[1] = -sp * cr;
    m->accel_g[2] = cp;

    const float dip = 55.0f * d2r;
    float w[3] = {45.0f * cosf(dip), 0.0f, -45.0f * sinf(dip)};
    /* Into a frame turned `h` clockwise: Rz(+h) of the world vector. */
    const float yx = cosf(h) * w[0] - sinf(h) * w[1];
    const float yy = sinf(h) * w[0] + cosf(h) * w[1];
    w[0] = yx;
    w[1] = yy;
    /* Rx(pitch), then Rz(roll). */
    const float px = w[0], py = cp * w[1] - sp * w[2], pz = sp * w[1] + cp * w[2];
    m->mag_ut[0] = cr * px - sr * py;
    m->mag_ut[1] = sr * px + cr * py;
    m->mag_ut[2] = pz;
    m->mag_valid = m->mag_fresh = true;

    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    m->t_us = (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
    return true;
}

/* --- audio + haptics: silent, and honest about it --------------------- */
/* Speaker and microphone live in audio_sim.c, through SDL — the host's own
 * devices. board_set_volume is there too: the system mixer owns the level. */

bool board_haptic_available(void)
{
    return false;
}
bool board_haptic_play(board_haptic_t e, uint8_t gain)
{
    (void)e;
    (void)gain;
    return false;
}

bool board_eth_reset(void)
{
    return true;
}

/* ---- Radio power ----
 *
 * The simulator has no rails to cut, so these report success and REMEMBER, and
 * the remembering is the point: airplane mode's whole job is to leave nothing
 * transmitting, and a stub that silently returns true would let a regression
 * there pass unnoticed on the host. board_sim_coproc_powered() lets the story
 * assert it. */
static bool s_coproc_powered = true;
static bool s_lora_asleep;

bool board_coproc_power(bool on)
{
    s_coproc_powered = on;
    return true;
}
bool board_lora_sleep(bool sleep)
{
    s_lora_asleep = sleep;
    return true;
}
/* The simulator's chip is known from the start (board_lora_kind()); this is
 * only the boot-time identification svc_mesh asks for, left asleep. */
board_lora_kind_t board_lora_start(void)
{
    s_lora_asleep = true;
    return board_lora_kind();
}
void board_lora_stop(void)
{
    s_lora_asleep = true;
}
bool board_prepare_power_off(void)
{
    return true;
}

bool board_sim_coproc_powered(void)
{
    return s_coproc_powered;
}
bool board_sim_lora_asleep(void)
{
    return s_lora_asleep;
}

bool board_imu_sleep(bool sleep)
{
    (void)sleep;
    return true;
}

/* The restart path unmounts before rebooting. On the host there is nothing
 * mounted, but the call has to exist or the menu will not link — and a menu
 * that only links on the device is a menu nobody photographs. */
void board_sd_unmount(void)
{
}

/* No rails to cycle on the host: a restart is a restart. */
void board_restart(void)
{
    esp_restart();
}

/* The simulator has no peripherals to fail. AETHER_SIM_DEGRADED lets the
 * degraded row be SEEN without a broken board — otherwise the only screen that
 * reports a hardware fault is the one screen nobody can photograph. */
const char *board_degraded(void)
{
    const char *e = getenv("AETHER_SIM_DEGRADED");
    return (e && e[0]) ? e : NULL;
}

/* --- sub-GHz (CC1101) ------------------------------------------------------
 *
 * The Mac has no radio, so what runs up here is everything above it: the three
 * screens, the store on the sim's /sdcard, and the transmit confirmation. A
 * scripted pair of signals arrives a moment after the app starts listening, so
 * the list, the detail view and the save path can be screenshotted against
 * something -- a photograph of an empty screen proves nothing.
 *
 * The text of each is a REAL decoder's rendering, copied from what Flipper's
 * princeton.c and came.c print, so the layout is exercised against the shape
 * the firmware will actually produce -- multi-line, with its own field names.
 *
 * AETHER_SUBGHZ_QUIET=1 gives the empty band instead, for the empty state. */
#include "flipper_subghz.h"
static bool s_sg_running;
static bool s_sg_recording;
static uint32_t s_sg_freq;
static uint8_t s_sg_preset;
static int s_sg_ticks;
static size_t s_sg_record_len;
static uint32_t s_sg_record_started;

static const board_subghz_signal_t SG_SCRIPT[] = {
    {
        .protocol = "Princeton",
        .text = "Princeton 24bit\nKey:0x004C5A31\nSn:0x4C5A3 Btn:1\nTe:400us",
        .hash = 0x5A,
        .frequency = 433920000u,
        .preset = 0,
        .age_ms = 2000,
        .count = 4,
        .pulses = 151,
        .sub = "Filetype: Flipper SubGhz Key File\nVersion: 1\n"
               "Frequency: 433920000\nPreset: FuriHalSubGhzPresetOok650Async\n"
               "Protocol: Princeton\nBit: 24\nKey: 00 00 00 00 00 4C 5A 31\nTE: 400\nGuard_time: 36\n",
    },
    {
        .protocol = "CAME",
        .text = "CAME 12bit\nKey:0x000000E1\nYek:0x00000087",
        .hash = 0xE1,
        .frequency = 433920000u,
        .preset = 0,
        .age_ms = 40000,
        .count = 2,
        .pulses = 96,
        .sub = "Filetype: Flipper SubGhz Key File\nVersion: 1\n"
               "Frequency: 433920000\nPreset: FuriHalSubGhzPresetOok650Async\n"
               "Protocol: CAME\nBit: 12\nKey: 00 00 00 00 00 00 00 E1\n",
    },
    /* A rolling code, so the refusal path and its card are on screen in the
     * simulator and not only in front of a real gate. Nice FloR-S is what a
     * Nice remote actually produces, and its serial is deliberately not
     * meaningful here: without the manufacturer table the firmware cannot
     * print a true one either. */
    {
        .protocol = "Nice FloR-S",
        .text = "Nice FloR-S 52bit\nKey:0x1A72B004C5A31\nSn:0x04C5A Btn:1",
        .hash = 0x7B,
        .frequency = 433920000u,
        .preset = 0,
        .age_ms = 9000,
        .count = 3,
        .pulses = 210,
        .rolling = true,
        .sub = "Filetype: Flipper SubGhz Key File\n"
               "Version: 1\n"
               "Frequency: 433920000\n"
               "Preset: FuriHalSubGhzPresetOok650Async\n"
               "Protocol: Nice FloR-S\n"
               "Bit: 52\n"
               "Key: 00 01 A7 2B 00 4C 5A 31\n",
    },
};

bool board_subghz_protocol_is_rolling(const char *protocol)
{
    return flipper_subghz_protocol_is_rolling(protocol);
}

/* --- the analyser, scripted ------------------------------------------------
 * A sweep the UI can be photographed against: three channels that answer and a
 * cursor that walks the band. The real one is board_subghz.cpp's. */
static bool s_sg_sweeping;
static uint32_t s_sg_sweep_ticks, s_sg_sweep_started;
#include "subghz_acquisition.h"
static bool s_sg_narrow, s_sg_baseline;
static sg_acquisition_t s_sg_channels[2];
static board_subghz_peak_t s_sg_peaks[2];
static uint32_t s_sg_pass, s_sg_hit_when[2], s_sg_sample_when;
static uint32_t sp_now_ms(void);

static const uint32_t SG_SWEEP[] = {
    300000000u,
    315000000u,
    330000000u,
    390000000u,
    418000000u,
    433420000u,
    433920000u,
    434420000u,
    868350000u,
    915000000u,
    925000000u,
    928000000u,
};
#define SG_SWEEP_COUNT ((int)(sizeof(SG_SWEEP) / sizeof(SG_SWEEP[0])))

bool board_subghz_analyse_start(void)
{
    if (board_subghz_radio() == BOARD_SUBGHZ_RADIO_NONE) {
        return false;
    }
    s_sg_running = false;
    s_sg_sweeping = true;
    s_sg_sweep_ticks = 0;
    s_sg_sweep_started = sp_now_ms();
    s_sg_narrow = false;
    return true;
}

bool board_subghz_analyse_start_narrow(void)
{
    if (!board_subghz_analyse_start()) {
        return false;
    }
    s_sg_narrow = s_sg_baseline = true;
    s_sg_pass = 0;
    for (int i = 0; i < 2; i++) {
        sg_acquisition_init(&s_sg_channels[i]);
        s_sg_peaks[i] = (board_subghz_peak_t){.frequency = i ? 927000000u : 433920000u, .peak_dbm = -127};
        s_sg_hit_when[i] = 0;
    }
    return true;
}

static void sg_acquisition_fixture(void)
{
    uint32_t target = (sp_now_ms() - s_sg_sweep_started) / (4u * SG_SWEEP_COUNT);
    while (s_sg_pass < target) {
        s_sg_pass++;
        s_sg_sample_when = s_sg_sweep_started + s_sg_pass * 4u * SG_SWEEP_COUNT;
        /* The stronger 927 MHz ambient signal fluctuates with the remote idle
         * too. The 433.92 MHz carrier follows the user's press/release. */
        float readings[2] = {
            s_sg_baseline || getenv("AETHER_SUBGHZ_REMOTE_RELEASED") ? -95 : -58, s_sg_pass % 4 ? -75 : -48};
        for (int i = 0; i < 2; i++) {
            board_subghz_peak_t *p = &s_sg_peaks[i];
            bool hit = sg_acquisition_observe(&s_sg_channels[i], readings[i], s_sg_baseline);
            p->rssi_dbm = readings[i];
            p->samples++;
            if (hit) {
                p->hits++;
                p->floor_dbm = s_sg_channels[i].floor;
                p->hit_dbm = readings[i];
                if (readings[i] > p->peak_dbm) {
                    p->peak_dbm = readings[i];
                }
                s_sg_hit_when[i] = s_sg_sample_when;
            }
        }
    }
}

bool board_subghz_analyse_begin_search(void)
{
    if (!s_sg_sweeping) {
        return false;
    }
    sg_acquisition_fixture();
    for (int i = 0; i < 2; i++) {
        sg_acquisition_search(&s_sg_channels[i]);
    }
    s_sg_baseline = false;
    return true;
}

void board_subghz_analyse_stop(void)
{
    s_sg_sweeping = false;
}

/* --- the spectrum, synthesised ---------------------------------------------
 * The real one is board_subghz.cpp's. This one folds sweeps into the same
 * spec_acc the device uses, from an air modelled on what V1 measured on
 *: a floor near -91 dBm (lower with a narrow filter), the
 * GSM-900 downlink at 925-960 MHz, LTE-800 at 779, a steady -74 at 868.35 and
 * a remote at 433.92 that is pressed for a second every four. Paced by the
 * wall clock at the rates the device reached, so the waterfall moves at the
 * speed it would. */
#include "spec_acc.h"

static spec_acc_t s_sp_acc;
static int8_t s_sp_rows[SPEC_ROWS * SPEC_STEPS_MAX];
static uint32_t s_sp_freq[SPEC_STEPS_MAX];
static float s_sp_sweep[SPEC_STEPS_MAX];
static uint16_t s_sp_n;
static uint8_t s_sp_bw;
static uint16_t s_sp_rate_x10;
static bool s_sp_on;
/* Which radio the one synthesised sweep is: the CC1101's or the LR2021's.
 * The app runs one at a time, as the device does. */
static bool s_sp_lora;
static float s_sp_rbw_mhz = 0.812f, s_sp_floor_db = -91.0f;
static uint32_t s_sp_lora_rbw_hz; /* what the app asked the LoRa sweep for */
static uint32_t s_sp_last_ms, s_sp_t0_ms;
static uint32_t s_sp_fixture_hz;

/* Independent single-carrier fixture for Espectro's UI regression. */
uint16_t board_sim_spectrum_frequencies(uint32_t *out, uint16_t cap)
{
    if (!s_sp_on) {
        return 0;
    }
    const uint16_t n = cap > s_sp_n ? s_sp_n : cap;
    if (out && n) {
        memcpy(out, s_sp_freq, n * sizeof(*out));
    }
    return n;
}

/* The filter the app asked the LoRa sweep for, in hertz; 0 when none runs. */
uint32_t board_sim_lora_spectrum_rbw_hz(void)
{
    return s_sp_on && s_sp_lora ? s_sp_lora_rbw_hz : 0;
}

void board_sim_spectrum_carrier(uint32_t hz)
{
    s_sp_fixture_hz = hz;
    if (!s_sp_on || !hz) {
        return;
    }
    spec_acc_init(&s_sp_acc, s_sp_n, 1, s_sp_rows);
    for (uint16_t i = 0; i < s_sp_n; i++) {
        s_sp_sweep[i] = -100.0f;
    }
    spec_acc_push(&s_sp_acc, s_sp_sweep);
    for (uint16_t i = 0; i < s_sp_n; i++) {
        s_sp_sweep[i] = s_sp_freq[i] == hz ? -40.0f : -100.0f;
    }
    spec_acc_push(&s_sp_acc, s_sp_sweep);
}

static uint32_t sp_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull);
}

/* Whether emitter `who` transmits in time slot `slot`, `pct` percent of the
 * slots: a hash, so every step of one sweep agrees. */
static bool sp_slot_hit(uint32_t slot, uint32_t who, uint32_t pct)
{
    uint32_t x = slot * 2654435761u ^ who * 2246822519u;
    x ^= x >> 15;
    x *= 2246822519u;
    x ^= x >> 13;
    return x % 100u < pct;
}

/* Channel 6's duty in percent of 40 ms slots: 10 by default, the room V1
 * measured; AETHER_SIM_24_BUSY sets a crowded one (read when a sweep starts). */
static uint32_t s_sp_busy_pct = 10;

static float sp_air(uint32_t hz, uint32_t t_ms, float floor_db)
{
    if (s_sp_fixture_hz) {
        return hz == s_sp_fixture_hz ? -40.0f : -100.0f;
    }
    const float mhz = (float)hz / 1e6f;
    float db = floor_db + (float)((rand() % 30) - 15) / 10.0f;
    const float rbw = s_sp_rbw_mhz;
#define SP_PEAK(c, p, w)                           \
    do {                                           \
        float d_ = fabsf(mhz - (c));               \
        float v_ = (p) - d_ / ((w) + rbw) * 30.0f; \
        if (v_ > db)                               \
            db = v_;                               \
    } while (0)
    for (float c = 925.2f; c < 960.0f; c += 1.6f) {
        SP_PEAK(c, -62.0f - (float)(((int)(c * 10)) % 7) * 2.5f, 0.1f);
    }
    SP_PEAK(779.0f, -66.0f, 4.0f);
    SP_PEAK(868.35f, -74.0f, 0.05f);
    SP_PEAK(920.0f, -61.0f, 0.02f);
    if ((t_ms / 1000u) % 4u == 0) {
        SP_PEAK(433.92f, -44.0f, 0.15f);
    }
    if ((t_ms / 700u) % 9u == 0) {
        SP_PEAK(869.6f, -58.0f, 0.06f);
    }
    /* What only the LR2021 reaches: the LTE-800 downlink as V1 sees it
     * (-61 at its strongest), a few DVB-T multiplexes, the
     * board's 880 MHz spur, and 2.4 GHz -- Wi-Fi on 1, 6 and 11 in bursts,
     * BLE advertising on 37/38/39. */
    for (float c = 793.0f; c < 821.0f; c += 5.0f) {
        SP_PEAK(c, -61.0f - (float)(((int)c) % 3) * 4.0f, 2.2f);
    }
    SP_PEAK(498.0f, -84.0f, 3.8f);
    SP_PEAK(618.0f, -80.0f, 3.8f);
    SP_PEAK(880.0f, -75.0f, 0.01f);
    if (mhz > 1500.0f) {
        SP_PEAK(1842.5f, -71.0f, 30.0f);      /* LTE 1800 downlink */
        SP_PEAK(2140.0f, -74.0f, 25.0f);      /* LTE 2100 downlink */
    }
    if (mhz > 2000.0f) {
        /* Bursts at the duty V1 measured (ESPECTRO §8.5): over -80 dBm the
         * busiest Wi-Fi channel is occupied on about one sweep in ten. A
         * burst covers its whole channel for a 40 ms slot, so it is drawn by
         * slot, not by step. */
        const uint32_t slot = t_ms / 40u;
        if (sp_slot_hit(slot, 1u, s_sp_busy_pct)) {
            SP_PEAK(2437.0f, -52.0f - (float)(rand() % 8), 9.0f);
        }
        if (sp_slot_hit(slot, 2u, 6u)) {
            SP_PEAK(2412.0f, -60.0f, 9.0f);
        }
        if (sp_slot_hit(slot, 3u, 4u)) {
            SP_PEAK(2462.0f, -66.0f, 9.0f);
        }
        if (sp_slot_hit(slot, 4u, 3u)) {
            SP_PEAK(2402.0f, -58.0f, 0.5f);
            SP_PEAK(2480.0f, -58.0f, 0.5f);
        }
    }
#undef SP_PEAK
    return db;
}

/* The LR2021's 2.4 GHz occupancy (board_lora_occ_*): the same sweep, each
 * reading folded into the real rfscan_acc as one bit over the threshold, as
 * board.cpp does. */
#include "rfscan_acc.h"
static bool s_lo_on;
static int8_t s_lo_thr = -80;
static rfscan_acc_t s_lo_acc;

static void sp_fold_occ(void)
{
    if (!s_lo_on) {
        return;
    }
    uint8_t bits[RFSCAN_BYTES] = {0};
    for (uint16_t i = 0; i < s_sp_n && i < RFSCAN_CHANNELS; i++) {
        if (s_sp_sweep[i] > (float)s_lo_thr) {
            bits[i >> 3] |= (uint8_t)(1u << (i & 7));
        }
    }
    rfscan_acc_push(&s_lo_acc, bits);
}

static void sp_pump(void)
{
    if (!s_sp_on) {
        return;
    }
    const uint32_t now = sp_now_ms();
    const uint32_t per_sec = s_sp_rate_x10 / 10u ? s_sp_rate_x10 / 10u : 1u;
    if (s_sp_last_ms == 0) {
        s_sp_last_ms = now;
    }
    uint32_t due = ((now - s_sp_last_ms) * per_sec) / 1000u;
    if (due == 0) {
        return;
    }
    s_sp_last_ms = now;
    if (due > 8) {
        due = 8;
    }
    const float floor_db = s_sp_floor_db;
    for (uint32_t k = 0; k < due; k++) {
        for (uint16_t i = 0; i < s_sp_n; i++) {
            s_sp_sweep[i] = sp_air(s_sp_freq[i], now - s_sp_t0_ms, floor_db);
        }
        spec_acc_push(&s_sp_acc, s_sp_sweep);
        sp_fold_occ();
    }
}

bool board_subghz_spectrum_start(
    const uint32_t *freqs, uint16_t n, uint8_t chanbw, uint16_t dwell_us, uint8_t row_sweeps)
{
    if (board_subghz_radio() == BOARD_SUBGHZ_RADIO_NONE || !freqs || n == 0) {
        return false;
    }
    s_lo_on = false;
    s_sg_running = false;
    s_sg_sweeping = false;
    s_sp_n = n > SPEC_STEPS_MAX ? SPEC_STEPS_MAX : n;
    memcpy(s_sp_freq, freqs, sizeof(uint32_t) * s_sp_n);
    s_sp_bw = chanbw;
    s_sp_lora = false;
    s_sp_rbw_mhz = chanbw == 0x00 ? 0.812f : chanbw == 0x80 ? 0.203f : chanbw == 0xC0 ? 0.101f : 0.058f;
    s_sp_floor_db = chanbw == 0xF0 ? -97.0f : chanbw == 0xC0 ? -95.0f : -91.0f;
    /* The device's own figure: ~250 us a step plus the dwell. */
    const uint32_t sweep_us = (uint32_t)s_sp_n * (250u + dwell_us) + 2000u;
    s_sp_rate_x10 = (uint16_t)(10000000u / sweep_us);
    spec_acc_init(&s_sp_acc, s_sp_n, row_sweeps, s_sp_rows);
    s_sp_on = true;
    s_sp_t0_ms = sp_now_ms();
    s_sp_last_ms = 0;
    /* Pre-filled, as the nRF24's is: a --shot fires the instant the screen
     * exists, and a waterfall of two rows is a picture of nothing. */
    const float floor_db = s_sp_floor_db;
    for (int k = 0; k < SPEC_ROWS * row_sweeps / 2; k++) {
        const uint32_t t = (uint32_t)k * 10000u / (s_sp_rate_x10 ? s_sp_rate_x10 : 1u);
        for (uint16_t i = 0; i < s_sp_n; i++) {
            s_sp_sweep[i] = sp_air(s_sp_freq[i], t, floor_db);
        }
        spec_acc_push(&s_sp_acc, s_sp_sweep);
    }
    return true;
}

void board_subghz_spectrum_stop(void)
{
    if (!s_sp_lora) {
        s_sp_on = false;
    }
}
bool board_subghz_spectrum_running(void)
{
    return s_sp_on && !s_sp_lora;
}

static bool sp_read(board_spectrum_snapshot_t *out, uint16_t win_rows);
bool board_subghz_spectrum_read(board_spectrum_snapshot_t *out, uint16_t win_rows)
{
    if (out && s_sp_lora) {
        out->running = false;
        out->n = 0;
        return false;
    }
    return sp_read(out, win_rows);
}

static bool sp_read(board_spectrum_snapshot_t *out, uint16_t win_rows)
{
    if (!out) {
        return false;
    }
    sp_pump();
    out->running = s_sp_on;
    out->rate_x10 = s_sp_on ? s_sp_rate_x10 : 0;
    out->step_us = 0;
    if (!s_sp_on) {
        out->n = 0;
        return false;
    }
    out->n = s_sp_acc.n;
    out->sweeps = s_sp_acc.sweeps;
    out->peak = spec_acc_peak(&s_sp_acc, win_rows);
    for (uint16_t i = 0; i < s_sp_acc.n; i++) {
        out->last[i] = s_sp_acc.last[i];
        out->max[i] = spec_acc_max(&s_sp_acc, i, win_rows);
        const float f = s_sp_acc.floor_[i];
        out->floor[i] = f <= SPEC_NONE ? SPEC_NONE : (int8_t)(f - 0.5f);
    }
    return true;
}

size_t board_subghz_spectrum_rows(int8_t *dst, size_t max_rows)
{
    if (!dst || !s_sp_on || s_sp_lora) {
        return 0;
    }
    sp_pump();
    return spec_acc_rows(&s_sp_acc, dst, max_rows);
}

/* --- the LR2021's sweep, on the same synthesised air ------------------------
 * board.cpp's real one lends Meshtastic's radio; here there is nothing to lend,
 * so "lent from Meshtastic" follows the same question the device asks -- was
 * Meshtastic on? AETHER_SIM_LORA=lr2021 (V1) or the V2 target fits the chip. */
#include "svc_mesh.h"
static bool s_ls_from_mesh;

bool board_lora_spectrum_available(void)
{
    return board_lora_kind() == BOARD_LORA_LR2021;
}

/* V1's SX1262 sweeps too (AETHER_SIM_LORA=sx1262). */
bool board_lora_sweep_available(void)
{
    return board_lora_spectrum_available() || board_lora_kind() == BOARD_LORA_SX1262;
}

bool board_lora_spectrum_start(
    const uint32_t *freqs, uint16_t n, uint32_t rbw_hz, uint16_t dwell_us, uint8_t row_sweeps)
{
    if (!board_lora_sweep_available() || !freqs || n == 0) {
        return false;
    }
    s_lo_on = false;
    s_sp_n = n > SPEC_STEPS_MAX ? SPEC_STEPS_MAX : n;
    memcpy(s_sp_freq, freqs, sizeof(uint32_t) * s_sp_n);
    s_sp_lora = true;
    s_sp_lora_rbw_hz = rbw_hz;
    s_sp_rbw_mhz = (float)rbw_hz / 1e6f;
    /* -105 dBm at 128 kHz as measured, widening with the filter. */
    s_sp_floor_db = -105.0f + 10.0f * log10f(s_sp_rbw_mhz / 0.128f);
    /* The device's figure: ~400 us a step plus the dwell. */
    const uint32_t sweep_us = (uint32_t)s_sp_n * (400u + dwell_us) + 2000u;
    s_sp_rate_x10 = (uint16_t)(10000000u / sweep_us);
    spec_acc_init(&s_sp_acc, s_sp_n, row_sweeps, s_sp_rows);
    s_sp_on = true;
    s_ls_from_mesh = svc_mesh_running();
    s_sp_t0_ms = sp_now_ms();
    s_sp_last_ms = 0;
    for (int k = 0; k < SPEC_ROWS * row_sweeps / 2; k++) {
        const uint32_t t = (uint32_t)k * 10000u / (s_sp_rate_x10 ? s_sp_rate_x10 : 1u);
        for (uint16_t i = 0; i < s_sp_n; i++) {
            s_sp_sweep[i] = sp_air(s_sp_freq[i], t, s_sp_floor_db);
        }
        spec_acc_push(&s_sp_acc, s_sp_sweep);
    }
    return true;
}

void board_lora_spectrum_stop(void)
{
    if (s_sp_lora) {
        s_sp_on = false;
        s_sp_lora = false;
        s_lo_on = false;
    }
}
bool board_lora_spectrum_running(void)
{
    return s_sp_on && s_sp_lora;
}

bool board_lora_occ_start(int8_t threshold_dbm, uint16_t window)
{
    static uint32_t freqs[RFSCAN_CHANNELS];
    for (int ch = 0; ch < RFSCAN_CHANNELS; ch++) {
        freqs[ch] = 2400000000u + (uint32_t)ch * 1000000u;
    }
    const char *busy = getenv("AETHER_SIM_24_BUSY");
    s_sp_busy_pct = busy && atoi(busy) > 0 && atoi(busy) <= 100 ? (uint32_t)atoi(busy) : 10u;
    s_lo_on = false;
    if (!board_lora_spectrum_start(freqs, RFSCAN_CHANNELS, 1111000, 100, 4)) {
        return false;
    }
    s_lo_thr = threshold_dbm;
    rfscan_acc_init(&s_lo_acc, window);
    s_lo_on = true;
    /* Pre-filled, as the nRF24's is: seventy rows of history. */
    for (int k = 0; k < RFSCAN_ROW_SWEEPS * 70; k++) {
        const uint32_t t = (uint32_t)k * 10000u / (s_sp_rate_x10 ? s_sp_rate_x10 : 1u);
        for (uint16_t i = 0; i < s_sp_n; i++) {
            s_sp_sweep[i] = sp_air(s_sp_freq[i], t, s_sp_floor_db);
        }
        sp_fold_occ();
    }
    return true;
}
bool board_lora_occ_running(void)
{
    return s_lo_on && board_lora_spectrum_running();
}
void board_lora_occ_set_threshold(int8_t threshold_dbm)
{
    if (threshold_dbm == s_lo_thr) {
        return;
    }
    s_lo_thr = threshold_dbm;
    rfscan_acc_clear(&s_lo_acc);
}
void board_lora_occ_set_window(uint16_t sweeps)
{
    rfscan_acc_set_window(&s_lo_acc, sweeps);
}
bool board_lora_occ_read(board_nrf_snapshot_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->running = board_lora_occ_running();
    if (!out->running) {
        return false;
    }
    sp_pump();
    out->rate_x10 = s_sp_rate_x10;
    for (uint8_t ch = 0; ch < RFSCAN_CHANNELS; ch++) {
        out->permille[ch] = rfscan_acc_permille(&s_lo_acc, ch);
        if (rfscan_acc_last(&s_lo_acc, ch)) {
            out->last[ch >> 3] |= (uint8_t)(1u << (ch & 7));
        }
    }
    out->peak_ch = rfscan_acc_peak(&s_lo_acc);
    out->max_permille = rfscan_acc_permille(&s_lo_acc, out->peak_ch);
    out->denom = rfscan_acc_denom(&s_lo_acc);
    out->sweeps = s_lo_acc.total;
    return true;
}
size_t board_lora_occ_read_rows(uint8_t *dst, size_t max)
{
    if (!dst || max == 0 || !board_lora_occ_running()) {
        return 0;
    }
    sp_pump();
    return rfscan_acc_rows(&s_lo_acc, dst, max);
}
bool board_lora_spectrum_read(board_spectrum_snapshot_t *out, uint16_t win_rows)
{
    if (out && !s_sp_lora) {
        out->running = false;
        out->n = 0;
        return false;
    }
    return sp_read(out, win_rows);
}
size_t board_lora_spectrum_rows(int8_t *dst, size_t max_rows)
{
    if (!dst || !s_sp_on || !s_sp_lora) {
        return 0;
    }
    sp_pump();
    return spec_acc_rows(&s_sp_acc, dst, max_rows);
}
/* --- the LoRa chip's zoom -----------------------------------------------------
 * Rows of 256 half-dB bins, in display order, at the rate the device makes
 * them (four FFTs a row, ~23 rows a second at 250 kS/s). The picture is the
 * one measured at 869.525 MHz on V1's LR2021: a flat floor inside the filter,
 * ±50 kHz there and ±100 on the SX1262, the roll-off past it, four narrow lines
 * 30 kHz apart, and a signal that keys on and off. */
static bool s_fft_on, s_fft_mesh;
static uint32_t s_fft_centre, s_fft_rate, s_fft_rows, s_fft_gen, s_fft_t0;
static uint8_t s_fft_ring[BOARD_LORA_FFT_ROWS][BOARD_LORA_FFT_BINS];
static uint8_t s_fft_avg[BOARD_LORA_FFT_BINS];
static uint32_t s_fft_rng = 1;

static int fft_noise(void)
{
    s_fft_rng = s_fft_rng * 1103515245u + 12345u;
    return (int)((s_fft_rng >> 16) % 9) - 4;
}

static int fft_bin_of(int32_t off_hz)
{
    return BOARD_LORA_FFT_BINS / 2 + (int)((int64_t)off_hz * BOARD_LORA_FFT_BINS / (int32_t)s_fft_rate);
}

static uint32_t fft_passband(void)
{
    if (board_lora_kind() == BOARD_LORA_SX1262) {
        return s_fft_rate == 250000u ? 100000u : 62500u;
    }
    return 50000u / 250u * (s_fft_rate / 1000u);
}

static void fft_row(uint32_t t_ms, uint8_t *row)
{
    const int32_t pb = (int32_t)fft_passband();
    static const int32_t LINES[4] = {-40500, -10000, 20000, 50500};
    const bool keyed = (t_ms / 700u) % 3u == 0;
    for (int k = 0; k < BOARD_LORA_FFT_BINS; k++) {
        const int32_t off =
            (int32_t)((int64_t)(k - BOARD_LORA_FFT_BINS / 2) * (int32_t)s_fft_rate / BOARD_LORA_FFT_BINS);
        int v = 120 + fft_noise();
        const int32_t over = (off < 0 ? -off : off) - pb;
        if (over > 0) {
            v -= (int)(over / 1000);
        }
        if (keyed) {
            const int d = k - fft_bin_of(12000);
            if (d >= -3 && d <= 3) {
                v += 50 - d * d * 4;
            }
        }
        row[k] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    for (int i = 0; i < 4; i++) {
        const int k = fft_bin_of(LINES[i]);
        if (k >= 0 && k < BOARD_LORA_FFT_BINS) {
            row[k] = (uint8_t)(row[k] + 34);
        }
    }
}

static void fft_pump(void)
{
    if (!s_fft_on) {
        return;
    }
    const uint32_t per_row_ms = s_fft_rate == 250000u ? 16000u / 419u : 16000u / 400u;
    const uint32_t now = sp_now_ms() - s_fft_t0;
    while ((s_fft_rows + 1) * per_row_ms <= now + BOARD_LORA_FFT_ROWS * per_row_ms) {
        fft_row(s_fft_rows * per_row_ms, s_fft_ring[s_fft_rows % BOARD_LORA_FFT_ROWS]);
        s_fft_rows++;
    }
}

static void fft_tune(uint32_t centre, uint32_t rate)
{
    s_fft_centre = centre;
    s_fft_rate = rate;
    s_fft_rows = 0;
    s_fft_gen++;
    /* A screenful of history already there, as after a few seconds on the device. */
    s_fft_t0 = sp_now_ms();
}

bool board_lora_fft_available(void)
{
    return board_lora_sweep_available();
}
bool board_lora_fft_start(uint32_t centre_hz, uint32_t rate_hz)
{
    if (!board_lora_fft_available() || (rate_hz != 125000 && rate_hz != 250000)) {
        return false;
    }
    fft_tune(centre_hz, rate_hz);
    s_fft_mesh = svc_mesh_running();
    s_fft_on = true;
    return true;
}
bool board_lora_fft_tune(uint32_t centre_hz, uint32_t rate_hz)
{
    if (!s_fft_on || (rate_hz != 125000 && rate_hz != 250000)) {
        return false;
    }
    fft_tune(centre_hz, rate_hz);
    return true;
}
void board_lora_fft_stop(void)
{
    s_fft_on = false;
}
bool board_lora_fft_running(void)
{
    return s_fft_on;
}
bool board_lora_fft_read(board_lora_fft_info_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!s_fft_on) {
        return false;
    }
    fft_pump();
    out->running = true;
    out->centre_hz = s_fft_centre;
    out->rate_hz = s_fft_rate;
    out->passband_hz = fft_passband();
    /* V1's overlapped single-segment FFTs: a longer capture at the narrow rate. */
    out->fps_x10 = s_fft_rate == 250000u ? 4190 : 4000;
    out->rows = s_fft_rows;
    out->gen = s_fft_gen;
    const uint32_t n = s_fft_rows < 8 ? s_fft_rows : 8;
    for (int k = 0; k < BOARD_LORA_FFT_BINS; k++) {
        uint32_t sum = 0;
        for (uint32_t r = 0; r < n; r++) {
            sum += s_fft_ring[(s_fft_rows - 1 - r) % BOARD_LORA_FFT_ROWS][k];
        }
        s_fft_avg[k] = (uint8_t)(n ? sum / n : 0);
    }
    memcpy(out->avg, s_fft_avg, sizeof out->avg);
    return true;
}
size_t board_lora_fft_rows(uint8_t *dst, size_t max_rows)
{
    if (!dst || !s_fft_on) {
        return 0;
    }
    fft_pump();
    const size_t n = max_rows < s_fft_rows
                         ? max_rows
                         : (s_fft_rows < BOARD_LORA_FFT_ROWS ? s_fft_rows : BOARD_LORA_FFT_ROWS);
    for (size_t r = 0; r < n; r++) {
        memcpy(dst + r * BOARD_LORA_FFT_BINS, s_fft_ring[(s_fft_rows - 1 - r) % BOARD_LORA_FFT_ROWS],
            BOARD_LORA_FFT_BINS);
    }
    return n;
}

/* The ADS-B replay stands in for the background borrower: it holds the radio
 * while nothing reserves it and no sweep has it, as the real one does
 * (board_lora_adsb.cpp). */
static atomic_bool s_lora_reserved;
static atomic_bool s_lora_session_reserved;
void board_lora_reserve(bool on)
{
    atomic_store(&s_lora_reserved, on);
}
void board_lora_session_reserve(bool on)
{
    atomic_store(&s_lora_session_reserved, on);
}
bool board_lora_adsb_listening(void);
bool board_lora_air868_listening(void);
bool board_lora_lent_to_background(void)
{
    return board_lora_adsb_listening() || board_lora_air868_listening();
}
bool board_lora_lent(void)
{
    return (s_sp_on && s_sp_lora) || s_fft_on || board_lora_lent_to_background();
}
bool board_lora_lent_from_mesh(void)
{
    return (s_sp_on && s_sp_lora && s_ls_from_mesh) || (s_fft_on && s_fft_mesh);
}
bool board_subghz_analysing(void)
{
    return s_sg_sweeping;
}

uint8_t board_subghz_analyse_peaks(board_subghz_peak_t *out, uint8_t max)
{
    if (!out || max == 0 || !s_sg_sweeping) {
        return 0;
    }
    if (getenv("AETHER_SUBGHZ_QUIET")) {
        return 0;
    }
    if (s_sg_narrow) {
        sg_acquisition_fixture();
        uint8_t n = 0;
        uint32_t now = sp_now_ms();
        for (int i = 0; i < 2 && n < max; i++) {
            if (s_sg_peaks[i].hits) {
                out[n] = s_sg_peaks[i];
                out[n].age_ms = now - s_sg_hit_when[i];
                out[n].sample_age_ms = now - s_sg_sample_when;
                n++;
            }
        }
        return n;
    }

    /* Six, not three: the list has to OVERFLOW for the scroll to be worth
     * testing, and the scroll is what the in-place row update exists for. */
    static const struct {
        uint32_t hz;
        float dbm;
        uint16_t hits;
        uint32_t age;
    } SCRIPT[] = {
        {433920000u, -42.0f, 6, 0},
        {868350000u, -71.0f, 1, 14000},
        {434420000u, -76.0f, 2, 18000},
        {315000000u, -88.0f, 1, 31000},
        {390000000u, -91.0f, 1, 44000},
        {925000000u, -94.0f, 1, 58000},
    };
    const uint8_t have = (uint8_t)(sizeof(SCRIPT) / sizeof(SCRIPT[0]));
    const uint8_t n = have < max ? have : max;
    for (uint8_t i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        out[i].frequency = SCRIPT[i].hz;
        out[i].peak_dbm = SCRIPT[i].dbm;
        out[i].floor_dbm = -96.0f;
        out[i].hits = SCRIPT[i].hits;
        out[i].age_ms = SCRIPT[i].age;
    }
    return n;
}

void board_subghz_analyse_state(
    uint32_t *frequency, float *rssi, uint16_t *index, uint16_t *total, uint32_t *sweeps)
{
    s_sg_sweep_ticks = (sp_now_ms() - s_sg_sweep_started) / 4u;
    const int i = (int)(s_sg_sweep_ticks % SG_SWEEP_COUNT);
    if (frequency) {
        *frequency = SG_SWEEP[i];
    }
    if (rssi) {
        *rssi = -92.0f + (float)((s_sg_sweep_ticks * 11) % 45);
    }
    if (index) {
        *index = (uint16_t)(i + 1);
    }
    if (total) {
        *total = (uint16_t)SG_SWEEP_COUNT;
    }
    if (sweeps) {
        *sweeps = s_sg_sweep_ticks / SG_SWEEP_COUNT;
    }
}

/* The host uses the same file format and protocol encoders as the device.
 * Only the radio measurements and on-air signals are fixtures. */
size_t board_subghz_encode(const board_subghz_signal_t *sig, int32_t *buf, size_t cap)
{
    if (!sig || !buf || !cap || !sig->sub[0]) {
        return 0;
    }
    return flipper_subghz_pulses_from_sub(sig->sub, buf, cap);
}

bool board_subghz_save(
    const char *path, const board_subghz_signal_t *sig, const int32_t *pulses, size_t count)
{
    if (!path || !sig) {
        return false;
    }
    if (sig->sub[0]) {
        return flipper_subghz_file_save_key(path, sig->sub);
    }
    return flipper_subghz_file_save_raw(
        path, sig->frequency, (flipper_subghz_preset_t)sig->preset, pulses, count);
}

bool board_subghz_load(
    const char *path, board_subghz_signal_t *sig, int32_t *pulses, size_t cap, size_t *count)
{
    if (!path || !sig) {
        return false;
    }
    memset(sig, 0, sizeof(*sig));
    if (count) {
        *count = 0;
    }
    flipper_subghz_file_info_t info;
    if (!flipper_subghz_file_info(path, &info)) {
        return false;
    }
    /* Truncated like the device's copy_str: no protocol name comes near it. */
    snprintf(sig->protocol, sizeof(sig->protocol), "%.*s", (int)sizeof(sig->protocol) - 1, info.protocol);
    sig->frequency = info.frequency;
    sig->preset = (uint8_t)info.preset;
    sig->rolling = flipper_subghz_protocol_is_rolling(info.protocol);
    if (strcmp(info.protocol, "RAW")) {
        FILE *f = fopen(path, "r");
        if (f) {
            size_t n = fread(sig->sub, 1, sizeof(sig->sub) - 1, f);
            sig->sub[n] = 0;
            fclose(f);
        }
    }
    if (pulses && cap) {
        size_t n = flipper_subghz_file_pulses(path, pulses, cap);
        sig->pulses = (uint32_t)n;
        if (count) {
            *count = n;
        }
    }
    return true;
}

/* The CC1101 whenever the keyboard is here, else the LR2021 where one is
 * fitted (AETHER_SIM_LORA=lr2021 on V1, or the V2 target), else V1's SX1262
 * -- the same choice board_subghz.cpp makes. */
board_subghz_radio_t board_subghz_radio(void)
{
    if (kbd_here()) {
        return BOARD_SUBGHZ_RADIO_CC1101;
    }
    if (board_lora_spectrum_available()) {
        return BOARD_SUBGHZ_RADIO_LR2021;
    }
    if (board_lora_kind() == BOARD_LORA_SX1262) {
        return BOARD_SUBGHZ_RADIO_SX1262;
    }
    return BOARD_SUBGHZ_RADIO_NONE;
}
bool board_subghz_can_transmit(void)
{
    return board_subghz_radio() != BOARD_SUBGHZ_RADIO_NONE;
}

bool board_subghz_start(uint32_t frequency_hz, uint8_t preset)
{
    if (board_subghz_radio() == BOARD_SUBGHZ_RADIO_NONE) {
        return false;
    }
    /* On the LoRa chip it is Meshtastic's radio: the app shows it paused. */
    if (board_subghz_radio() != BOARD_SUBGHZ_RADIO_CC1101) {
        s_ls_from_mesh = svc_mesh_running();
    }
    s_sg_running = true;
    s_sg_freq = frequency_hz;
    s_sg_preset = preset;
    s_sg_ticks = 0;
    return true;
}

void board_subghz_stop(void)
{
    board_subghz_record_stop();
    s_sg_running = false;
}
bool board_subghz_running(void)
{
    return s_sg_running;
}
board_radio_state_t board_subghz_activity(uint32_t *e)
{
    if (e) {
        *e = 0;
    }
    return s_sg_running ? BOARD_RADIO_LISTENING : BOARD_RADIO_IDLE;
}
uint32_t board_subghz_frequency(void)
{
    return s_sg_freq;
}

float board_subghz_rssi(void)
{
    if (!s_sg_running) {
        return -127.0f;
    }
    /* A band that is never completely quiet, and never pegged: what an antenna
     * in a room actually reads. QUIET flattens the wander so the app's "nothing
     * heard" state is reachable; NOISY keeps the swing without handing over any
     * decoded signal, which is what a rolling-code remote looks like to us --
     * the needle jumps and no decoder ever fires. */
    if (getenv("AETHER_SUBGHZ_NOISY")) {
        /* A remote is being pressed and nothing decodes it: the needle slams
         * between the floor and a strong carrier from the first read. */
        return (s_sg_ticks & 1) ? -58.0f : -92.0f;
    }
    if (getenv("AETHER_SUBGHZ_QUIET")) {
        return -92.0f + (float)((s_sg_ticks * 3) % 4);
    }
    return -92.0f + (float)((s_sg_ticks * 7) % 30);
}

uint8_t board_subghz_signals(board_subghz_signal_t *out, uint8_t max)
{
    if (!out || max == 0 || !s_sg_running) {
        return 0;
    }

    /* Before the QUIET check, not after: the clock behind the RSSI wander is
     * this counter, and a quiet band still has a band. */
    s_sg_ticks++;
    if (getenv("AETHER_SUBGHZ_QUIET") || getenv("AETHER_SUBGHZ_NOISY")) {
        return 0;
    }
    if (s_sg_narrow && s_sg_freq != 433920000u) {
        return 0;
    }
    const char *only = getenv("AETHER_SUBGHZ_PROTOCOL");
    if (only) {
        for (size_t i = 0; i < sizeof(SG_SCRIPT) / sizeof(SG_SCRIPT[0]); i++) {
            if (strcmp(only, SG_SCRIPT[i].protocol)) {
                continue;
            }
            out[0] = SG_SCRIPT[i];
            out[0].frequency = s_sg_freq;
            out[0].preset = s_sg_preset;
            return 1;
        }
        return 0;
    }
    /* All three arrive within the first couple of seconds of listening. */
    const uint8_t have = s_sg_ticks > 2 ? 3 : (s_sg_ticks > 1 ? 2 : 1);
    const uint8_t n = have < max ? have : max;
    for (uint8_t i = 0; i < n; i++) {
        /* Newest first, the order the app reads them in. */
        out[i] = SG_SCRIPT[n - 1 - i];
        out[i].frequency = s_sg_freq;
        out[i].preset = s_sg_preset;
    }
    return n;
}

void board_subghz_clear(void)
{
    s_sg_ticks = 0;
}

size_t board_subghz_last_pulses(int32_t *buf, size_t cap)
{
    if (!buf || cap == 0) {
        return 0;
    }
    /* Independent timing fixture: Princeton 0x4C5A31, 400/1200 us,
     * three complete frames. Offline decoding still runs the real stack. */
    size_t n = 0;
    buf[n++] = -14400;
    for (int frame = 0; frame < 3; frame++) {
        for (int bit = 23; bit >= 0 && n + 1 < cap; bit--) {
            const bool one = (0x4C5A31u >> bit) & 1u;
            buf[n++] = one ? 1200 : 400;
            buf[n++] = one ? -400 : -1200;
        }
        if (n + 1 < cap) {
            buf[n++] = 400;
            buf[n++] = -14400;
        }
    }
    return n;
}

bool board_subghz_record_start(void)
{
    if (!s_sg_running) {
        return false;
    }
    s_sg_recording = true;
    s_sg_record_len = 0;
    s_sg_record_started = sp_now_ms();
    return true;
}

bool board_subghz_record_start_with_floor(float floor_dbm)
{
    (void)floor_dbm;
    return board_subghz_record_start();
}

void board_subghz_record_stop(void)
{
    board_subghz_record_len();
    s_sg_recording = false;
}

size_t board_subghz_record_len(void)
{
    /* Grows while recording, the way a real capture does. */
    if (s_sg_recording) {
        size_t n = (sp_now_ms() - s_sg_record_started) / 4u;
        s_sg_record_len = n < 151 ? n : 151;
    }
    return s_sg_record_len;
}

size_t board_subghz_record_take(int32_t *buf, size_t cap)
{
    size_t n = board_subghz_record_len();
    if (n > cap) {
        n = cap;
    }
    if (!buf || !n) {
        return 0;
    }
    if (getenv("AETHER_SUBGHZ_NOISY")) {
        for (size_t i = 0; i < n; i++) {
            buf[i] = i & 1 ? -211 : 137;
        }
        return n;
    }
    return board_subghz_last_pulses(buf, n);
}

/* Test observation of actual transmit calls, including duplicate callbacks. */
static unsigned s_sg_tx_count;
unsigned board_sim_subghz_tx_count(void)
{
    return s_sg_tx_count;
}

bool board_subghz_transmit(uint32_t frequency_hz, uint8_t preset, const int32_t *pulses, size_t count)
{
    (void)preset;
    /* Nothing is emitted on a Mac. Success exercises the direct-send UI;
     * the log and counter record the production callback's actual request. */
    s_sg_tx_count++;
    fprintf(stderr, "[sim] subghz TX %u runs at %lu Hz (nothing was emitted)\n", (unsigned)count,
        (unsigned long)frequency_hz);
    (void)pulses;
    return true;
}

/* --- 2.4 GHz scan (nRF24L01+) -------------------------------------------
 *
 * The band this synthesises is the one MEASURED off the device,
 * not an invention: a Wi-Fi channel 1 hump over ch 8-20 peaking near 65
 * per-mille, the three BLE advertising spikes at ch 2 / 26 / 80, and nothing at
 * all above ch 86 where the ISM band ends. Those are the numbers the colour
 * thresholds were calibrated against, so a simulator that drew a livelier band
 * would quietly validate a scale that does not work in the hand.
 *
 * The one addition is a microwave oven drifting across ch 45-65. There was none
 * in the room when the measurement was taken, and without something that MOVES
 * the waterfall has nothing to show.
 *
 * It drives the real rfscan_acc, so every number the app reads here arrives
 * through the same arithmetic as on hardware.
 *
 * AETHER_NRF_QUIET=1 gives the empty band, for the empty state.
 */
#include "rfscan_acc.h"

static bool s_nrf_running;
static board_nrf_cadence_t s_nrf_cadence = BOARD_NRF_BALANCED;
static uint16_t s_nrf_window = RFSCAN_WIN_DEFAULT;
static rfscan_acc_t s_nrf_acc;
static uint32_t s_nrf_last_pump_ms;
static uint32_t s_nrf_sweeps;
static uint32_t s_nrf_rng = 20260922u;

static uint32_t nrf_rnd(void)
{
    s_nrf_rng = s_nrf_rng * 1664525u + 1013904223u;
    return s_nrf_rng >> 8;
}

/* A flat-topped hump: Wi-Fi occupies 20 MHz and does not taper inside it. */
static int nrf_hump(int ch, int centre, int half, int peak)
{
    int d = ch - centre;
    if (d < 0) {
        d = -d;
    }
    if (d <= half) {
        return peak;
    }
    const int e = d - half;
    if (e > 6) {
        return 0;
    }
    return peak / (1 << e);
}

/* Occupancy in per-mille for this channel, on this sweep. */
static int nrf_permille(int ch, uint32_t sweep)
{
    if (getenv("AETHER_NRF_QUIET")) {
        return 0;
    }
    if (ch > 86) {
        return 0;          /* above the ISM band: measured at 0.00 % */
    }

    int p = 2;                                       /* the floor */
    p += nrf_hump(ch, 15, 6, 65);                    /* Wi-Fi 1, as measured */
    p += nrf_hump(ch, 37, 9, 10);                    /* Wi-Fi 6, quiet here  */
    p += nrf_hump(ch, 62, 9, 12);                    /* Wi-Fi 11, quieter    */
    if (ch == 2 || ch == 26 || ch == 80) {
        p += 30;    /* BLE advertising      */
    }

    /* The oven, sweeping 2445-2465 and back about every twelve seconds. */
    const int drift = (int)((sweep / 4) % 40);
    const int centre = 45 + (drift < 20 ? drift : 40 - drift);
    p += nrf_hump(ch, centre, 3, 55);

    return p;
}

/* This file does not include LVGL, so the clock is the monotonic one from
 * <time.h> rather than lv_tick_get(). */
static uint32_t nrf_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull);
}

/* Push however many sweeps the wall clock says should have happened. */
static void nrf_pump(void)
{
    if (!s_nrf_running) {
        return;
    }
    const uint32_t now = nrf_now_ms();
    if (s_nrf_last_pump_ms == 0) {
        s_nrf_last_pump_ms = now;
    }

    /* Rates the hardware gives, near enough for the simulator; the measured
     * ones are in docs/apps/ESPECTRO.md. */
    const uint32_t per_sec = s_nrf_cadence == BOARD_NRF_FAST        ? 30u
                             : s_nrf_cadence == BOARD_NRF_SENSITIVE ? 9u
                                                                    : 22u;
    const uint32_t due = ((now - s_nrf_last_pump_ms) * per_sec) / 1000u;
    if (due == 0) {
        return;
    }
    s_nrf_last_pump_ms = now;

    for (uint32_t i = 0; i < due && i < 64; i++) {
        uint8_t bits[RFSCAN_BYTES];
        memset(bits, 0, sizeof bits);
        for (int ch = 0; ch < RFSCAN_CHANNELS; ch++) {
            if ((int)(nrf_rnd() % 1000u) < nrf_permille(ch, s_nrf_sweeps)) {
                bits[ch >> 3] |= (uint8_t)(1u << (ch & 7));
            }
        }
        rfscan_acc_push(&s_nrf_acc, bits);
        s_nrf_sweeps++;
    }
}

bool board_nrf_available(void)
{
    return kbd_here();
}

bool board_nrf_start(board_nrf_cadence_t cadence)
{
    if (!board_nrf_available()) {
        return false;
    }
    rfscan_acc_init(&s_nrf_acc, s_nrf_window);
    s_nrf_cadence = cadence;
    s_nrf_last_pump_ms = 0;
    s_nrf_sweeps = 0;
    s_nrf_running = true;

    /* PRE-FILL, and it is not cheating. A --shot fires the instant the screen
     * exists, so without this every screenshot shows a window of two sweeps:
     * one hit reads as 1000 per-mille, every bar saturates, and the picture
     * being reviewed is of a state no user ever sees. Forty rows' worth is
     * about the history the device has after a few minutes on the bench. */
    for (int i = 0; i < RFSCAN_ROW_SWEEPS * 70; i++) {
        uint8_t bits[RFSCAN_BYTES];
        memset(bits, 0, sizeof bits);
        for (int ch = 0; ch < RFSCAN_CHANNELS; ch++) {
            if ((int)(nrf_rnd() % 1000u) < nrf_permille(ch, s_nrf_sweeps)) {
                bits[ch >> 3] |= (uint8_t)(1u << (ch & 7));
            }
        }
        rfscan_acc_push(&s_nrf_acc, bits);
        s_nrf_sweeps++;
    }
    return true;
}

void board_nrf_stop(void)
{
    s_nrf_running = false;
}
bool board_nrf_running(void)
{
    return s_nrf_running;
}
board_radio_state_t board_nrf_activity(uint32_t *e)
{
    if (e) {
        *e = 0;
    }
    return s_nrf_running ? BOARD_RADIO_LISTENING : BOARD_RADIO_IDLE;
}
void board_nrf_set_cadence(board_nrf_cadence_t c)
{
    s_nrf_cadence = c;
}
board_nrf_cadence_t board_nrf_cadence(void)
{
    return s_nrf_cadence;
}

void board_nrf_set_window(uint16_t sweeps)
{
    if (sweeps == s_nrf_window) {
        return;
    }
    s_nrf_window = sweeps;
    rfscan_acc_set_window(&s_nrf_acc, sweeps);
}
uint16_t board_nrf_window(void)
{
    return s_nrf_window;
}
void board_nrf_clear(void)
{
    rfscan_acc_clear(&s_nrf_acc);
}

bool board_nrf_read(board_nrf_snapshot_t *out)
{
    if (!out) {
        return false;
    }
    nrf_pump();
    memset(out, 0, sizeof(*out));
    out->running = s_nrf_running;
    /* The rates measured on hardware (docs/apps/ESPECTRO.md), so the number on the
     * simulator's screen is the number the device shows. */
    out->rate_x10 = !s_nrf_running                         ? 0
                    : s_nrf_cadence == BOARD_NRF_FAST      ? 295
                    : s_nrf_cadence == BOARD_NRF_SENSITIVE ? 89
                                                           : 221;
    for (uint8_t ch = 0; ch < RFSCAN_CHANNELS; ch++) {
        out->permille[ch] = rfscan_acc_permille(&s_nrf_acc, ch);
        if (rfscan_acc_last(&s_nrf_acc, ch)) {
            out->last[ch >> 3] |= (uint8_t)(1u << (ch & 7));
        }
    }
    out->peak_ch = rfscan_acc_peak(&s_nrf_acc);
    out->max_permille = rfscan_acc_permille(&s_nrf_acc, out->peak_ch);
    out->denom = rfscan_acc_denom(&s_nrf_acc);
    out->sweeps = s_nrf_acc.total;
    return true;
}

size_t board_nrf_read_rows(uint8_t *dst, size_t max)
{
    if (!dst || max == 0) {
        return 0;
    }
    nrf_pump();
    return rfscan_acc_rows(&s_nrf_acc, dst, max);
}

/* --- ADS-B: the LR2021's 1090 MHz receiver, replayed -----------------------
 *
 * No radio here, and nothing invented either: the receiver replays frames the
 * real one heard in Madrid (adsb_replay.inc), turned back into chips at the
 * offset the hardware delivers them, on a thread of its own as the board's
 * task is. Same LR2021 gate as Espectro: AETHER_SIM_LORA=lr2021 or V2. */
#include "adsb_replay.inc"

static pthread_t s_adsb_thread;
static atomic_bool s_adsb_on, s_adsb_stop;
static board_adsb_sink s_adsb_sink;
static void *s_adsb_ctx;
static atomic_uint s_adsb_detections;

static void *adsb_replay_thread(void *arg)
{
    (void)arg;
    const size_t n = sizeof ADSB_REPLAY / sizeof ADSB_REPLAY[0];
    while (!atomic_load(&s_adsb_stop)) {
        uint32_t t0 = 0;
        for (size_t i = 0; i < n && !atomic_load(&s_adsb_stop); i++) {
            const uint32_t wait = ADSB_REPLAY[i].t_ms - t0;
            t0 = ADSB_REPLAY[i].t_ms;
            for (uint32_t w = 0; w < wait && !atomic_load(&s_adsb_stop); w += 20) {
                usleep(20000);
            }
            uint8_t frame[14] = {0}, chips[30] = {0};
            const size_t len = strlen(ADSB_REPLAY[i].hex) / 2;
            for (size_t k = 0; k < len && k < sizeof frame; k++) {
                unsigned v;
                sscanf(ADSB_REPLAY[i].hex + 2 * k, "%2x", &v);
                frame[k] = (uint8_t)v;
            }
            for (size_t b = 0; b < len * 8; b++) {
                const int bit = (frame[b >> 3] >> (7 - (b & 7))) & 1;
                const size_t c = 13 + 2 * b + (bit ? 0 : 1);
                chips[c >> 3] |= (uint8_t)(0x80u >> (c & 7));
            }
            if (!board_lora_adsb_listening()) {
                continue;    /* an app has the radio */
            }
            atomic_fetch_add(&s_adsb_detections, 1);
            if (s_adsb_sink) {
                s_adsb_sink(s_adsb_ctx, chips, sizeof chips, ADSB_REPLAY[i].rssi_x2);
            }
        }
    }
    return NULL;
}

/* The LR2021 and V1's SX1262 both hear ADS-B (board.h); the replay is the
 * same words for either, as chips at offset 13. */
bool board_lora_adsb_available(void)
{
    return board_lora_spectrum_available() || board_lora_kind() == BOARD_LORA_SX1262;
}

bool board_lora_adsb_start(board_adsb_sink sink, void *ctx)
{
    if (atomic_load(&s_adsb_on)) {
        return true;
    }
    if (!sink || !board_lora_adsb_available()) {
        return false;
    }
    s_adsb_sink = sink;
    s_adsb_ctx = ctx;
    atomic_store(&s_adsb_detections, 0);
    atomic_store(&s_adsb_stop, false);
    if (pthread_create(&s_adsb_thread, NULL, adsb_replay_thread, NULL) != 0) {
        return false;
    }
    atomic_store(&s_adsb_on, true);
    printf(
        "I sim: ADS-B receiver on (replaying %zu real frames)\n", sizeof ADSB_REPLAY / sizeof ADSB_REPLAY[0]);
    return true;
}

void board_lora_adsb_stop(void)
{
    if (!atomic_load(&s_adsb_on)) {
        return;
    }
    atomic_store(&s_adsb_stop, true);
    pthread_join(s_adsb_thread, NULL);
    atomic_store(&s_adsb_on, false);
    s_adsb_sink = NULL;
}

bool board_lora_adsb_running(void)
{
    return atomic_load(&s_adsb_on);
}
bool board_lora_adsb_listening(void)
{
    return atomic_load(&s_adsb_on) && !atomic_load(&s_lora_reserved) &&
           !atomic_load(&s_lora_session_reserved) && !(s_sp_on && s_sp_lora);
}
uint32_t board_lora_adsb_detections(void)
{
    return atomic_load(&s_adsb_detections);
}

/* --- FLARM, ADS-L and FANET: the LR2021's 868 MHz receiver ----------------
 *
 * Nothing heard on air has been recorded yet, so by default this receiver
 * hears nothing, which is the truth. AETHER_SIM_AIR868=demo makes it send
 * packets CONSTRUCTED the way test/host/test_air868.c builds its vectors --
 * an ADS-L glider circling, a FLARM with its position encrypted, and two
 * FANET targets (paraglider and hang glider). */
#include "air868.h"

static pthread_t s_air_thread;
static atomic_bool s_air_on, s_air_stop;
static board_air868_mode_t s_air_mode;
static board_air868_sink s_air_sink;
static void *s_air_ctx;
static atomic_uint s_air_detections;

static void air_man_encode(const uint8_t *in, int n, uint8_t *chips)
{
    for (int i = 0; i < n; i++) {
        uint16_t w = 0;
        for (int k = 7; k >= 0; k--) {
            w = (uint16_t)(w << 2 | (((in[i] >> k) & 1) ? 1u : 2u));
        }
        chips[2 * i] = (uint8_t)(w >> 8);
        chips[2 * i + 1] = (uint8_t)w;
    }
}

static void air_le24(uint8_t *p, int32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
}

static void air_send_adsl(double lat, double lon, int alt_m)
{
    uint8_t d[20] = {0};
    d[0] = 0x02;
    const uint32_t addrw = (0x3D5A1Cu << 6) | 6u;
    for (int i = 0; i < 4; i++) {
        d[1 + i] = (uint8_t)(addrw >> (8 * i));
    }
    d[6] = 4;                         /* ADS-L glider, G.1.3 */
    const double conv = 90.0007295677 / 1073741824.0;
    air_le24(d + 7, (int32_t)((lrint(lat / conv) + 0x40) >> 7));
    air_le24(d + 10, (int32_t)((lrint(lon / conv) + 0x80) >> 8));
    const int altw = alt_m + 320;
    d[14] = (uint8_t)altw;
    d[15] = (uint8_t)(altw >> 8);
    uint32_t w[5];
    memcpy(w, d, 20);
    static const uint32_t key0[4] = {0, 0, 0, 0};
    air_xxtea_encrypt(w, 5, key0, 6);
    uint8_t pkt[27] = {0x72, 0x4B, 0x18, 0x00};
    memcpy(pkt + 4, w, 20);
    /* The division shifts each byte in at the top, so the remainder of the 21
     * data bytes IS the parity; appended, the whole block divides to 0. */
    const uint32_t c = air_crc24_syndrome(pkt + 3, 21);
    pkt[24] = (uint8_t)(c >> 16);
    pkt[25] = (uint8_t)(c >> 8);
    pkt[26] = (uint8_t)c;
    uint8_t chips[BOARD_AIR868_FSK_CHIPS];
    memset(chips, 0x5A, sizeof chips);
    air_man_encode(pkt, 27, chips);
    atomic_fetch_add(&s_air_detections, 1);
    if (s_air_sink) {
        s_air_sink(s_air_ctx, BOARD_AIR868_FSK, chips, sizeof chips, -2 * 84, 0);
    }
}

static void air_send_flarm(void)
{
    uint8_t pkt[29] = {0x31, 0xFA, 0xB6, 0x21, 0x8F, 0xDD, 0x26};
    for (int i = 7; i < 27; i++) {
        pkt[i] = (uint8_t)(i * 37);
    }
    const uint16_t c = air_crc16_ccitt(0xFFFF, pkt, 27);
    pkt[27] = (uint8_t)(c >> 8);
    pkt[28] = (uint8_t)c;
    uint8_t chips[BOARD_AIR868_FSK_CHIPS];
    air_man_encode(pkt, 29, chips);
    atomic_fetch_add(&s_air_detections, 1);
    if (s_air_sink) {
        s_air_sink(s_air_ctx, BOARD_AIR868_FSK, chips, sizeof chips, -2 * 97, 0);
    }
}

static void air_send_fanet(uint16_t addr, uint8_t type, double lat, double lon, int alt_m)
{
    uint8_t p[12] = {0x01, 0x08, (uint8_t)addr, (uint8_t)(addr >> 8)};
    air_le24(p + 4, (int32_t)lrint(lat * 93206.0));
    air_le24(p + 7, (int32_t)lrint(lon * 46603.0));
    p[10] = (uint8_t)alt_m;
    p[11] = (uint8_t)((type << 4) | ((alt_m >> 8) & 7));
    atomic_fetch_add(&s_air_detections, 1);
    if (s_air_sink) {
        s_air_sink(s_air_ctx, BOARD_AIR868_LORA, p, sizeof p, -2 * 91, 26);
    }
}

static void *air_demo_thread(void *arg)
{
    (void)arg;
    const bool demo = getenv("AETHER_SIM_AIR868") && !strcmp(getenv("AETHER_SIM_AIR868"), "demo");
    for (unsigned t = 0; !atomic_load(&s_air_stop); t++) {
        usleep(500000);
        if (!demo || !board_lora_air868_listening()) {
            continue;
        }
        /* Around the simulated fix (40.4187, -3.6928), a few km out. */
        const double a = t * 0.004;   /* ~95 km/h on the ADS-L circle */
        if (s_air_mode == BOARD_AIR868_FSK) {
            if (t % 2 == 0) {
                air_send_adsl(40.4187 + 0.03 * cos(a), -3.6928 + 0.04 * sin(a), 1150);
            }
            if (t % 3 == 0) {
                air_send_flarm();
            }
        } else if (t % 4 == 0) {
            air_send_fanet(0x1234, 1, 40.4085 + 0.002 * sin(a), -3.7115 + 0.002 * cos(a), 980);
            air_send_fanet(0x1235, 2, 40.4120 + 0.003 * sin(a), -3.6860 + 0.003 * cos(a), 1060);
        }
    }
    return NULL;
}

bool board_lora_air868_available(void)
{
    return board_lora_spectrum_available();
}

bool board_lora_air868_start(board_air868_mode_t mode, board_air868_sink sink, void *ctx)
{
    if (atomic_load(&s_air_on)) {
        return s_air_mode == mode;
    }
    if (!sink || !board_lora_air868_available()) {
        return false;
    }
    s_air_mode = mode;
    s_air_sink = sink;
    s_air_ctx = ctx;
    atomic_store(&s_air_detections, 0);
    atomic_store(&s_air_stop, false);
    if (pthread_create(&s_air_thread, NULL, air_demo_thread, NULL) != 0) {
        return false;
    }
    atomic_store(&s_air_on, true);
    printf("I sim: 868 MHz receiver on (%s)\n", mode == BOARD_AIR868_FSK ? "FLARM + ADS-L" : "FANET");
    return true;
}

void board_lora_air868_stop(void)
{
    if (!atomic_load(&s_air_on)) {
        return;
    }
    atomic_store(&s_air_stop, true);
    pthread_join(s_air_thread, NULL);
    atomic_store(&s_air_on, false);
    s_air_sink = NULL;
}

bool board_lora_air868_running(void)
{
    return atomic_load(&s_air_on);
}
bool board_lora_air868_listening(void)
{
    return atomic_load(&s_air_on) && !atomic_load(&s_lora_reserved) &&
           !atomic_load(&s_lora_session_reserved) && !(s_sp_on && s_sp_lora);
}
uint32_t board_lora_air868_detections(void)
{
    return atomic_load(&s_air_detections);
}
