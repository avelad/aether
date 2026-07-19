/*
 * board — Aether's hardware abstraction over the LILYGO device driver.
 *
 * The rest of the OS talks to hardware only through this C API; it never hardcodes
 * pins or touches the driver's C++ singleton directly. Two targets are supported
 * (T-Display-P4 and T-Display-P4-AIR), selected at build time via Kconfig; this
 * header is target-agnostic.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_lcd_types.h"  /* esp_lcd_panel_handle_t */

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BOARD_TARGET_T_DISPLAY_P4 = 0,
    BOARD_TARGET_T_DISPLAY_P4_AIR = 1,
} board_target_t;

typedef enum {
    BOARD_PANEL_UNKNOWN = 0,
    BOARD_PANEL_AMOLED, /* brightness via panel dimming command */
    BOARD_PANEL_TFT,    /* brightness via PWM backlight          */
} board_panel_t;

typedef struct {
    board_target_t target;
    const char    *model;        /* e.g. "T-Display-P4"                       */
    board_panel_t  panel;        /* AMOLED vs TFT (auto-detected)             */
    int            screen_w;
    int            screen_h;
    bool           has_keyboard; /* keyboard accessory detected at boot (base) */
    bool           has_mic;      /* microphone available (best-effort)         */
    bool           sd_mounted;   /* microSD mounted at /sdcard                  */
} board_info_t;

/* Bring up power + all board peripherals (screen, touch, backlight, buses) and
 * mount the microSD. Call once, early in app_main. */
esp_err_t board_init(void);

/* Static board facts, valid after board_init(). */
const board_info_t *board_info(void);

/* esp_lcd panel handle for the on-board display, or NULL if not ready.
 * Phase 0 draws to it directly; Phase 1 (os_ui) wraps it in LVGL. */
esp_lcd_panel_handle_t board_display_panel(void);

/* Screen brightness 0..100. Abstracts PWM backlight (TFT) vs panel dimming
 * command (AMOLED). Returns ESP_ERR_NOT_SUPPORTED until wired (Phase 1). */
esp_err_t board_set_brightness(uint8_t percent);

/* Battery charge percentage, or -1 if unavailable. */
int board_battery_percent(void);

#ifdef __cplusplus
}
#endif
