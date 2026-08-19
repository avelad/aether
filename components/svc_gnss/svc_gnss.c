/*
 * svc_gnss — owns the receiver and its power policy.
 *
 * A single supervisor task runs for the life of the OS. It powers the module
 * up only while something wants it (a user toggle gates everything; apps take
 * holds; a boot clock-sync may ask briefly) and idles cheaply otherwise. On the
 * last release the module lingers for GNSS_LINGER_S so re-opening an app is a
 * warm start rather than a cold re-acquire.
 */
#include "svc_gnss.h"

#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "board.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "os_time.h"

#define READ_CHUNK  512
#define IDLE_MS     500
#define SYNC_MAX_S  120           /* give up the boot sync after this */

static gnss_parser_t     *s_parser;
static SemaphoreHandle_t  s_lock;
static TaskHandle_t       s_task;

static bool     s_enabled = true;         /* user toggle, persisted */
static int      s_holds;                  /* apps currently needing a fix */
/* True until the receiver has been told our constellation and rate at least
 * once, and again whenever either preference changes. See the gnss task. */
static bool     s_cfg_dirty = true;
static int64_t  s_linger_until_us;
static bool     s_sync_pending;
static bool     s_synced;
static int64_t  s_sync_deadline_us;
static bool     s_powered;
/* GPS + BEIDOU, BECAUSE THAT IS WHAT THE MODULE IS.
 *
 * The L76K datasheet (table 1) gives its default constellation configuration
 * as GPS + BeiDou, and characterises exactly three combinations -- GPS,
 * GPS + BeiDou, GPS + GLONASS. There is no column anywhere for all three at
 * once: not in the current table, not in the sensitivity figures. We were
 * asking for a mode the module is not specified to do, and the symptoms
 * matched -- constellations arriving and leaving every few seconds and never a
 * fix, with three bands 45 MHz apart (BeiDou 1561, GPS 1575, GLONASS 1598-1606)
 * behind one SAW filter.
 *
 * LILYGO's own application never sends PCAS04 at all; it takes the module as it
 * comes. So do we now, for the default. */
static int      s_cons = BOARD_GNSS_GPS_BEIDOU;
static int      s_rate = 1;              /* Hz */
static int      s_restart_req = -1;

static void lock(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }

/* --- preference --- */

static void save_pref(void)
{
    nvs_handle_t h;
    if (nvs_open("gnss", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "en", s_enabled ? 1 : 0);
        nvs_set_i32(h, "cons", s_cons);
        nvs_set_i32(h, "rate", s_rate);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void load_pref(void)
{
    nvs_handle_t h;
    if (nvs_open("gnss", NVS_READONLY, &h) == ESP_OK) {
        int32_t v = 1;
        if (nvs_get_i32(h, "en", &v) == ESP_OK) s_enabled = (v != 0);
        /* <= 3 rejected the four sets that do not include GPS, so choosing
         * GLONASS, BeiDou or BeiDou+GLONASS in Settings never survived a
         * reboot. The enum has seven members; the bound is the enum. */
        if (nvs_get_i32(h, "cons", &v) == ESP_OK && v >= 0 && v < BOARD_GNSS_SET_COUNT)
            s_cons = v;
        if (nvs_get_i32(h, "rate", &v) == ESP_OK && (v == 1 || v == 2 || v == 5)) s_rate = v;
        nvs_close(h);
    }
}

bool svc_gnss_enabled(void) { return s_enabled; }

void svc_gnss_set_enabled(bool on)
{
    if (s_enabled == on) return;
    s_enabled = on;
    save_pref();
    if (!on) {                    /* drop everything immediately */
        s_holds = 0;
        s_linger_until_us = 0;
        s_sync_pending = false;
    }
}

/* --- holds --- */

void svc_gnss_acquire(void)
{
    s_holds++;
    s_linger_until_us = 0;
}

void svc_gnss_release(void)
{
    if (s_holds > 0) s_holds--;
    if (s_holds == 0) {
        /* Keep it warm briefly: closing and reopening an app should not pay
         * for a fresh acquisition. */
        s_linger_until_us = esp_timer_get_time() + (int64_t)GNSS_LINGER_S * 1000000;
    }
}

void svc_gnss_request_time_sync(void)
{
    if (s_synced || !s_enabled) return;
    s_sync_pending = true;
    s_sync_deadline_us = esp_timer_get_time() + (int64_t)SYNC_MAX_S * 1000000;
}

bool svc_gnss_time_synced(void) { return s_synced; }

int  svc_gnss_constellations(void) { return s_cons; }
int  svc_gnss_rate_hz(void) { return s_rate; }

void svc_gnss_set_constellations(int set)
{
    if (set < 0 || set >= BOARD_GNSS_SET_COUNT || set == s_cons) return;
    s_cons = set;
    save_pref();
    /* Apply it now if the receiver is listening; otherwise leave it owed, and
     * the next power-up sends it. Either way it is sent exactly once. */
    if (s_powered) board_gps_set_constellations((board_gnss_set_t)s_cons);
    else           s_cfg_dirty = true;
}

void svc_gnss_set_rate_hz(int hz)
{
    if (hz != 1 && hz != 2 && hz != 5) return;
    if (hz == s_rate) return;
    s_rate = hz;
    save_pref();
    if (s_powered) board_gps_set_rate_hz(s_rate);
    else           s_cfg_dirty = true;
}

void svc_gnss_restart(int mode)
{
    /* A RESTART THROWS THE CONFIGURATION AWAY, so it has to be owed again.
     *
     * Sending PCAS04 only when the preference changes is right across sleep --
     * the module keeps what it was told. It is wrong across a restart: a cold
     * one wipes the receiver back to its factory defaults, and this module's
     * default constellation set does not include everything. The symptom was
     * NAVSTAR disappearing after a cold restart from Settings and never coming
     * back, on a device configured for GPS + GLONASS + BeiDou.
     *
     * That was a regression from the change that stopped the restart loop, and
     * this is the half of it that was missing. */
    s_cfg_dirty = true;

    /* Handled by the task, so the restart lands with the receiver powered. */
    s_restart_req = mode;
    svc_gnss_acquire();          /* make sure it is on to receive the command */
    svc_gnss_release();          /* ...and let the linger cover the re-acquire */
}

/* --- policy --- */

static bool should_power(void)
{
    if (!s_enabled) return false;
    if (s_holds > 0) return true;
    if (s_sync_pending && esp_timer_get_time() < s_sync_deadline_us) return true;
    return esp_timer_get_time() < s_linger_until_us;
}

/* Set the system clock from a GNSS fix (UTC). os_time's timezone handling
 * turns that into local time everywhere else. */
static void try_time_sync(void)
{
    /* POWERING THE RECEIVER FOR A SYNC IS TIME-LIMITED; TAKING THE TIME IS NOT.
     *
     * s_sync_pending exists to hold the receiver on at boot, and it expires so
     * a cold start cannot keep it powered forever -- that is a power decision
     * and it stays. But gating the *clock* on it meant that once the window
     * closed, a receiver running because GPS Info was open would show a
     * perfectly good UTC beside a system clock nobody would ever correct.
     *
     * Once per boot is enough, and it costs nothing: the receiver is already
     * on, or there is no state to read. */
    if (s_synced) return;

    gnss_state_t st;
    lock();
    gnss_parser_state(s_parser, &st);
    unlock();

    /* TIME DOES NOT NEED A POSITION FIX, and requiring one is why the clock
     * never moved: this waited on st.valid, which is the RMC's *position*
     * status. A receiver decodes UTC out of the navigation message from a
     * single satellite, long before it has the three or four it needs to solve
     * for a position -- so indoors, or in the first minute outdoors, the app
     * showed a perfectly good UTC time beside a system clock that stayed wrong.
     *
     * The parser already stores the date and time regardless of fix (do_rmc
     * keeps those two blocks outside the validity check), so the only thing
     * standing in the way was this condition. The year bound stays: it rejects
     * the epoch a cold receiver reports before it has decoded anything. */
    if (st.year < 2024) return;                   /* no usable date yet */

    /* The fix is UTC. newlib has no timegm, and mktime would fold in whatever
     * timezone is loaded, so the conversion is done arithmetically. */
    int64_t utc = gnss_utc_to_epoch(&st);
    if (utc <= 0) return;

    os_time_set_utc(utc);      /* sets the clock and writes the RTC */
    s_synced = true;
    s_sync_pending = false;
}

static void gnss_task(void *arg)
{
    (void)arg;
    char buf[READ_CHUNK];

    for (;;) {
        bool want = should_power();

        if (want && !s_powered) {
            s_powered = board_gps_start();
            /* PUSHING THE CONFIGURATION RESTARTS THE RECEIVER, so only push it
             * when it is actually different.
             *
             * The constellation command is PCAS04, and on this receiver family
             * that restarts the positioning engine. Re-applying it on every
             * power-up meant every single session began with a cold acquire:
             * the ephemeris the last one collected was thrown away before the
             * first sentence. Eight satellites in view and never a fix, beside
             * another device that simply left its receiver alone.
             *
             * board_gps_stop() sleeps the module rather than cutting its power,
             * so what we sent last time is still in force. */
            if (s_powered && s_cfg_dirty) {
                /* Only if it differs from what the module already is. Sending
                 * PCAS04 restarts the positioning engine, and sending it to ask
                 * for the setting it already has is a restart bought for
                 * nothing -- which is how every session used to begin. */
                if (s_cons != BOARD_GNSS_GPS_BEIDOU) {
                    board_gps_set_constellations((board_gnss_set_t)s_cons);
                }
                board_gps_set_rate_hz(s_rate);
                s_cfg_dirty = false;
            }
        } else if (!want && s_powered) {
            board_gps_stop();
            s_powered = false;
        }

        if (!s_powered) { vTaskDelay(pdMS_TO_TICKS(IDLE_MS)); continue; }

        if (s_restart_req >= 0) {
            board_gps_restart(s_restart_req == 2 ? BOARD_GPS_COLD
                            : s_restart_req == 1 ? BOARD_GPS_WARM
                                                 : BOARD_GPS_HOT);
            s_restart_req = -1;
            /* The receiver needs a moment to come back before it will accept
             * anything, and then it needs to be told what it just forgot. */
            vTaskDelay(pdMS_TO_TICKS(500));
            if (s_cons != BOARD_GNSS_GPS_BEIDOU) {
                board_gps_set_constellations((board_gnss_set_t)s_cons);
            }
            board_gps_set_rate_hz(s_rate);
            s_cfg_dirty = false;
        }

        size_t n = board_gps_read(buf, sizeof(buf));
        if (n > 0) {
            lock();
            gnss_parser_feed(s_parser, buf, n);
            unlock();
            try_time_sync();
        } else {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

void svc_gnss_start(void)
{
    if (s_task) return;
    if (!board_gps_available()) return;

    load_pref();
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_parser) s_parser = gnss_parser_create();
    if (!s_parser) return;

    xTaskCreate(gnss_task, "gnss", 4096, NULL, 3, &s_task);
}

void svc_gnss_stop(void)
{
    s_holds = 0;
    s_linger_until_us = 0;
    s_sync_pending = false;
}

bool svc_gnss_running(void) { return s_powered; }

void svc_gnss_state(gnss_state_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s_parser) return;
    lock();
    gnss_parser_state(s_parser, out);
    unlock();
}

int svc_gnss_sats(gnss_sat_t *out, int max)
{
    if (!out || max <= 0 || !s_parser) return 0;
    lock();
    int n = gnss_parser_sats(s_parser, out, max);
    unlock();
    return n;
}
