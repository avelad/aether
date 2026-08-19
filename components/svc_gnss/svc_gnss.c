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

#include <stdio.h>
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
#include "os_storage.h"
#include "os_time.h"

static const char *TAG = "svc_gnss";

#define READ_CHUNK  512
#define IDLE_MS     500
#define SYNC_MAX_S  120           /* give up the boot sync after this */

static gnss_parser_t     *s_parser;
static SemaphoreHandle_t  s_lock;
static TaskHandle_t       s_task;

static bool     s_enabled = true;         /* user toggle, persisted */
static int      s_holds;                  /* apps currently needing a fix */
static int64_t  s_linger_until_us;
static bool     s_sync_pending;
static bool     s_synced;
static int64_t  s_sync_deadline_us;
static bool     s_powered;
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
static int      s_restart_req = -1;

/* Recording, all of it owned by the GNSS task except s_log_want. */
static volatile bool  s_log_want;
static volatile svc_gnss_log_state_t s_log_state;
static FILE   *s_log;
static char    s_log_name[32];
static size_t  s_log_bytes;
static int64_t s_log_flush_us;

static void lock(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }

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
        if (nvs_get_i32(h, "en", &v) == ESP_OK) s_enabled = (v != 0);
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
        s_log_want = false;       /* the task closes the file on its next pass */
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

/* --- recording ------------------------------------------------------------
 *
 * Everything below runs on the GNSS task except svc_gnss_set_logging(), which
 * only sets a flag. That is deliberate: the FILE is touched by exactly one
 * task, so it needs no lock, and an SD write can never land on the UI task.
 * The last time file work was done from a UI callback the screen froze, and
 * the fix was to move the work, not to add a mutex. */

#define LOG_MAX_BYTES  (16u * 1024u * 1024u)   /* ~8 h at 1 Hz with a full sky */
#define LOG_FLUSH_MS   2000

void svc_gnss_set_logging(bool on)
{
    if (!on) { s_log_want = false; return; }

    /* Fail the two hopeless cases here, where the switch can answer at once.
     * Everything else is the task's to discover. */
    if (!s_task || !board_sd_mounted()) {
        s_log_want = false;
        s_log_state = SVC_GNSS_LOG_ERROR;
        return;
    }
    s_log_want = true;
    s_log_state = SVC_GNSS_LOG_STARTING;
}

svc_gnss_log_state_t svc_gnss_log_state(void) { return s_log_state; }

bool svc_gnss_logging(void)
{
    return s_log_state == SVC_GNSS_LOG_ON || s_log_state == SVC_GNSS_LOG_STARTING;
}

const char *svc_gnss_log_name(void) { return s_log ? s_log_name : ""; }
size_t      svc_gnss_log_bytes(void) { return s_log_bytes; }

static void log_open(void)
{
    if (!os_storage_ensure(OS_SD_GNSS)) {
        ESP_LOGW(TAG, "NMEA log: no card");
        s_log_want = false;
        s_log_state = SVC_GNSS_LOG_ERROR;
        return;
    }

    /* Named for when it was recorded, so a card with a week of walks on it
     * sorts itself. Before the clock is set there is no such thing as when,
     * and inventing a plausible-looking date would be worse than admitting
     * it -- those are the logs taken during a cold start, which are exactly
     * the ones worth telling apart. */
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year + 1900 >= 2024) {
        /* strftime rather than snprintf: the fields are ints, so the compiler
         * has to assume "%04d" can print eleven characters and rejects the
         * buffer. strftime carries its own bounds. */
        strftime(s_log_name, sizeof(s_log_name), "%Y%m%d-%H%M%S.nmea", &tm);
    } else {
        snprintf(s_log_name, sizeof(s_log_name), "noclock-%u.nmea",
                 (unsigned)(esp_timer_get_time() / 1000000));
    }

    char path[96];
    snprintf(path, sizeof(path), OS_SD_GNSS "/%s", s_log_name);
    s_log = fopen(path, "w");
    if (!s_log) {
        ESP_LOGW(TAG, "NMEA log: cannot open %s", path);
        s_log_name[0] = '\0';
        s_log_want = false;
        s_log_state = SVC_GNSS_LOG_ERROR;
        return;
    }

    /* A stamp, because a log arrives without the session that produced it and
     * "which build was this?" is the first thing anybody asks of it. NMEA
     * readers skip lines that do not begin with '$'. */
    s_log_bytes = (size_t)fprintf(s_log,
        "# aether GNSS capture\n"
        "# started %04d-%02d-%02d %02d:%02d:%02d local (clock %s)\n"
        "# uptime %u s\n",
        tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
        tm.tm_hour, tm.tm_min, tm.tm_sec,
        s_synced ? "GNSS-synced" : "unsynced",
        (unsigned)(esp_timer_get_time() / 1000000));

    s_log_flush_us = esp_timer_get_time() + (int64_t)LOG_FLUSH_MS * 1000;
    s_log_state = SVC_GNSS_LOG_ON;
    ESP_LOGI(TAG, "NMEA log: recording to %s", path);
}

static void log_close(svc_gnss_log_state_t end_state)
{
    if (s_log) {
        fclose(s_log);
        ESP_LOGI(TAG, "NMEA log: closed %s, %u bytes",
                 s_log_name, (unsigned)s_log_bytes);
    }
    s_log = NULL;
    s_log_name[0] = '\0';
    s_log_bytes = 0;
    s_log_want = false;
    s_log_state = end_state;
}

/* Called with whatever the last read produced, before the parser sees it. */
static void log_write(const char *buf, size_t n)
{
    if (!s_log || n == 0) return;

    if (fwrite(buf, 1, n, s_log) != n) {
        ESP_LOGW(TAG, "NMEA log: write failed — card gone?");
        log_close(SVC_GNSS_LOG_ERROR);
        return;
    }
    s_log_bytes += n;

    /* Flushed on a clock rather than every write, so that pulling the power --
     * which is how these sessions actually end -- costs a couple of seconds of
     * sky and not the whole walk. */
    int64_t now = esp_timer_get_time();
    if (now >= s_log_flush_us) {
        fflush(s_log);
        s_log_flush_us = now + (int64_t)LOG_FLUSH_MS * 1000;
    }

    if (s_log_bytes >= LOG_MAX_BYTES) {
        ESP_LOGI(TAG, "NMEA log: reached the cap");
        log_close(SVC_GNSS_LOG_FULL);
    }
}

/* --- policy --- */

static bool should_power(void)
{
    if (!s_enabled) return false;
    /* A recording that stopped when the screen did would miss the only
     * situation anybody wants a recording of. It outranks the linger and the
     * holds; the user switch above still turns everything off. */
    if (s_log_want) return true;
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
            /* Started, and nothing else. The module comes up in the
             * configuration its own datasheet describes -- GPS + BeiDou at
             * 1 Hz -- and that is the one we use. Nothing is sent, so nothing
             * restarts the positioning engine and nothing has to be re-sent
             * after a restart. */
            s_powered = board_gps_start();
        } else if (!want && s_powered) {
            board_gps_stop();
            s_powered = false;
        }

        if (!s_powered) {
            if (s_log) log_close(SVC_GNSS_LOG_OFF);   /* receiver went away */
            vTaskDelay(pdMS_TO_TICKS(IDLE_MS));
            continue;
        }

        if (s_log_want && !s_log)      log_open();
        else if (!s_log_want && s_log) log_close(SVC_GNSS_LOG_OFF);

        if (s_restart_req >= 0) {
            /* Worth a line: a restart is a deliberate act with a visible
             * consequence, and "did it actually go out" was the first
             * question every time one did not seem to work. */
            ESP_LOGI(TAG, "GNSS restart, mode %d", s_restart_req);
            board_gps_restart(s_restart_req == 3 ? BOARD_GPS_FACTORY
                            : s_restart_req == 2 ? BOARD_GPS_COLD
                            : s_restart_req == 1 ? BOARD_GPS_WARM
                                                 : BOARD_GPS_HOT);
            s_restart_req = -1;
        }

        size_t n = board_gps_read(buf, sizeof(buf));
        if (n > 0) {
            log_write(buf, n);        /* the wire, before anything interprets it */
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
