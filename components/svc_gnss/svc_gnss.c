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
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "os_time.h"

static const char *TAG = "svc_gnss";

#define READ_CHUNK 512
#define IDLE_MS    500
#define SYNC_MAX_S 120           /* give up the boot sync after this */

static gnss_parser_t *s_parser;
static SemaphoreHandle_t s_lock;
static TaskHandle_t s_task;

static bool s_enabled = true;         /* user toggle, persisted */
static int s_holds;                  /* apps currently needing a fix */
static int64_t s_linger_until_us;
static bool s_sync_pending;
static bool s_synced;
static int64_t s_sync_deadline_us;
static bool s_powered;
static int64_t s_last_fix_us;
/* THE MODULE'S OWN CONFIGURATION IS THE ONE WE USE.
 *
 * The L76K datasheet gives its defaults as GPS + BeiDou at 1 Hz, and
 * characterises no other rate and only two other constellation sets. LILYGO's
 * application never sends either command. Neither do we now: there is nothing
 * to store, nothing to re-send after a restart, and no way for a stale
 * preference to leave the receiver in a mode nobody chose.
 *
 * board_gps_set_constellations() and board_gps_set_rate_hz() went with the
 * settings that drove them. The driver still has SetGnssConstellation() and the
 * PCAS commands if a reason to send one ever turns up -- but it should come
 * with a measurement, because the last one cost several days. */
static int s_restart_req = -1;

static void lock(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}
static void unlock(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

/* --- preference --- */

static void save_pref(void)
{
    nvs_handle_t h;
    if (nvs_open("gnss", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "en", s_enabled ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void load_pref(void)
{
    nvs_handle_t h;
    if (nvs_open("gnss", NVS_READONLY, &h) == ESP_OK) {
        int32_t v = 1;
        if (nvs_get_i32(h, "en", &v) == ESP_OK) {
            s_enabled = (v != 0);
        }
        nvs_close(h);
    }
}

bool svc_gnss_enabled(void)
{
    return s_enabled;
}

void svc_gnss_set_enabled(bool on)
{
    if (s_enabled == on) {
        return;
    }
    s_enabled = on;
    save_pref();
    if (!on) {                    /* power down immediately; callers keep their holds */
        s_linger_until_us = 0;
        s_sync_pending = false;
        lock();
        s_last_fix_us = 0;
        unlock();
    }
}

/* --- holds --- */

#ifdef AETHER_SIM
int svc_gnss_sim_holds(void)
{
    return s_holds;
}
#endif

void svc_gnss_acquire(void)
{
    s_holds++;
    s_linger_until_us = 0;
}

void svc_gnss_release(void)
{
    if (s_holds > 0) {
        s_holds--;
    }
    if (s_holds == 0) {
        /* Keep it warm briefly: closing and reopening an app should not pay
         * for a fresh acquisition. */
        s_linger_until_us = esp_timer_get_time() + (int64_t)GNSS_LINGER_S * 1000000;
    }
}

void svc_gnss_request_time_sync(void)
{
    if (s_synced || !s_enabled) {
        return;
    }
    s_sync_pending = true;
    s_sync_deadline_us = esp_timer_get_time() + (int64_t)SYNC_MAX_S * 1000000;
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

    /* Handled by the task, so the restart lands with the receiver powered. */
    s_restart_req = mode;
    svc_gnss_acquire();          /* make sure it is on to receive the command */
    svc_gnss_release();          /* ...and let the linger cover the re-acquire */
}

/* --- policy --- */

static bool should_power(void)
{
    if (!s_enabled) {
        return false;
    }
    if (s_holds > 0) {
        return true;
    }
    if (s_sync_pending && esp_timer_get_time() < s_sync_deadline_us) {
        return true;
    }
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
    if (s_synced) {
        return;
    }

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
    if (st.year < 2024) {
        return;                   /* no usable date yet */
    }

    /* The fix is UTC. newlib has no timegm, and mktime would fold in whatever
     * timezone is loaded, so the conversion is done arithmetically. */
    int64_t utc = gnss_utc_to_epoch(&st);
    if (utc <= 0) {
        return;
    }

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
            /* Started, and nothing else. The module comes up in the
             * configuration its own datasheet describes -- GPS + BeiDou at
             * 1 Hz -- and that is the one we use. Nothing is sent, so nothing
             * restarts the positioning engine and nothing has to be re-sent
             * after a restart. */
            s_powered = board_gps_start();
        } else if (!want && s_powered) {
            board_gps_stop();
            s_powered = false;
            lock();
            s_last_fix_us = 0;
            unlock();
        }

        if (!s_powered) {
            vTaskDelay(pdMS_TO_TICKS(IDLE_MS));
            continue;
        }

        if (s_restart_req >= 0) {
            /* Worth a line: a restart is a deliberate act with a visible
             * consequence, and "did it actually go out" was the first
             * question every time one did not seem to work. */
            ESP_LOGI(TAG, "GNSS restart, mode %d", s_restart_req);
            board_gps_restart_t mode;
            if (s_restart_req == 3) {
                mode = BOARD_GPS_FACTORY;
            } else if (s_restart_req == 2) {
                mode = BOARD_GPS_COLD;
            } else if (s_restart_req == 1) {
                mode = BOARD_GPS_WARM;
            } else {
                mode = BOARD_GPS_HOT;
            }
            board_gps_restart(mode);
            s_restart_req = -1;
        }

        size_t n = board_gps_read(buf, sizeof(buf));
        if (n > 0) {
            lock();
            const uint32_t before = gnss_parser_rmc_cycle(s_parser);
            gnss_parser_feed(s_parser, buf, n);
            gnss_state_t fix;
            gnss_parser_state(s_parser, &fix);
            if (gnss_parser_rmc_cycle(s_parser) != before && fix.valid && fix.fix != GNSS_FIX_NONE) {
                s_last_fix_us = esp_timer_get_time();
            }
            unlock();
            try_time_sync();
        } else {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

void svc_gnss_start(void)
{
    if (s_task) {
        return;
    }
    if (!board_gps_available()) {
        return;
    }

    load_pref();
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_parser) {
        s_parser = gnss_parser_create();
    }
    if (!s_parser) {
        return;
    }

    /* 6 KB, not the 4 KB that carried the L76K: on the AIR this task also runs
     * the nRF9151's AT driver (a 256-byte read buffer per command) and its
     * printf-based logging on every failure, and that path has never run on a
     * board to measure its high-water mark. */
    xTaskCreatePinnedToCore(gnss_task, "gnss", 6144, NULL, 3, &s_task, 1);
}

void svc_gnss_stop(void)
{
    s_holds = 0;
    s_linger_until_us = 0;
    s_sync_pending = false;
}

bool svc_gnss_running(void)
{
    return s_powered;
}

void svc_gnss_state(gnss_state_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (!s_parser) {
        return;
    }
    lock();
    gnss_parser_state(s_parser, out);
    unlock();
}

bool svc_gnss_recent_fix(uint32_t max_age_ms)
{
    if (!s_enabled || !s_powered) {
        return false;
    }
    lock();
    const int64_t at = s_last_fix_us;
    unlock();
    return at > 0 && esp_timer_get_time() - at <= (int64_t)max_age_ms * 1000;
}

int svc_gnss_sats(gnss_sat_t *out, int max)
{
    if (!out || max <= 0 || !s_parser) {
        return 0;
    }
    lock();
    int n = gnss_parser_sats(s_parser, out, max);
    unlock();
    return n;
}
