/*
 * Aether — application entry point.
 *
 * Boot the board, bring up LVGL (os_ui), then hand the screen to the OS shell.
 * For now the shell is a placeholder screen; the launcher + apps land as os_core
 * and app_* components come online.
 */
#include "esp_log.h"
#include "sdkconfig.h"
#include "nvs_flash.h"

#include "board.h"
#include "coproc.h"
#include "os_ui.h"
#include "os_update.h"
#include "os_core.h"
#include "svc_vendor.h"
#include "vendor_db.h"
#include "os_power.h"
#include "os_kbdled.h"
#include "os_i18n.h"
#include "os_haptic.h"
#include "os_notify.h"
#include "os_front_led.h"
#include "os_magcal.h"
#include "os_time.h"
#include "os_audio.h"
#include "os_input.h"
#include "os_store.h"
#include "os_setup.h"
#include "os_lock.h"
#include "svc_alarms.h"
#include "svc_gnss.h"
#include "os_powermenu.h"
#include "svc_mesh.h"
#include "svc_tiles.h"
#include "os_svc.h"
#include "svc_scan.h"
#include "svc_calendar.h"
#include "svc_timer.h"
#include "svc_net.h"
#include "app_launcher.h"
#include "app_alarms.h"
#include "app_calculator.h"
#include "app_calendar.h"
#include "app_notes.h"
#include "app_contacts.h"
#include "app_meshtastic.h"
#include "app_stopwatch.h"
#include "app_timer.h"
#include "app_compass.h"
#include "app_files.h"
#include "app_camera.h"
#include "app_gallery.h"
#include "app_gpsinfo.h"
#include "app_level.h"
#include "app_maps.h"
#include "app_music.h"
#include "app_recorder.h"
#include "app_traffic.h"
#include "app_ble.h"
#include "app_nfc.h"
#ifdef CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR
#include "app_infrared.h"
#endif
#include "app_subghz.h"
#include "app_espectro.h"
#include "app_wifi.h"
#include "app_net.h"
#include "app_store.h"
#include "app_updates.h"
#include "app_settings.h"
#include "os_appload.h"
#include "os_filesvc.h"

static const char *TAG = "aether";

/* Welcome notification, localized to the chosen language. */
/* Called once the splash + first-boot wizard finish: build the shell. */
static void start_shell(void)
{
    app_launcher_register();   /* the Home itself; never in the grid */
    /* Home-screen order, grouped by purpose. The grid wraps every four icons,
     * so each group of four IS a row, and with Contacts there are exactly five:
     *   instruments .. what this device is for: where you are, which way, how level
     *   capture, and the people and things you write down
     *   time and tools
     *   the alarm, the sound apps and the card
     *   radios and system .. you go there deliberately, never in a hurry
     * Deliberately not alphabetical: with six languages the order would
     * reshuffle itself whenever the language changed, and positional memory is
     * half the value of a grid. */
    app_maps_register();
    app_compass_register();
    app_level_register();
    app_gpsinfo_register();

    app_camera_register();
    app_gallery_register();
    app_notes_register();
    /* Contacts sits with Notes, not at the end of the grid. The three personal
     * apps -- what you write down, who you know, when you have to be somewhere
     * -- read as one run, and that run is worth more than the row boundary it
     * pushes Calendar across. It also fills the grid to exactly five rows of
     * four and moves Remote ID down beside the two radio apps, which is where
     * it always belonged.
     *
     * The cost of inserting rather than appending is close to zero: the stored
     * home order is a list of app IDS, so anyone who has arranged their icons
     * keeps that arrangement untouched and simply finds Contacts appended.
     * Only a device that has never been rearranged sees this order at all,
     * and that device is accepting our guess anyway. */
    app_contacts_register();
    app_meshtastic_register();

    app_calendar_register();
    app_calculator_register();
    app_stopwatch_register();
    app_timer_register();

    app_alarms_register();
    app_music_register();
    app_recorder_register();
    app_files_register();

    app_traffic_register();  /* Remote ID, and the LR2021's air traffic where one is fitted */
    app_ble_register();
    app_wifi_register();
    app_net_register();
    app_nfc_register();   /* onboard on AIR; accessory-gated on V1/V2 */
#ifdef CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR
    app_infrared_register();
#endif
    /* The CC1101 and the nRF24 ride the keyboard accessory; without it Sub-GHz
     * falls back to a V1 LR2021 and Espectro to any LR2021's bands. Each app's
     * `present` hides it where neither radio exists. */
    app_subghz_register();
    app_espectro_register();
    /* Apps from the card, after every built-in one: a stored Home order keeps
     * its arrangement and finds them appended. */
    os_appload_init();
    /* The store that fills the card with them, beside Updates. */
    app_store_register();
    /* The firmware of both chips, from the card. Beside Settings rather than
     * inside it: an update is something done deliberately, and it is the one
     * screen whose install outlives the screen. */
    app_updates_register();
    app_settings_register();
    /* LAST, so it lands at the end of the home grid. The board has no power
     * button -- OS_POWER_BUTTON_GPIO is -1 because there is nothing to poll --
     * so this is the shutdown panel's way in. */
    os_powermenu_register_app();
    os_core_start();
    os_lock_init();  /* lock now if enabled; re-locks on wake */
    os_filesvc_start(); /* the microSD over the USB serial port, once allowed on the screen */
    svc_net_start(); /* wired Ethernet (base only; no-op elsewhere) */
    /* And the radio half. Installing the backend does not start anything: it
     * only tells svc_net that a Wi-Fi radio exists, so the screens offer a
     * network list instead of saying the feature is not built. */
    net_hosted_install();

    /* GNSS supervisor: idle-cheap, powers the receiver only on demand. With no
     * network there is no SNTP, so the receiver is the only clock source —
     * ask it for one fix, then it powers itself back down. */
    svc_tiles_init();
    svc_gnss_start();
    /* The scanner is a service, not an app's side effect. Maps needs the
     * aircraft table too, and a map has no business switching a radio on.
     * It is the user's to switch off, so ask before starting it; os_core
     * watches the same flag and starts or stops it when it changes. */
    /* ANY OF THE THREE, not Remote ID alone, exactly as os_core's
     * gates_tick() does -- they are three views of one stream. Asking only
     * about Remote ID would bring a device left with Wi-Fi or Bluetooth on and
     * Remote ID off back from a reboot with nothing listening until a toggle
     * is touched. */
    if (os_radio_any(OS_RADIO_RID | OS_RADIO_WIFI | OS_RADIO_BT)) {
        svc_scan_start();
    }
    /* AFTER the receiver, deliberately. The sync borrows the link rather than
     * taking it, and borrowing from a running service is the path worth being
     * the normal case. It first confirms this image to the bootloader -- the
     * shell is up, so it boots -- then brings the co-processor into step with
     * the image this system carries, under the install curtain, and does
     * nothing at all when the two chips already agree or the person pinned it. */
    os_update_boot();
    /* The LoRa supervisor. It reconciles itself with the mesh radio gate and
     * with airplane mode, so starting it here costs nothing on a device with
     * Meshtastic switched off -- and on one with it switched on, the radio
     * starts listening without an app having to be opened, which is the only
     * arrangement under which a mesh node is any use. */
    svc_mesh_start();
    svc_timer_init();   /* countdown keeps running with the app closed */
    svc_alarms_init();  /* and so does the alarm clock */
    svc_calendar_init(); /* event reminders, and the birthday check */
    /* The RTC normally carries the time across boots, so the receiver is only
     * needed when it has never been set (or its cell died) and there is no
     * network to ask instead. */
    if (!os_time_is_set() && !svc_net_available()) {
        svc_gnss_request_time_sync();
    }
}

/* os_svc's hook: no radio wants the co-processor. Ask the two things
 * that hold its link to let go; the last of them cuts the rail (coproc_stop()).
 * Only asks -- this runs on the UI task. With nothing holding the link the rail
 * is cut here, which is also what a boot in airplane mode needs. */
static void coproc_release(void)
{
    svc_net_wifi_disconnect();
    svc_scan_stop();
    if (!coproc_is_up()) {
        board_coproc_power(false);
    }
}

void app_main(void)
{
    /* A SILENT NVS LOOKS EXACTLY LIKE "NOTHING IS SAVED".
     *
     * Every preference in this OS -- volume, brightness, language, timezone,
     * rotation lock -- is an nvs_open() away, and every one of those call sites
     * treats a failure as "use the default" without a word. So one unhandled
     * error here presents as the device forgetting everything on every boot,
     * with nothing anywhere to say why. The two recoverable cases were handled;
     * anything else was dropped on the floor. */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS needs erasing (%s) — settings will start from defaults", esp_err_to_name(ret));
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "NVS unavailable (%s) — NOTHING WILL PERSIST this boot", esp_err_to_name(ret));
    }

    /* The co-processor image this system carries (EMBED_FILES): what the boot
     * sync pushes, and the half of the combined update the Updates app names. */
    extern const uint8_t coproc_image_start[] asm("_binary_coproc_image_bin_start");
    extern const uint8_t coproc_image_end[] asm("_binary_coproc_image_bin_end");
    os_update_init(coproc_image_start, (size_t)(coproc_image_end - coproc_image_start));
    coproc_init();  /* its link's buffers, before the shell fragments DMA memory */

    os_store_init();
    vendor_db_init();   /* names a vendor when the tables are on the card */
    svc_vendor_init();  /* ...and Settings can fetch them when they are not */
    os_i18n_init();  /* load saved language + core catalog */
    os_time_init();  /* load clock prefs + apply the saved timezone */
    os_magcal_init();   /* compass calibration, so the app is right when opened */
    os_haptic_init();

    if (board_init() != ESP_OK) {
        ESP_LOGE(TAG, "board_init failed; halting");
        return;
    }

    /* Now that the board's RTC exists. os_time_init() above loaded the prefs and
     * applied the timezone, which everything that formats a time needs first;
     * the clock itself can only come from a chip the driver has created. */
    os_time_restore_from_rtc();

    /* MAKE THE RAILS AGREE WITH WHAT WAS SAVED, before anything can transmit.
     *
     * The preferences live in NVS and survive a reboot; the rails do not. A
     * device left in airplane mode came back with its co-processor powered,
     * because power-on is what the rail does by default and nothing had told it
     * otherwise. Here, immediately after board_init() and before any service
     * starts. */
    os_radio_apply();
    os_svc_set_coproc_release(coproc_release);

    const board_info_t *bi = board_info();
    /* `model` says "T-Display-P4" on V1 AND V2 -- LILYGO use one name for both
     * revisions -- so the variant has to come from the target enum or this line
     * cannot tell you which firmware is running. */
    static const char *const kVariant[] = {"V1", "AIR", "V2"};
    const char *variant = (unsigned)bi->target < 3 ? kVariant[bi->target] : "?";
    ESP_LOGI(TAG, "Aether on %s (%s) — %dx%d  kbd=%s mic=%s sd=%s bat=%d%%", bi->model, variant, bi->screen_w,
        bi->screen_h, bi->has_keyboard ? "yes" : "no", bi->has_mic ? "yes" : "no",
        bi->sd_mounted ? "mounted" : "no", board_battery_percent());

#if OS_FRONT_LED_SUPPORTED
    os_front_led_init();
#endif
    if (os_ui_init() != ESP_OK) {
        ESP_LOGE(TAG, "os_ui_init failed; halting");
        return;
    }
    os_haptic_watch_taps();
    os_power_init();  /* screen auto-off + brightness */
    os_notify_set_wake(os_power_wake);  /* a notification turns the screen on */
    os_power_button_start();  /* short press: screen. long press: the power menu */
    os_kbdled_init();  /* the keyboard's LEDs: radio activity or modifiers */
    os_audio_init();  /* volume + ringer */
    os_input_init();  /* shared keyboard (needed by the first-boot wizard) */

    /* Splash -> first-boot wizard (once) -> start_shell(). */
    os_setup_start(start_shell);
}
