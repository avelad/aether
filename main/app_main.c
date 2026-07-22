/*
 * Aether — application entry point.
 *
 * Boot the board, bring up LVGL (os_ui), then hand the screen to the OS shell.
 * For now the shell is a placeholder screen; the launcher + apps land as os_core
 * and app_* components come online.
 */
#include "esp_log.h"
#include "nvs_flash.h"

#include "board.h"
#include "os_ui.h"
#include "os_core.h"
#include "os_power.h"
#include "os_i18n.h"
#include "os_haptic.h"
#include "os_notify.h"
#include "os_time.h"
#include "os_audio.h"
#include "os_input.h"
#include "os_setup.h"
#include "os_lock.h"
#include "svc_gnss.h"
#include "svc_tiles.h"
#include "svc_timer.h"
#include "svc_net.h"
#include "app_launcher.h"
#include "app_calculator.h"
#include "app_calendar.h"
#include "app_notes.h"
#include "app_stopwatch.h"
#include "app_timer.h"
#include "app_compass.h"
#include "app_files.h"
#include "app_camera.h"
#include "app_gallery.h"
#include "app_gpsinfo.h"
#include "app_maps.h"
#include "app_music.h"
#include "app_recorder.h"
#include "app_settings.h"

static const char *TAG = "aether";

/* Welcome notification, localized to the chosen language. */
static const char *const WELCOME[OS_LANG_COUNT][2] = {
    [OS_LANG_EN] = {"Welcome to Aether",
                    "Swipe down or tap the top bar to see notifications"},
    [OS_LANG_ES] = {"Bienvenido a Aether",
                    "Desliza hacia abajo o toca la barra superior para ver las notificaciones"},
    [OS_LANG_FR] = {"Bienvenue sur Aether",
                    "Balayez vers le bas ou touchez la barre du haut pour voir les notifications"},
    [OS_LANG_DE] = {"Willkommen bei Aether",
                    "Nach unten wischen oder auf die obere Leiste tippen für Mitteilungen"},
    [OS_LANG_IT] = {"Benvenuto in Aether",
                    "Scorri verso il basso o tocca la barra in alto per le notifiche"},
    [OS_LANG_PT] = {"Bem-vindo ao Aether",
                    "Deslize para baixo ou toque na barra superior para ver as notificações"},
};

/* Called once the splash + first-boot wizard finish: build the shell. */
static void start_shell(void)
{
    app_launcher_register();
    app_compass_register();
    app_files_register();
    app_music_register();
    app_gallery_register();
    app_camera_register();
    app_gpsinfo_register();
    app_maps_register();
    app_recorder_register();
    app_calculator_register();
    app_calendar_register();
    app_notes_register();
    app_stopwatch_register();
    app_timer_register();
    app_settings_register();
    os_core_start();
    os_lock_init();  /* lock now if enabled; re-locks on wake */
    svc_net_start(); /* wired Ethernet (base only; no-op elsewhere) */

    /* GNSS supervisor: idle-cheap, powers the receiver only on demand. With no
     * network there is no SNTP, so the receiver is the only clock source —
     * ask it for one fix, then it powers itself back down. */
    svc_tiles_init();
    svc_gnss_start();
    svc_timer_init();  /* countdown keeps running with the app closed */
    /* The RTC normally carries the time across boots, so the receiver is only
     * needed when it has never been set (or its cell died) and there is no
     * network to ask instead. */
    if (!os_time_is_set() && !svc_net_available()) svc_gnss_request_time_sync();

    /* Only once, ever. Reposting a welcome on every boot leaves a Settings
     * notification permanently parked in the shade. */
    nvs_handle_t nh;
    int32_t greeted = 0;
    if (nvs_open("setup", NVS_READONLY, &nh) == ESP_OK) {
        nvs_get_i32(nh, "hello", &greeted);
        nvs_close(nh);
    }
    if (greeted) return;
    if (nvs_open("setup", NVS_READWRITE, &nh) == ESP_OK) {
        nvs_set_i32(nh, "hello", 1);
        nvs_commit(nh);
        nvs_close(nh);
    }

    os_lang_t lang = os_i18n_lang();
    const char *title = WELCOME[lang][0] ? WELCOME[lang][0] : WELCOME[OS_LANG_EN][0];
    const char *body = WELCOME[lang][1] ? WELCOME[lang][1] : WELCOME[OS_LANG_EN][1];
    os_notify_post("settings", OS_NOTE_INFO, title, body);
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    os_i18n_init();  /* load saved language + core catalog */
    os_time_init();  /* load clock prefs + apply the saved timezone */
    os_haptic_init();

    if (board_init() != ESP_OK) {
        ESP_LOGE(TAG, "board_init failed; halting");
        return;
    }

    const board_info_t *bi = board_info();
    ESP_LOGI(TAG, "Aether on %s (%s) — %dx%d  kbd=%s mic=%s sd=%s bat=%d%%",
             bi->model, bi->target == BOARD_TARGET_T_DISPLAY_P4 ? "base" : "AIR",
             bi->screen_w, bi->screen_h, bi->has_keyboard ? "yes" : "no",
             bi->has_mic ? "yes" : "no", bi->sd_mounted ? "mounted" : "no",
             board_battery_percent());

    if (os_ui_init() != ESP_OK) {
        ESP_LOGE(TAG, "os_ui_init failed; halting");
        return;
    }
    os_power_init();  /* screen auto-off + brightness */
    os_audio_init();  /* volume + ringer */
    os_input_init();  /* shared keyboard (needed by the first-boot wizard) */

    /* Splash -> first-boot wizard (once) -> start_shell(). */
    os_setup_start(start_shell);
}
