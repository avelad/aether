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
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_lcd_types.h"  /* esp_lcd_panel_handle_t */
#include "board_lora_caps.h"
#include "nfc_memory.h"
#include "nfc_content.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Which board this binary was built for. One value per FIRMWARE IMAGE, not per
 * model name: V1 and V2 are both "T-Display-P4" to LILYGO, share a driver class
 * and share a model string, and share almost no peripherals. Anything that
 * needs to tell them apart needs this, not `model`.
 *
 * Appended, never renumbered: this is persisted in screenshots' metadata and in
 * the settings store. */
typedef enum {
    BOARD_TARGET_T_DISPLAY_P4 = 0,      /* V1.0 — C6, BQ27220, ES8311, NFC, keyboard */
    BOARD_TARGET_T_DISPLAY_P4_AIR = 1,  /* AIR — C5, AXP517, ES8390, LR2021, NFC onboard */
    BOARD_TARGET_T_DISPLAY_P4_V2 = 2,   /* V2.0 — C5, AXP517, ES8389, LR2021, keyboard */
} board_target_t;

typedef enum {
    BOARD_PANEL_UNKNOWN = 0,
    BOARD_PANEL_AMOLED, /* brightness via panel dimming command */
    BOARD_PANEL_TFT,    /* brightness via PWM backlight          */
} board_panel_t;

typedef struct {
    board_target_t target;
    const char *model;        /* e.g. "T-Display-P4"                       */
    board_panel_t panel;        /* AMOLED vs TFT (auto-detected)             */
    int screen_w;
    int screen_h;
    bool has_keyboard; /* keyboard accessory detected at boot (base) */
    bool has_mic;      /* microphone available (best-effort)         */
    bool sd_mounted;   /* microSD mounted at /sdcard                  */
} board_info_t;

/* Bring up power + all board peripherals (screen, touch, backlight, buses) and
 * mount the microSD. Call once, early in app_main. */
esp_err_t board_init(void);

/* Claim the JPEG decoder's DMA descriptors now rather than at the first
 * decode. Cheap, and it keeps the artwork of the first song played from
 * racing the audio path for internal RAM. Safe to call more than once. */
void board_jpeg_warm(void);

/* Static board facts, valid after board_init(). */
const board_info_t *board_info(void);

/* What did not come up, as a comma-separated list, or NULL when everything did.
 *
 * board_init() does not refuse to boot on a peripheral failure — the driver
 * reports per-peripheral status, so one sulking chip takes itself out rather
 * than the device. The screen is the exception: with no
 * panel there is nowhere to report anything.
 *
 * The string is owned here and lives for the whole run. */
const char *board_degraded(void);

/* esp_lcd panel handle for the on-board display, or NULL if not ready.
 * Phase 0 draws to it directly; Phase 1 (os_ui) wraps it in LVGL. */
esp_lcd_panel_handle_t board_display_panel(void);

/* Screen brightness 0..100.
 *
 * TWO PANELS, TWO MECHANISMS. The AMOLED emits its own light, so this is the
 * panel's DCS brightness. The TFT's light is an LED string on a separate PWM,
 * and the panel command does not reach it — see board.cpp. The mapping is
 * quadratic on the TFT because perceived brightness is not linear in duty. */
esp_err_t board_set_brightness(uint8_t percent);

/* Turn the display off (pixels off, low power) or back on. Touch still works,
 * so a tap can wake it (os_power drives this).
 *
 * Off also stops the P4's video stream where the panel allows it (the DPI
 * panel and DSI bus are deleted, which releases their PM locks); flushes are
 * then refused and the frame buffer's contents are gone. */
void board_screen_off(bool off);

/* Bring the video stream back after board_screen_off(true) stopped it, with
 * the panel still asleep, so a full frame can be drawn before it is lit.
 * True if the stream was down and is back: the caller must redraw everything. */
bool board_display_resume(void);

/* Called (from an ISR) when a flush handed to board_screen_flush() has been
 * copied into the frame buffer. Kept across stream restarts. */
bool board_display_set_flush_done_cb(void (*cb)(void *ctx), void *ctx);

/* V2/AIR front LED. Callers must be compiled out on V1 (no implementation).
 * Writes are synchronous; use the notification worker, never an LVGL timer.
 * Quiesce waits for an in-flight write and prevents writes during shutdown. */
bool board_front_led_available(void);
bool board_front_led_set(bool on);
void board_front_led_quiesce(void);

/* ---- microSD (mounted at /sdcard) ----
 * There is no card-detect line on this board, so the state is discovered by
 * polling: while nothing is mounted we retry the mount, which means a card
 * inserted after boot is picked up. Removal can only be noticed lazily (the
 * mount point stops answering), so don't pull a card while writing. */

/* Live mounted state (same value as board_info()->sd_mounted, kept current). */
/* The device's factory MAC, six bytes.
 *
 * Not for networking — the P4 has no radio of its own. It is here because
 * Meshtastic derives a node's identity from it (bytes 2..5, big-endian), and
 * that identity has to be the SAME on every boot: everyone else's node list is
 * keyed on it, so a device that re-rolls appears to the whole mesh as a second,
 * ghost node.
 *
 * False if the MAC cannot be read, which the caller must treat as "no identity
 * yet" rather than substituting zeros. */
bool board_mac(uint8_t out[6]);

bool board_sd_mounted(void);

/* The card in the slot did not mount because it is exFAT, which FatFs is built
 * without. Kept current by the same polling; false once it is taken out. */
bool board_sd_exfat(void);

typedef enum {
    BOARD_SD_FORMAT_IDLE,   /* not asked for, or done: the card is mounted */
    BOARD_SD_FORMAT_BUSY,
    BOARD_SD_FORMAT_FAILED, /* the last one, until another starts */
} board_sd_format_t;

/* Formats the exFAT card in the slot as FAT32 and mounts it, in a task of its
 * own: EVERYTHING ON IT IS LOST, so ask first. It looks at the card again just
 * before, and leaves alone one that mounts or is not exFAT. False when there is
 * no such card or it could not start. */
bool board_sd_format_start(void);
board_sd_format_t board_sd_format_state(void);

/* Poll the card: retries the mount when absent, notices removal when present.
 * Rate-limited internally, so it is cheap to call about once a second.
 * Returns the (possibly updated) mounted state. */
bool board_sd_poll(void);

/* Close the card for good, ahead of a restart: waits for the file operation in
 * flight, stops every later one and cuts the card's power. It cannot be mounted
 * again before the reset; file calls in other tasks block until then. Safe with
 * tasks still using the card. */
void board_sd_unmount(void);

/* Total/free bytes on the card. False if no card is mounted. */
bool board_sd_usage(uint64_t *total_bytes, uint64_t *free_bytes);

/* ---- RTC (I2C: PCF8563 on V1, RX8130CE on the AIR, none on V2) ----
 * Battery-backed, so the clock survives reboots and power-off. That makes it
 * the cheap primary time source: the GNSS only has to provide the time when
 * the RTC has never been set or its cell has died, which the chip reports
 * through its clock-integrity (oscillator-stopped) flag. */
typedef struct {
    int year;    /* full year, e.g. 2026 (the chip stores two digits) */
    int month;   /* 1-12 */
    int day;     /* 1-31 */
    int hour, minute, second;
} board_rtc_time_t;

/* ---- RTC hardware alarm (V1 only) ----
 *
 * The PCF8563 can match a minute, an hour, a day-of-month and a weekday, and
 * pull its INT line when they all agree. On this board that line runs
 *
 *     PCF8563 INT -> XL9535 expander IO12 -> expander INT -> P4 GPIO 5
 *
 * so an interrupt does reach the SoC, but only through an I2C read to find out
 * which expander pin caused it.
 *
 * What this buys today is a BACKSTOP, not the thing everyone assumes. The chip
 * holds exactly ONE alarm, so the service re-arms it in software for whichever
 * of its 24 is next; it matches a weekday or a date but never a full future
 * date; and above all THERE IS NO SLEEP in this firmware, so an alarm still
 * only rings while the device is powered. What it does give is a second,
 * battery-backed opinion about the time that survives the system clock being
 * yanked by SNTP or a GNSS fix — and the wiring a future sleep-wake path needs,
 * since GPIO 5 can serve as a wake source.
 *
 * Do not promise power-off alarms on the strength of these three calls. */

/* Arm the alarm for the next hour:minute, on `wday` (0 = Sunday) when
 * `use_wday` is true, or on any day when it is false. Replaces any previous
 * alarm — there is only one. False on a board without one. */
bool board_rtc_alarm_set(int hour, int minute, int wday, bool use_wday);

/* Disarm. Safe to call when nothing is armed. */
bool board_rtc_alarm_clear(void);

/* True once the alarm has matched. Latched in the chip until it is cleared, so
 * a poll cannot miss it; clearing is the caller's job via board_rtc_alarm_clear
 * or by arming the next one. */
bool board_rtc_alarm_fired(void);

bool board_rtc_available(void);
/* False when unavailable, when the chip flags its time as untrustworthy, or
 * when the fields read back implausible. */
bool board_rtc_read(board_rtc_time_t *out);
/* Write the time and clear the integrity flag. */
bool board_rtc_write(const board_rtc_time_t *t);

/* ---- GNSS (L76K over UART; the nRF9151 modem on the AIR) ----
 * The board hands svc_gnss raw NMEA; parsing lives there so the sentence
 * handling is testable off-device. Sky/Signal views need GSV, which is not on
 * by default — board_gps_start() enables it along with multi-constellation.
 * On the AIR the sentences arrive inside the modem's AT stream and
 * board_gps_read() returns only them, as whole lines. */
typedef enum {
    BOARD_GPS_HOT = 0,
    BOARD_GPS_WARM,
    BOARD_GPS_COLD,
    /* PCAS10,3 — a cold start that also resets the module's own
     * configuration to its factory state. */
    BOARD_GPS_FACTORY,
} board_gps_restart_t;

bool board_gps_available(void);
/* Wake the module and turn on RMC/GGA/GSA/GSV + GPS|GLONASS|BeiDou. */
/* THE SKY13453 SELECTS AN ANTENNA, NOT A RADIO.
 *
 * It does not make LoRa and the co-processor share a path (HARDWARE §1).
 * VCTL picks between two LoRa antennas: RF1, the one soldered to the board, and
 * RF2, the external MMCX socket.
 *
 *   VCTL high -> internal, on-board
 *   VCTL low  -> external socket
 *
 * The driver states that mapping as SetSky13453RfSwitch(), which board.cpp
 * calls instead of poking the expander pin; the two lines above are a
 * description, not the only copy. The driver writes it HIGH once at init.
 *
 * INTERNAL IS THE DEFAULT AND IS NOT NEGOTIABLE AT BOOT. Transmitting into an
 * unfitted socket is what damages a PA, and a device that remembered "external"
 * across a reboot would do exactly that the first time somebody unscrewed the
 * antenna. So external is a session choice: chosen deliberately, never
 * persisted, gone on the next power-up.
 *
 * AND THE TWO MUST MATCH. Toggling this per transmit -- sending on one
 * antenna and listening on the other -- is not a PA hazard but guarantees a
 * weak outbound signal whenever an external antenna is fitted. One antenna,
 * both directions. */
typedef enum {
    BOARD_ANT_INTERNAL = 0,   /* RF1, on the board. Always attached, always safe. */
    BOARD_ANT_EXTERNAL,       /* RF2, the MMCX socket. Needs something screwed in. */
} board_lora_ant_t;

bool board_lora_set_antenna(board_lora_ant_t which);
board_lora_ant_t board_lora_antenna(void);

bool board_gps_start(void);
/* Drain pending NMEA bytes; returns how many were copied (0 when idle). */
size_t board_gps_read(char *buf, size_t cap);
/* Put the module to sleep, or power the AIR's modem off (a real power draw). */
void board_gps_stop(void);
bool board_gps_restart(board_gps_restart_t mode);

/* Which systems the receiver tracks. More constellations means a faster fix
 * and a fuller sky view, at some power cost. */
typedef enum {
    /* The first four keep their order: they are persisted in NVS as an integer.
     * The rest were missing, and their absence implied GPS was mandatory --
     * it is not. The L76K takes GLONASS or BeiDou on their own. */
    BOARD_GNSS_GPS = 0,
    BOARD_GNSS_GPS_GLONASS,
    BOARD_GNSS_GPS_BEIDOU,
    BOARD_GNSS_ALL,
    BOARD_GNSS_GLONASS,
    BOARD_GNSS_BEIDOU,
    BOARD_GNSS_BEIDOU_GLONASS,
    BOARD_GNSS_SET_COUNT,
} board_gnss_set_t;

/* Fix rate in Hz; the L76K supports 1, 2 and 5. */

/* ---- Camera (MIPI-CSI) ----
 * The LILYGO driver ships no camera code, so this wraps Espressif's esp_video
 * (V4L2) directly. Frames are RGB565, borrowed from the driver's buffer pool:
 * hand each one back with board_camera_put() or the pipeline starves. */
typedef struct {
    void *data;      /* RGB565 pixels, owned by the driver until put()   */
    size_t len;
    uint32_t width;
    uint32_t height;
    int slot;      /* internal: V4L2 buffer index                      */
} board_frame_t;

/* ROTATE AND SCALE A FRAME IN HARDWARE, not on the LVGL task.
 *
 * The P4 has a PPA -- a 2D engine that rotates, scales and centres in one
 * pass -- and LILYGO put the camera preview through it. Doing the same work
 * with lv_image_set_scale() means the UI task resamples 1280x720 for every
 * frame, which is what made the interface stop answering.
 *
 * `turn_deg` is how far the frame should be turned -- for the camera that is
 * the fixed offset between the module and the panel, not the display's angle:
 * rotating the display does not turn what is drawn. The result is letterboxed
 * and centred, so
 * `dst` should be cleared once when the margins first appear.
 * board_ppa_align() is the allocation alignment `dst` needs. */
bool board_ppa_init(void);   /* idempotent; the client outlives any one app */
void board_ppa_deinit(void);
size_t board_ppa_align(void);
bool board_ppa_fit(const void *src, uint32_t sw, uint32_t sh, void *dst, size_t dst_size, uint32_t dw,
    uint32_t dh, int turn_deg);

/* Turn a block of pixels for the panel on the PPA, without scaling: `w` x `h`
 * pixels of `bpp` bits (16 or 24) read from `src`, whose rows are `src_stride`
 * pixels apart, turned `ccw_deg` (90, 180 or 270) COUNTER-clockwise into
 * `dst`, whose rows are `dst_stride` pixels apart. `dst` and `dst_size` must
 * be multiples of board_ppa_align(). Blocks until the engine is done, and
 * returns false when it refused -- the caller rotates in software then. Its
 * own PPA client, separate from board_ppa_init()'s. */
bool board_ppa_rotate(const void *src, uint32_t w, uint32_t h, uint32_t src_stride, void *dst,
    size_t dst_size, uint32_t dst_stride, int bpp, int ccw_deg);

bool board_camera_start(void);
bool board_camera_get(board_frame_t *out);   /* blocks briefly for a frame */
void board_camera_put(board_frame_t *frame);
void board_camera_stop(void);

/* Encode RGB565 to JPEG with the P4's hardware encoder. On success *out is a
 * buffer the caller frees with free(). */
bool board_jpeg_encode_rgb565(
    const void *pixels, uint32_t w, uint32_t h, int quality, uint8_t **out, size_t *out_len);

/* Decode a JPEG to RGB565 with the hardware decoder — the map leans on this,
 * since a screenful of tiles is far too much work for a software decoder.
 * On success *out is a buffer the caller frees with free(). */
bool board_jpeg_decode_rgb565(
    const void *jpeg, size_t len, uint8_t **out, size_t *out_len, uint32_t *w, uint32_t *h);

/* --- NFC, on the ST25R3916 that rides the keyboard accessory --------------
 *
 * THE SAME CHIP THE FLIPPER ZERO USES, and it is on the keyboard expansion --
 * so there is no NFC without the keyboard, and the app that drives this hides
 * itself when the accessory is gone. board_keyboard_probe() brings the chip up
 * with the rest of the board; these leave it asleep until somebody reads.
 *
 * A dedicated board task owns RFAL and the Flipper handoff. The UI only polls
 * mutex-protected results; it never drives the RFAL state machine. */
typedef enum {
    BOARD_NFC_NONE = 0,
    BOARD_NFC_A,        /* ISO14443-A: MIFARE, NTAG, most access cards */
    BOARD_NFC_B,        /* ISO14443-B: ID cards, passports            */
    BOARD_NFC_F,        /* FeliCa                                     */
    BOARD_NFC_V,        /* ISO15693: ST25, stock/ski tags             */
    BOARD_NFC_ST25TB,   /* ST25TB: transit, parking                   */
} board_nfc_kind_t;

/* The concrete tag type, as far as the read path cares -- which is finer than
 * the RF family and is what a person recognises ("NTAG215", "MIFARE Classic
 * 1K"). Derived on read from SAK/ATQA and the memory layout. */
typedef enum {
    BOARD_NFC_T_UNKNOWN = 0,
    BOARD_NFC_T_ULTRALIGHT,   /* T2T: MIFARE Ultralight / NTAG */
    BOARD_NFC_T_CLASSIC,      /* MIFARE Classic (Crypto1)      */
    BOARD_NFC_T_DESFIRE,      /* T4T                           */
    BOARD_NFC_T_ISO15693,     /* NFC-V                         */
    BOARD_NFC_T_ST25TB,
    BOARD_NFC_T_TYPE4,       /* ISO14443-4A/B, including NFC Forum Type 4 */
} board_nfc_type_t;

typedef enum {
    BOARD_NFC_READ_AUTO,
    BOARD_NFC_READ_CLASSIC,
    BOARD_NFC_READ_ULTRALIGHT,
    BOARD_NFC_READ_DESFIRE,
    BOARD_NFC_READ_TYPE4A,
    BOARD_NFC_READ_A,
    BOARD_NFC_READ_B,
    BOARD_NFC_READ_F,
    BOARD_NFC_READ_V,
    BOARD_NFC_READ_ST25TB,
    BOARD_NFC_READ_MODE_COUNT,
} board_nfc_read_mode_t;

typedef enum {
    BOARD_NFC_MAGIC_NONE,
    BOARD_NFC_MAGIC_GEN1A,
    BOARD_NFC_MAGIC_GEN1B,
    BOARD_NFC_MAGIC_GEN2,
    BOARD_NFC_MAGIC_POSSIBLE_GEN2,
    BOARD_NFC_MAGIC_GEN4,
} board_nfc_magic_kind_t;

typedef struct {
    board_nfc_kind_t kind;
    board_nfc_type_t type;
    uint8_t uid[10];
    uint8_t uid_len;
    uint16_t atqa;       /* NFC-A only, else 0 */
    uint8_t sak;        /* NFC-A only, else 0 */
    bool writable;
    uint8_t version[8]; /* GET_VERSION, zero when unavailable */
    uint16_t blocks;     /* physical geometry, zero when unknown */
    uint8_t block_size;
    uint64_t valid_blocks[4]; /* Classic: 256 block-validity bits */
    uint64_t key_a_mask, key_b_mask; /* Classic: up to 40 sectors */
    uint8_t protocol_data[16]; /* NFC-B app/protocol bytes; NFC-F PMm */
    uint8_t ats[32], ats_len;
    uint8_t felica_blocks_read;
    uint16_t felica_system;     /* System code of captured FeliCa Standard public blocks. */
    bool felica_key_known;
    uint8_t signature[32], tearing[3], ultralight_type;
    bool ultralight_identified;
    uint32_t counters[3], auth_attempts;
    uint8_t v_flags, dsfid, afi, ic_ref;
    /* ISO15693/SLIX native metadata. Password bits mean supplied/verified,
     * never a key guessed from the zero-filled model defaults. */
    uint8_t v_security[256];
    uint16_t v_security_count;
    bool v_lock_dsfid, v_lock_afi;
    bool slix_identified, slix_privacy, slix_accept_all;
    uint8_t slix_type, slix_password_mask, slix_pointer, slix_condition;
    bool slix_lock_eas, slix_lock_ppl, slix_system_info, slix_signature;
    uint32_t slix_passwords[5];
    uint8_t st25tb_type;
    uint32_t system_otp;
    bool system_otp_read;
    uint16_t applications, files, files_read;
    bool ndef_captured;
    uint32_t content_bytes;
    bool protected_content;
    /* Physical read observation, not part of a saved memory image. */
    bool magic_checked;
    board_nfc_magic_kind_t magic_kind;
} board_nfc_tag_t;

typedef struct {
    board_nfc_magic_kind_t kind;
    board_nfc_tag_t tag;
    uint8_t config[32], revision[5];
    uint8_t config_size;
} board_nfc_magic_target_t;
typedef enum {
    BOARD_NFC_MAGIC_IDLE,
    BOARD_NFC_MAGIC_DETECTING,
    BOARD_NFC_MAGIC_READING_KEYS,
    BOARD_NFC_MAGIC_READY,
    BOARD_NFC_MAGIC_WRITING,
    BOARD_NFC_MAGIC_DONE,
    BOARD_NFC_MAGIC_PARTIAL,
    BOARD_NFC_MAGIC_ERROR,
    BOARD_NFC_MAGIC_UNSUPPORTED,
} board_nfc_magic_state_t;
typedef struct {
    board_nfc_magic_state_t state;
    uint16_t verified, total;
    unsigned percent;
    board_nfc_magic_target_t target;
} board_nfc_magic_progress_t;
/* Detection and preparation never write memory. Clone applies to the prepared
 * target only; stop/back/home cancels both phases through board_nfc_stop(). */
bool board_nfc_magic_detect_start(const uint8_t password[4], const uint8_t *keys, uint16_t nkeys);
bool board_nfc_magic_clone_start(const board_nfc_tag_t *source, const uint8_t *dump, size_t length);
board_nfc_magic_progress_t board_nfc_magic_progress(void);

/* Wake the field and start looking for a tag. False if there is no chip -- no
 * keyboard, or it would not init. Pair with board_nfc_stop(). */
bool board_nfc_read_start(void);
bool board_nfc_read_start_mode(board_nfc_read_mode_t mode);

/* Report a newly activated tag captured by the board task. Poll from a UI
 * timer; this does not run the RFAL worker. */
bool board_nfc_poll(board_nfc_tag_t *out);

/* Read the tag's user memory into `buf`, for the tag most recently returned by
 * board_nfc_poll(). Returns the number of bytes read, 0 if the type cannot be
 * dumped (a bare-UID card). T2T, NFC-V and ST25TB memory is captured by the
 * board task while the card is activated. */
size_t board_nfc_read_dump(uint8_t *buf, size_t cap);

/* Drop the tag, stop the field, and put the chip back to sleep. */
void board_nfc_stop(void);

typedef enum {
    BOARD_NFC_DATA_IDLE,
    BOARD_NFC_DATA_READING,
    BOARD_NFC_DATA_DONE,
    BOARD_NFC_DATA_ERROR
} board_nfc_data_state_t;
typedef struct {
    uint8_t mask; /* read=1, write=2, privacy=4, EAS/AFI=16 */
    uint32_t passwords[5];
} board_nfc_v_keys_t;
/* A NULL identity enables the privacy unlock workflow before inventory. */
bool board_nfc_felica_start(const board_nfc_tag_t *expected, const uint8_t key[16]);
board_nfc_data_state_t board_nfc_felica_status(unsigned *percent);
bool board_nfc_felica_result(board_nfc_tag_t *tag, uint8_t *dump, size_t capacity, size_t *size);
bool board_nfc_v_start(const board_nfc_tag_t *expected, const board_nfc_v_keys_t *keys);
board_nfc_data_state_t board_nfc_v_status(unsigned *percent);
bool board_nfc_v_result(board_nfc_tag_t *tag, uint8_t *dump, size_t capacity, size_t *size);
bool board_nfc_v_write_start(const board_nfc_tag_t *source, const uint8_t *dump, size_t size,
    const board_nfc_v_keys_t *destination_keys);
bool board_nfc_v_emulation_available(void);
typedef struct {
    unsigned keys_tried, keys_total;
    bool searching, key_found, exhausted;
} board_nfc_ultralight_progress_t;
bool board_nfc_ultralight_start(const board_nfc_tag_t *expected, const uint8_t *key, size_t key_size);
bool board_nfc_ultralight_dictionary_start(const board_nfc_tag_t *expected);
/* Listen as the captured Type 2 identity. The first valid PWD_AUTH ends the
 * listener. The password is consumed once, before starting a separate read. */
bool board_nfc_ultralight_reader_start(const board_nfc_tag_t *tag, const uint8_t *dump, size_t size);
board_nfc_data_state_t board_nfc_ultralight_reader_status(void);
bool board_nfc_ultralight_reader_result(uint8_t password[4]);
board_nfc_ultralight_progress_t board_nfc_ultralight_progress(void);
board_nfc_data_state_t board_nfc_ultralight_status(unsigned *percent);
bool board_nfc_ultralight_result(board_nfc_tag_t *tag, uint8_t *dump, size_t capacity, size_t *size);
bool board_nfc_ultralight_write_start(
    const board_nfc_tag_t *source, const uint8_t *dump, size_t size, const uint8_t *key, size_t key_size);
bool board_nfc_type4_start(void);
bool board_nfc_content_start(const board_nfc_tag_t *expected, const nfc_content_request_t *request);
board_nfc_data_state_t board_nfc_type4_status(unsigned *percent);
bool board_nfc_type4_result(
    board_nfc_tag_t *tag, uint8_t *document, size_t capacity, size_t *size, nfc_passport_t *passport);

/* --- sub-GHz (CC1101) -----------------------------------------------------
 *
 * The 300-928 MHz radio on the same keyboard accessory as the NFC reader, which
 * is why this is gated the same way. Underneath is Flipper Zero's ported
 * sub-GHz stack (components/flipper_subghz); board_subghz.cpp owns the module's
 * power rail and its three-way antenna switch, and picks the path from the
 * frequency so an app cannot ask for one without the other.
 *
 * Unlike NFC, this runs on ITS OWN worker task: edges arrive from an RMT
 * capture at microsecond resolution and a decoder cannot be driven from an LVGL
 * timer. The app polls a mutex-protected list. See docs/apps/SUBGHZ.md. */

/* The modulations Flipper's preset tables cover; the values match
 * flipper_subghz_preset_t. OOK 650 kHz is what almost every gate remote uses. */
typedef enum {
    BOARD_SUBGHZ_OOK650 = 0,
    BOARD_SUBGHZ_OOK270,
    BOARD_SUBGHZ_FM238,
    BOARD_SUBGHZ_FM476,
} board_subghz_preset_t;

/* One decoded signal. `text` is the protocol's OWN rendering of what it found
 * -- key, serial, button, timing -- because every protocol lays those out
 * differently and reshaping them into columns of ours would be inventing a
 * structure they do not share. First line summarises; the rest are details. */
typedef struct {
    char protocol[24];
    char text[192];
    uint8_t hash;        /* the decoder's own hash: identity of a repeat */
    uint32_t frequency;   /* Hz, as actually programmed */
    uint8_t preset;      /* board_subghz_preset_t */
    uint32_t age_ms;      /* how long ago this parcel was last heard.
                           * An AGE and not a timestamp on purpose: the board
                           * counts in esp_timer microseconds and the UI in LVGL
                           * ticks, and a difference between two clocks is a
                           * number that looks right until it does not. */
    uint16_t count;       /* how many times this parcel has repeated */
    uint32_t pulses;      /* runs captured for it; 0 if none were kept */
    bool rolling;     /* the frame carries a counter the receiver
                           * remembers, so a replay is refused by the gate
                           * itself. Recognised, but never re-sendable. */
    /* The signal as a `.sub` key file, serialised by the protocol itself at the
     * moment it decoded -- not when it is saved, because by then the decoder
     * describes a later parcel. Empty for a signal nothing decoded. */
    char sub[384];
} board_subghz_signal_t;

/* WHICH RADIO RECEIVES. The keyboard accessory's CC1101 whenever it is there;
 * without it, the LR2021 on the boards that carry one (V1's TFT SKU, V2),
 * receiving from its raw I/Q (docs/apps/SUBGHZ.md §8): AM presets about
 * +/-40 kHz around the tuned frequency instead of the CC1101's 650 kHz, FM ones
 * about +/-100 kHz, and Meshtastic paused while the app listens or analyses. */
typedef enum {
    BOARD_SUBGHZ_RADIO_NONE = 0,
    BOARD_SUBGHZ_RADIO_CC1101,
    BOARD_SUBGHZ_RADIO_LR2021,
    /* V1's SX1262: OOK sliced from its RSSI, polled by the P4, and sent as a
     * carrier keyed over SPI (SUBGHZ §8.5); FM from the signs of its I and Q
     * (§8.6), received only. Meshtastic pauses meanwhile. */
    BOARD_SUBGHZ_RADIO_SX1262,
} board_subghz_radio_t;
board_subghz_radio_t board_subghz_radio(void);
/* True when board_subghz_transmit() can send: any radio here. */
bool board_subghz_can_transmit(void);

/* Power the module, point the antenna switch at the band, and start listening.
 * Pair with board_subghz_stop(). */
bool board_subghz_start(uint32_t frequency_hz, uint8_t preset);
void board_subghz_stop(void);
bool board_subghz_running(void);

/* The frequency actually programmed, which the synthesiser quantises. */
uint32_t board_subghz_frequency(void);

/* Received signal strength in dBm; -127 when not listening. */
float board_subghz_rssi(void);

/* Copy up to `max` decoded signals, newest first. Returns how many. */
uint8_t board_subghz_signals(board_subghz_signal_t *out, uint8_t max);

/* True for the protocol families whose frame carries a counter the receiver
 * remembers. Exposed because a signal read back from a file has only its
 * protocol name, and the answer must be the same as the live one's. */
bool board_subghz_protocol_is_rolling(const char *protocol);

/* --- `.sub` files, Flipper's own format ------------------------------------
 *
 * These interchange with a real Flipper in both directions: a signal saved here
 * opens there, and a file copied from there transmits here -- including a key
 * file, which is re-encoded by the protocol rather than replayed as timings. */

/* Rebuild a decoded signal's frame from its key, with the protocol's own
 * encoder -- cleaner than replaying captured edges, and the only way to send
 * something this device never heard. 0 when that family has no encoder. */
size_t board_subghz_encode(const board_subghz_signal_t *sig, int32_t *buf, size_t cap);

/* --- the frequency analyser ------------------------------------------------
 *
 * Sweeps the band plan, dwelling briefly on each frequency, and ranks what it
 * hears. It answers the question that comes before every other one in this app:
 * "which frequency is this remote on?" -- which a person otherwise has to
 * guess by trying the list by hand.
 *
 * Receiving stops while this runs: one radio, one job. */
typedef struct {
    uint32_t frequency;   /* Hz */
    float peak_dbm;    /* the strongest reading seen here */
    float floor_dbm;   /* this channel's measured floor before the hit */
    float hit_dbm;     /* latest hit, not the historical maximum */
    float rssi_dbm;    /* latest observation, including quiet readings */
    uint32_t hits;        /* how many sweeps found it above the floor */
    uint32_t samples;     /* distinct observations on this channel */
    uint32_t age_ms;      /* since the last hit */
    uint32_t sample_age_ms;
} board_subghz_peak_t;

bool board_subghz_analyse_start(void);
/* Assistant acquisition uses AM270 to reject adjacent-channel leakage. */
bool board_subghz_analyse_start_narrow(void);
/* Finish the idle-remote baseline and reject its observed ambient excursions. */
bool board_subghz_analyse_begin_search(void);
void board_subghz_analyse_stop(void);
bool board_subghz_analysing(void);

/* Peaks, strongest first. Returns how many were written. */
uint8_t board_subghz_analyse_peaks(board_subghz_peak_t *out, uint8_t max);

/* Where the sweep is right now, for the live readout. Any pointer may be
 * NULL. */
void board_subghz_analyse_state(
    uint32_t *frequency, float *rssi, uint16_t *index, uint16_t *total, uint32_t *sweeps);

/* --- the spectrum ------------------------------------------------------------
 *
 * The CC1101 as a swept receiver: a list of frequencies, each read for its RSSI
 * on every pass, folded into last / windowed maximum / learned floor
 * (components/spec_acc). Espectro's sub-GHz view. Nothing is decoded and
 * nothing is transmitted; receiving and the analyser stop while it runs.
 *
 * THE LIST IS THE CALLER'S, so one mechanism serves a fine span (433.05-434.79
 * at 25 kHz) and the extended panorama (281-361 / 378-481 / 749-962 MHz).
 * Each step is calibrated once at start and hopped
 * to on its stored calibration (CC1101 datasheet §28.2); the antenna path
 * follows the frequency and only moves when the band does.
 *
 * `chanbw` is the receive filter, MDMCFG4's top nibble (flipper_subghz.h);
 * `dwell_us` the wait between entering RX and reading; `row_sweeps` how many
 * sweeps one waterfall row folds together. */
#define BOARD_SPECTRUM_STEPS_MAX 576

typedef struct {
    bool running;
    uint16_t n;
    uint32_t sweeps;
    uint16_t rate_x10;     /* sweeps per second x10, measured on the device */
    uint16_t step_us;      /* what one step costs, measured */
    uint16_t peak;         /* the step with the highest windowed maximum */
    int8_t last[BOARD_SPECTRUM_STEPS_MAX];   /* dBm, -128 = no reading */
    int8_t max[BOARD_SPECTRUM_STEPS_MAX];
    int8_t floor[BOARD_SPECTRUM_STEPS_MAX];
} board_spectrum_snapshot_t;

bool board_subghz_spectrum_start(
    const uint32_t *freqs, uint16_t n, uint8_t chanbw, uint16_t dwell_us, uint8_t row_sweeps);
void board_subghz_spectrum_stop(void);
bool board_subghz_spectrum_running(void);

/* `win_rows` is the maximum's window, in waterfall rows. */
bool board_subghz_spectrum_read(board_spectrum_snapshot_t *out, uint16_t win_rows);

/* Up to `max_rows` waterfall rows, NEWEST FIRST, n bytes of dBm each. */
size_t board_subghz_spectrum_rows(int8_t *dst, size_t max_rows);

/* Write a signal. A decoded one becomes a key file (`sig->sub`), anything else
 * a RAW file of `pulses`. */
bool board_subghz_save(
    const char *path, const board_subghz_signal_t *sig, const int32_t *pulses, size_t count);

/* Read one back: header fields into `sig`, and the timings it implies into
 * `pulses` -- a RAW file's own, or the frame the protocol's encoder builds. */
bool board_subghz_load(
    const char *path, board_subghz_signal_t *sig, int32_t *pulses, size_t cap, size_t *count);
void board_subghz_clear(void);

/* The timings behind the newest decoded signal, so a recognised signal can be
 * saved and replayed verbatim. Returns how many runs were copied. */
size_t board_subghz_last_pulses(int32_t *buf, size_t cap);

/* Raw capture: record every run while listening, for signals no decoder knows.
 * Signed microseconds, positive while the carrier is on -- the .sub RAW
 * convention. */
bool board_subghz_record_start(void);
/* Use a previously measured quiet floor, e.g. the assistant's channel sweep.
 * This also works when the remote is already held down at RX start. */
bool board_subghz_record_start_with_floor(float floor_dbm);
void board_subghz_record_stop(void);
size_t board_subghz_record_len(void);
size_t board_subghz_record_take(int32_t *buf, size_t cap);

/* Replay a pulse list. Stops receiving for the duration and resumes after.
 *
 * TRANSMITTING IS REGULATED. The app asks before every shot and the band
 * follows the antenna switch; nothing in this layer transmits on its own. */
bool board_subghz_transmit(uint32_t frequency_hz, uint8_t preset, const int32_t *pulses, size_t count);

/* --- verified restoration -------------------------------------------------
 * NTAG213/215/216 restore only user pages, matching GET_VERSION first.
 * NFC-V requires matching reported geometry and four-byte blocks. Classic Mini/1K/4K
 * restore only valid data blocks with known keys, never block 0 or trailers.
 * Every written block is read back; partial results are explicit. */
typedef enum {
    BOARD_NFC_WR_IDLE = 0,
    BOARD_NFC_WR_WAIT,      /* field on, waiting for a tag                */
    BOARD_NFC_WR_WRITING,   /* a compatible tag is in the field          */
    BOARD_NFC_WR_DONE,
    BOARD_NFC_WR_MISMATCH,  /* a tag arrived but of the wrong type       */
    BOARD_NFC_WR_LOCKED,    /* the tag NAK'd the write: write-protected  */
    BOARD_NFC_WR_ERROR,
    BOARD_NFC_WR_PARTIAL, /* only some requested data was verified */
} board_nfc_wr_state_t;

/* Copy a validated dump and its geometry/validity metadata. Reject unknown
 * layouts and oversized or incomplete Type-2/NFC-V dumps before starting. */
bool board_nfc_write_start(const board_nfc_tag_t *tag, const uint8_t *data, size_t len);

/* Where the write has got to; `pct` (0..100) is filled when non-NULL. */
board_nfc_wr_state_t board_nfc_write_status(int *pct);
/* A NULL modified image reads data blocks from the original card. */
bool board_nfc_classic_sync_start(
    const board_nfc_tag_t *tag, const uint8_t *baseline, const uint8_t *modified, size_t length);
bool board_nfc_classic_sync_result(uint8_t *data, size_t length);

/* --- emulation -----------------------------------------------------------
 * NFC-A UID/ATQA/SAK, with memory only for a complete identified NTAG21x dump.
 * Other NFC-A cards answer anticollision only. Runs on the board task. */
typedef enum {
    BOARD_NFC_EMU_IDLE = 0,
    BOARD_NFC_EMU_WAIT,     /* emitting, no reader yet          */
    BOARD_NFC_EMU_ACTIVE,   /* a reader is talking to us        */
    BOARD_NFC_EMU_ERROR,
} board_nfc_emu_state_t;

/* Begin emulating `tag` (its UID/ATQA/SAK) with `data` as the Type-2 memory.
 * False if there is no chip or the tag is not NFC-A. */
bool board_nfc_classic_emulation_available(void);
bool board_nfc_desfire_emulate_start(const board_nfc_tag_t *tag, const uint8_t *data, size_t length,
    const nfc_desfire_key_t *keys, size_t key_count);
bool board_nfc_emulate_start(const board_nfc_tag_t *tag, const uint8_t *data, size_t len);

/* The NFC task calls completion once after a successful start, with data
 * only if data blocks changed. The caller owns context until completion. */
typedef void (*board_nfc_classic_snapshot_cb)(const uint8_t *data, size_t length, void *context);
bool board_nfc_emulate_classic_saved(const board_nfc_tag_t *tag, const uint8_t *data, size_t len,
    board_nfc_classic_snapshot_cb completion, void *context);
board_nfc_emu_state_t board_nfc_emulate_status(void);

/* --- MIFARE Classic: Flipper's transport + Crypto1 + a key dictionary --------
 *
 * A Classic's data is enciphered under a per-sector key, and the ST25R3916 has
 * no Crypto1. This tries a dictionary of keys against each sector on Flipper
 * Zero's ported transport + software cipher (components/flipper_nfc): whatever a
 * key opens, it reads. Runs on the board's NFC task like the others; the app
 * hands over the key list and polls progress, then pulls the result. The task
 * hands the chip from RFAL to Flipper for the read and back again.
 *
 * Mini, 1K and 4K use their detected memory layout; buffers cover 256 blocks.
 * What was tried on hardware: docs/internal/CHECKS.md. */
typedef enum {
    BOARD_NFC_MFC_IDLE = 0,
    BOARD_NFC_MFC_WAIT,     /* field on, waiting for a card to be presented */
    BOARD_NFC_MFC_RUNNING,  /* trying keys against the sectors             */
    BOARD_NFC_MFC_DONE,
    BOARD_NFC_MFC_NOCARD,   /* not a Classic, or it left mid-attack         */
    BOARD_NFC_MFC_ERROR,
    BOARD_NFC_MFC_UNSUPPORTED, /* the detected layout exceeds the output capacity */
} board_nfc_mfc_state_t;

typedef struct {
    board_nfc_mfc_state_t state;
    uint8_t phase;          /* dictionary, collection, calculation, verification, done */
    uint16_t nonces, recovered;
    bool external_required;
    uint8_t sectors;       /* how many the card has (16 for 1K)           */
    uint8_t cur_sector;    /* the one being worked                        */
    uint8_t opened;        /* sectors opened so far                       */
    uint16_t key_index;     /* dictionary position, for a progress bar     */
    uint16_t key_count;     /* dictionary size                             */
} board_nfc_mfc_progress_t;
bool board_nfc_mfc_recover_start(
    const board_nfc_tag_t *tag, const uint8_t *dump, size_t len, const uint8_t *keys, uint16_t nkeys);

/* Start a dictionary read. `keys` is `nkeys` packed 6-byte keys; it is copied,
 * so the caller may free it after. False if a task is already running or there
 * is no chip. */
bool board_nfc_mfc_start(const uint8_t *keys, uint16_t nkeys);
bool board_nfc_mfc_read_selected(const board_nfc_tag_t *tag, const uint8_t *keys, uint16_t nkeys);

board_nfc_mfc_progress_t board_nfc_mfc_progress(void);

/* The result, valid once progress().state == DONE. `dump` receives
 * the physical dump (320/1024/4096 bytes), unread blocks left as zero; `key_a`/`key_b`
 * receive sectors*6 bytes, the key that opened each sector or zero; `found_a`/
 * `found_b` are per-sector key bitmaps; `valid_blocks` records blocks actually
 * read. Any output pointer may be NULL.
 * `tag` receives the identity and geometry of the card actually read.
 * Returns the sector count (5/16/40). */
uint8_t board_nfc_mfc_result(uint8_t *dump, size_t dump_cap, uint8_t *key_a, uint8_t *key_b,
    uint64_t *found_a, uint64_t *found_b, uint64_t *valid_blocks, board_nfc_tag_t *tag);

/* --- the keyboard accessory (base board only) ----------------------------
 *
 * A QWERTY matrix (TCA8418), a backlight (an SY7200A driven as PWM), three
 * indicator LEDs behind an XL9555, and three radios that share the board and
 * are not ours to care about here.
 *
 * PRESENCE IS A GPIO, NOT A GUESS. The accessory pulls the TCA8418's interrupt
 * line up with a resistor of its own, and the mainboard pulls the same pin down
 * internally -- so the line reads HIGH only when something is plugged into it.
 * That is the driver's own documented arrangement and it is what makes hot-plug
 * possible at all; `board_info_t.has_keyboard` is the answer as of the last
 * plug or pull, and this is the raw line now (low also while a key is unread). */
bool board_keyboard_attached(void);

/* HOT PLUG, BOTH WAYS -- call it once a second (the OS tick does). Brings an
 * accessory up when the line has read high on two calls in a row, and tears it
 * down (radios stopped, chips released) when the line is low and the key
 * matrix has stopped answering on I2C three times running -- the driver's
 * ready flags never clear on their own, measured on V1. Returns whether it is
 * there now. Cheap while nothing changes: a GPIO read. */
bool board_keyboard_probe(void);

/* PRESENCE FOR GATING -- stable while typing, unlike board_keyboard_attached().
 * The attach GPIO doubles as the TCA8418's active-low interrupt, so a pending
 * key pulls it down and a raw read says "gone" for as long as the key is
 * unread. Anything that shows or hides a keyboard-gated app (the Home grid,
 * the app-open guard) asks this instead: the key matrix's ready flag, which
 * board_keyboard_probe() sets on a plug-in and clears on a pull. */
bool board_keyboard_present(void);

/* The keyboard's own backlight, 0..100. It is a PWM on the SY7200A's enable
 * pin, not an on/off line, so this is a real brightness and not a switch.
 * Setting it is a no-op with nothing attached. */
esp_err_t board_set_keyboard_backlight(uint8_t percent);
int board_keyboard_backlight(void);   /* -1 with no keyboard */

/* The three indicator LEDs along the top of the accessory, on/off only --
 * they hang off the XL9555's GPIO, and there is no PWM behind them. */
bool board_set_keyboard_led(int index, bool on);   /* index 0..2 */

/* WHAT EACH OF THE ACCESSORY'S RADIOS IS DOING, for the indicator LEDs.
 *
 * Pulled, not pushed: os_kbdled asks every few tens of ms from its own task.
 * Each radio already keeps this state for its own reasons, so a getter costs a
 * couple of loads and none of the drivers has to know the LEDs exist.
 *
 * `events` is a free-running count of the things worth a wink -- a tag read, a
 * signal decoded. The reader keeps the last value it saw and compares; it is
 * never reset, so nothing is lost between two polls. NULL is allowed.
 *
 * TRANSMITTING is the state the LEDs are really for: a replay or an emulated
 * card is the device putting RF into the room, and that should be visible from
 * across it. */
typedef enum {
    BOARD_RADIO_IDLE = 0,
    BOARD_RADIO_LISTENING,
    BOARD_RADIO_TRANSMITTING,
} board_radio_state_t;

board_radio_state_t board_nfc_activity(uint32_t *events);     /* ST25R3916 */
board_radio_state_t board_subghz_activity(uint32_t *events);  /* CC1101    */
board_radio_state_t board_nrf_activity(uint32_t *events);     /* nRF24     */

/* The modifiers the LEDs can show. Caps latches; Fn and Alt are HELD, so they
 * read as down exactly while the key is. Tracked by board_read_key() as the
 * events go past -- the matrix itself has no notion of state. */
#define BOARD_MOD_CAPS 0x01u
#define BOARD_MOD_FN   0x02u
#define BOARD_MOD_ALT  0x04u
uint8_t board_keyboard_modifiers(void);

/* --- what the key matrix says --------------------------------------------
 *
 * ONE EVENT AT A TIME, PULLED. The TCA8418 keeps a ten-deep FIFO and its
 * interrupt line is shared with presence detection, so this is polled rather
 * than driven by an ISR -- at the UI tick, which is faster than anybody types.
 *
 * THE MODIFIERS ARE RESOLVED HERE. Shift, Caps and Fn are keys on this matrix
 * like any other, and every caller would otherwise keep its own copy of that
 * state and get it subtly wrong. `ch` is the character that was actually
 * typed, already cased and already through the Fn layer; BOARD_KEY_CHAR is the
 * only kind that sets it. */
typedef enum {
    BOARD_KEY_NONE = 0,
    BOARD_KEY_CHAR,          /* `ch` is the character                        */
    BOARD_KEY_ESC,
    BOARD_KEY_BACKSPACE,
    BOARD_KEY_ENTER,
    BOARD_KEY_TAB,
    BOARD_KEY_UP,
    BOARD_KEY_DOWN,
    BOARD_KEY_LEFT,
    BOARD_KEY_RIGHT,
    /* Modifiers are reported too -- an app may want to know -- but their state
     * is already applied to `ch` by the time it arrives. */
    BOARD_KEY_CAPS,
    BOARD_KEY_SHIFT,
    BOARD_KEY_CTRL,
    BOARD_KEY_ALT,
    BOARD_KEY_FN,
    /* The two keys that are this keyboard's own. LILYGO's driver calls them
     * Meta and Record; on the physical board they are the logo key and the one
     * with a microphone printed on it. */
    BOARD_KEY_LOGO,
    BOARD_KEY_RECORD,
    BOARD_KEY_F1,
    BOARD_KEY_F2,
    BOARD_KEY_F3,
    BOARD_KEY_F4,
    BOARD_KEY_F5,
    BOARD_KEY_F6,
    BOARD_KEY_F7,
    BOARD_KEY_F8,
    BOARD_KEY_F9,
    BOARD_KEY_F10,
    BOARD_KEY_F11,
} board_key_t;

typedef struct {
    board_key_t key;
    char ch;      /* BOARD_KEY_CHAR only; '\0' otherwise */
    bool down;    /* false is the release                 */
} board_key_event_t;

/* Take one event off the matrix. False when there is nothing waiting, which is
 * almost always -- it costs one I2C register read. */
bool board_read_key(board_key_event_t *out);

/* Battery charge percentage, or -1 if unavailable. */
int board_battery_percent(void);

typedef struct {
    bool present;       /* a battery is detected                              */
    int percent;       /* state of charge %, -1 if unavailable               */
    int health;        /* state of health %, -1 if unavailable               */
    int cycles;        /* charge cycle count, -1 if unavailable              */
    bool charging;      /* current is flowing INTO the battery                */
    bool external;      /* running on external power — true while charging AND */
                        /* while sitting full on a cable, which `charging` is  */
                        /* not. The UI wants this one.                        */
    bool full;          /* fully charged                                      */
    int minutes_left;  /* time-to-full when charging, else time-to-empty;    */
                        /* -1 if the gauge can't estimate it yet              */

    /* WHAT IT IS DOING RIGHT NOW, which is the half a percentage cannot say.
     * All of these move while somebody is looking at them, and on this device
     * that is the point: switching a radio on moves `current_ma` by a couple
     * of hundred, and no other screen can show what a feature costs.
     *
     * `current_ma` IS A MAGNITUDE, NOT A SIGNED READING. The V1 gauge's own
     * register is signed and the two sources disagree about which way -- TI's
     * datasheet says negative is discharge, cpp_bus_driver's header says
     * discharge is usually positive -- so the direction is taken from the
     * status flags, which are unambiguous, and this carries the size. Nobody
     * downstream has to know which convention the part uses.
     *
     * -1 where the gauge could not answer. Temperature gets a flag of its own
     * rather than a sentinel, because a negative reading is a real one. */
    int current_ma;    /* magnitude of the pack current; `charging` says way  */
    int power_mw;      /* voltage times current, likewise unsigned            */
    int voltage_mv;    /* pack terminal voltage                               */
    bool has_temp;
    int temp_c10;      /* tenths of a degree Celsius                          */
    int capacity_mah;  /* charge left; estimated from SOC/SOH on AXP517        */
    int full_mah;      /* current full capacity; nominal times SOH on AXP517  */
    int design_mah;    /* what it held when it was new                        */
} board_battery_t;

/* Read cached battery data (BQ27220 on V1, AXP517 on V2/AIR). Returns false if
 * readings are unavailable. The first boot call starts a polling task; later
 * calls do not touch I2C. AXP517 temperature is the pack NTC, V1's is the gauge
 * die. AXP517 capacity and time are nominal/SOH/current estimates; V2's
 * external-pack capacity is unknown. Optional unavailable fields retain -1.
 * Returns TRUE with present=false and external=true when the device is
 * running on the cable alone -- no pack, or the battery switch off, which the
 * gauge's own BATTPRES does not see (board.cpp) -- and none of the pack fields
 * mean anything then.
 *
 * The states, which the status bar draws apart:
 *   !present                        on the cable, no battery connected
 *   external && charging            current is going in
 *   external && full                on a cable, nothing left to put in
 *   external && !charging && !full  on a cable, charging paused (or V1's
 *                                   settling after a switch/plug, board.cpp)
 *   !external                       running on the battery */
bool board_battery_read(board_battery_t *out);

/* ---- Display / input primitives used by the UI layer (os_ui) ---- */

/* Bits per pixel of the panel framebuffer (16 = RGB565, 24 = RGB888). */
int board_screen_bpp(void);

/* True once the panel + backlight are initialized. */
bool board_screen_ready(void);

/* Push a rectangle of pixels to the panel. [x1,y1] inclusive, [x2,y2] exclusive
 * (LVGL-style). Returns false if the transfer wasn't started (caller should then
 * signal flush-ready itself). */
bool board_screen_flush(int x1, int y1, int x2, int y2, const void *pixels);

/* Ramp the backlight / brightness up (call once after init). */
void board_backlight_on(void);

/* Read one touch point. Returns true and sets *x,*y when a finger is down. */
bool board_touch_read(int *x, int *y);

/* One finger of a multi-touch read. `id` is the controller's contact slot,
 * never 0, and stays the same for as long as that finger stays down. */
typedef struct {
    uint8_t id;
    int x, y;
} board_touch_point_t;

/* Read up to `max` fingers into `pts`; returns how many are down.
 *
 * The full report, so it costs more on the bus than board_touch_read() (58
 * bytes against 8 on the HI8561): for screens that want gestures, not the
 * default. A finger missing from one read keeps its last position for the same
 * short grace a single press gets, so a dropped sample is not a lift. */
int board_touch_read_multi(board_touch_point_t *pts, int max);

/* One motion sample: accelerometer, gyroscope and magnetometer in ONE
 * right-handed frame -- the accelerometer's own -- on every board. What lines
 * the three parts up is board.cpp's business and nobody else's; svc_motion
 * fuses them without knowing which board it is on.
 *
 * Returns false when there is no IMU, it is asleep (see board_imu_sleep), or
 * this call produced no new accelerometer sample. The magnetometer runs slower
 * than anyone polls, so between its samples the last one is repeated with
 * `mag_fresh` false. */
typedef struct {
    int64_t t_us;          /* esp_timer time of the read */
    float accel_g[3];    /* specific force: +1 g along "up" when still */
    float gyro_dps[3];   /* right-handed, deg/s */
    float mag_ut[3];     /* RAW (uncalibrated) field, uT */
    bool gyro_valid;
    bool mag_valid;     /* mag_ut holds a reading */
    bool mag_fresh;     /* ...taken since the previous call */
} board_motion_t;

bool board_read_motion(board_motion_t *out);

/* Audio output volume 0..100, mapped to the ES8311 DAC gain (base board).
 * Persists nothing itself — os_audio owns the value. */
esp_err_t board_set_volume(uint8_t percent);

/* True if the audio codec is present/initialized (ES8311 on base). */
bool board_audio_ready(void);

/* ---- Speaker playback (ES8311 over I2S) ----
 * Reconfigure the codec clock for `sample_rate` and open the I2S channel.
 * PCM must be 16-bit stereo interleaved (callers upmix mono themselves). */
bool board_audio_play_start(uint32_t sample_rate);
/* Write PCM; blocks until queued. Returns bytes actually written. */
size_t board_audio_play_write(const void *pcm, size_t bytes);

/* True while a playback stream is open. There is one codec: opening it again
 * retunes and re-enables the channel under whoever had it. */
bool board_audio_play_open(void);
/* Close the I2S channel (silences the speaker). */
void board_audio_play_stop(void);

/* ---- Microphone capture (ES8311 ADC over the same I2S channel) ----
 * Capture and playback share one channel, so don't run both at once.
 * Samples come back as 16-bit stereo interleaved. */
bool board_audio_rec_start(uint32_t sample_rate);
size_t board_audio_rec_read(void *pcm, size_t bytes);
void board_audio_rec_stop(void);

/* ---- Haptics (AW86224 LRA driver) ----
 * The board driver loads a waveform library at boot, so playback is just
 * "play preset N at gain G". Available on V1, V2 and AIR after driver init. */
typedef enum {
    BOARD_HAPTIC_TICK = 0,   /* keystroke: shortest, lightest */
    BOARD_HAPTIC_CLICK,      /* deliberate action            */
    BOARD_HAPTIC_ALERT,      /* notification: longer buzz    */
} board_haptic_t;

bool board_haptic_available(void);
/* gain 0-255 scales the effect; returns false if the actuator is unavailable. */
bool board_haptic_play(board_haptic_t effect, uint8_t gain);

/* Pulse the Ethernet PHY (IP101) reset via the XL9535 expander (base board).
 * The PHY reset is not a plain GPIO, so esp_eth can't auto-reset it. Returns
 * false if unavailable. */
bool board_eth_reset(void);

/* ---- Radio power ----
 *
 * AIRPLANE MODE HAS TO REACH THE HARDWARE. A preference alone would leave
 * every transmitter powered, and only change whether our own code chooses to
 * talk to them: a mode that looks like airplane mode to a reader of the
 * settings screen and not to a radio.
 *
 * TWO CHIPS, ONE NAME. The base board's co-processor is an ESP32-C6 and the
 * AIR's is an ESP32-C5 — `SetEsp32c6PowerEnabled` and `SetEsp32c5PowerEnabled`
 * in the driver — which is exactly the difference this layer exists to absorb.
 *
 * `on == false` cuts the rail. Everything the co-processor was doing stops, and
 * whoever turns it back on is starting a chip from cold: it reboots, and the
 * link has to be brought up again. That is the honest cost of the mode. */
bool board_coproc_power(bool on);

/* LoRa to sleep and back. Its configuration survives — the driver documents the
 * SX1262's sleep as warm, keeping the RF settings — so this is cheap both ways,
 * unlike the co-processor above. Returns false where there is no LoRa. */
bool board_lora_sleep(bool sleep);

/* --- LoRa, for Meshtastic (M2) ---------------------------------------------
 *
 * V1 probes its radio on demand; InitSx1262() sits outside the driver's Init()
 * chain. V2 and the AIR initialize their soldered LR2021 during driver Init().
 * All leave the radio asleep until Meshtastic asks to configure and receive.
 *
 * WHICH CHIP IS FITTED IS A QUESTION, NOT AN ASSUMPTION. The base board ships
 * with an SX1262 and is also sold with an LR2021 (TFT SKU H753-01-B); the driver refuses
 * to initialise one while the other is ready. board_lora_kind() answers with
 * what actually came up, and every screen that mentions the radio should say
 * that rather than the part number we expected.
 *
 * RECEIVING IS THE FIRST MILESTONE, AND DELIBERATELY SO. After the GNSS -- days
 * spent above a radio whose antenna was the fault -- the honest order is to
 * prove the chain can hear real traffic before trusting anything built on top
 * of it, and before transmitting anything at all. */
typedef enum {
    BOARD_LORA_NONE = 0,
    BOARD_LORA_SX1262,
    BOARD_LORA_LR2021,
} board_lora_kind_t;

/* What the radio is asked to be. Frequency in Hz because the values that matter
 * are not round -- SFNarrow sits on 869.61875 MHz. */
typedef struct {
    uint32_t freq_hz;
    uint32_t bandwidth_hz;   /* 62500, 125000, 250000, 500000 */
    uint8_t spread_factor;  /* 7..12  */
    uint8_t coding_rate;    /* 5..8, meaning 4/5 .. 4/8 */
    int8_t tx_power_dbm;   /* asked for; the PA clamps -- see board_lora_max_power_dbm */
    uint16_t preamble_len;
    uint8_t sync_word;      /* 0x2B for Meshtastic, NOT LoRaWAN's 0x34 */
    bool boosted_rx;
} board_lora_cfg_t;

typedef struct {
    int rssi_dbm;
    float snr_db;
    int signal_rssi_dbm;
    uint8_t activity_len; /* received LoRa payload length, including CRC failures */
    /* The receiver's AGC step during the packet, G1 (least gain, the strongest
     * signals) to G13 (most); 0 where the radio does not report it (SX1262).
     * A weak packet at a low step means something else on the air was strong
     * enough to turn the gain down: a nearby transmitter desensing this one. */
    uint8_t agc_step;
} board_lora_rx_info_t;

/* Power the radio up and find out what it is. Safe to call more than once;
 * returns BOARD_LORA_NONE where there is no radio or it would not start. */
board_lora_kind_t board_lora_start(void);
board_lora_kind_t board_lora_kind(void);
/* Declared RF module ranges, not the transceiver silicon's tuning range.
 * EU_433 and EU_868 remain user-selectable on SX1262 and LR2021; chip detection
 * cannot identify the fitted sub-GHz RF module or antenna. The user is
 * responsible for choosing a supported band. V1 LR2021 shares its sub-GHz / 2.4
 * GHz RF path and its internal/MMCX1 switch: 2.4 GHz is offered on either
 * antenna, capped at 5 dBm, and the internal one may be tuned for sub-GHz only.
 * V2 LR2021 uses dedicated MMCX2 for 2.4 GHz; the AIR's LR2021 takes 2.4 GHz
 * through the HF RF-switch DIOs its driver configures, like V2's. */
void board_lora_stop(void);

/* Apply a configuration and go back to listening. Idempotent, and it must not
 * be assumed cheap: it reconfigures the modem and restarts receive. */
bool board_lora_configure(const board_lora_cfg_t *cfg);

/* ONE TASK SERVICES THE RADIO, WOKEN BY ITS INTERRUPT.
 *
 * board_lora_irq_attach() connects the radio's event line to `fn`, which runs
 * in INTERRUPT CONTEXT and may only notify (vTaskNotifyGiveFromISR and the
 * like). It returns false where the line cannot be used; the caller then polls.
 * Passing NULL detaches. The line is GPIO 5 on every board, but not the same
 * signal: V2/AIR's radio drives it directly, V1's comes through the XL9535's
 * INT, which also fires for touch, IMU, RTC and C6 changes (see board.cpp).
 *
 * board_lora_service() handles at most one event and returns: a received
 * payload's length (0 if none), the end of a transmit in `*tx`, and channel
 * activity in `info->activity_len`. Call it again until it reports nothing --
 * notifications coalesce, so one wake can hide several events. With the IRQ
 * attached and `full` false it returns at once, without touching the radio,
 * when the line is quiet; call it with `full` true about once a second anyway,
 * which also runs the receive watchdog and catches a lost edge. Not from the UI
 * task: on V1 even the quiet check is an I2C read.
 *
 * board_lora_tx_start() loads a frame and enters transmit, then returns; the
 * outcome arrives through board_lora_service(). Configuring, sleeping or
 * stopping the radio abandons a transmit in flight, and no outcome is reported
 * for it, so the caller keeps its own deadline. One transmit at a time. */
typedef void (*board_lora_irq_fn)(void *arg);
bool board_lora_irq_attach(board_lora_irq_fn fn, void *arg);

typedef enum {
    BOARD_LORA_TX_NONE = 0,   /* not transmitting, or nothing to report */
    BOARD_LORA_TX_PENDING,
    BOARD_LORA_TX_DONE,
    BOARD_LORA_TX_FAILED,     /* chip timeout, or no event by the deadline */
} board_lora_tx_t;

/* Nonblocking CAD/LBT. Poll the same frame until STARTED, BUSY or FAULT.
 * A clear CAD verdict and TX start share one lock; WAIT holds no bus lock. */
typedef enum {
    BOARD_LORA_ACCESS_WAIT,
    BOARD_LORA_ACCESS_BUSY,
    BOARD_LORA_ACCESS_STARTED,
    BOARD_LORA_ACCESS_FAULT
} board_lora_access_t;
board_lora_access_t board_lora_tx_access(const uint8_t *buf, size_t len, uint32_t timeout_ms);
void board_lora_access_cancel(void);

bool board_lora_tx_start(const uint8_t *buf, size_t len, uint32_t timeout_ms);
size_t board_lora_service(
    uint8_t *buf, size_t cap, board_lora_rx_info_t *info, board_lora_tx_t *tx, bool full);

/* How many times the receive poll found the radio out of receive and put it
 * back. Should stay 0; anything else is a lost command or a chip fault. */
uint32_t board_lora_rx_rearms(void);

/* THE CEILING THE FITTED PA ACTUALLY REACHES, which is not what a community
 * configuration may ask for. The SX1262 and the LR2021 (above 700 MHz; LILYGO's
 * PA table stops at 20 below it) both stop at +22 dBm, so
 * a config asking for the 27 that the 869.4-869.65 sub-band legally permits
 * transmits 22 -- and has to say so instead of displaying a number it does not
 * emit. */
int8_t board_lora_max_power_dbm(void);

/* Airtime, in milliseconds, that a packet of `len` bytes would occupy under
 * `cfg`. From the radio driver's own model rather than an estimate of ours,
 * because the 10% duty cycle on this sub-band is a real budget. */
uint32_t board_lora_airtime_ms(const board_lora_cfg_t *cfg, size_t len);

/* --- the LoRa radio as a swept receiver (LR2021) ---------------------------
 *
 * The CC1101 spectrum's contract (board_subghz_spectrum_*, same snapshot, same
 * spec_acc), on the LR2021: FSK receive, its instantaneous RSSI per step. It
 * covers what the keyboard's radios do not -- 150-960 MHz in one run and
 * 2.4 GHz in dBm -- and works with no accessory at all. Measured on V1
 * (docs/apps/ESPECTRO.md §8): ~500 us a step, and a reading taken
 * before the filter settles comes back INVALID, never as the previous step's,
 * so the sweep retries a step until it reads rather than guessing a dwell.
 *
 * MESHTASTIC'S RADIO IS LENT, NOT SHARED. While a sweep runs the chip is the
 * spectrum's: board_lora_service() reports nothing, board_lora_tx_start()
 * refuses, and a configuration or sleep asked for meanwhile is remembered and
 * applied when the sweep stops, which also puts Meshtastic's own
 * configuration back and starts it receiving. A transmit in flight is let
 * finish before the radio changes hands.
 *
 * `freqs` must stay on one receive path: all below 1.5 GHz or all above.
 * `rbw_hz` is the receive filter, rounded up to one the chip has. */
bool board_lora_spectrum_available(void);
/* True where board_lora_spectrum_start() runs: every LR2021, and V1's SX1262
 * (GFSK filters up to 467 kHz, 150-960 MHz specified and 100-1300 MHz
 * measured, ESPECTRO §8.6). board_lora_spectrum_available() stays the LR2021's
 * whole toolset: 2.4 GHz and occupancy, which the SX1262 has none of. */
bool board_lora_sweep_available(void);
bool board_lora_spectrum_start(
    const uint32_t *freqs, uint16_t n, uint32_t rbw_hz, uint16_t dwell_us, uint8_t row_sweeps);
void board_lora_spectrum_stop(void);
bool board_lora_spectrum_running(void);
bool board_lora_spectrum_read(board_spectrum_snapshot_t *out, uint16_t win_rows);
size_t board_lora_spectrum_rows(int8_t *dst, size_t max_rows);
/* True while the radio is lent to a sweep. */
bool board_lora_lent(void);
/* True when Meshtastic had the radio configured as the sweep took it: what the
 * screen says is paused. */
bool board_lora_lent_from_mesh(void);
/* True while the radio is lent to a background borrower (ADS-B). */
bool board_lora_lent_to_background(void);
/* THE APP ON SCREEN COMES FIRST. While reserved, a background borrower gives
 * the LR2021 back and does not take it again; it resumes a moment after the
 * reservation ends. The shell sets this from the owner registry (os_svc.h). */
void board_lora_reserve(bool on);
/* A bounded service session retains the radio after its app closes. This
 * independent hold yields background borrowers; foreground tools still win. */
void board_lora_session_reserve(bool on);

/* --- the LoRa chip's zoom ---------------------------------------------------
 *
 * A narrow window around one frequency. The LR2021 transforms it itself: a
 * program for its internal CPU (lr2021-re's, in its Patch RAM) captures the
 * raw baseband and returns 256 bins of power, so the P4 only reads them back
 * and sleeps while the chip computes. V1's SX1262 gives the signs of its
 * baseband and the P4 does the transform (board_lora_fft.cpp; ESPECTRO §9).
 * `rate_hz` is the sample rate and so the span: 250,000 (±125 kHz, bins of
 * 977 Hz) or 125,000 (±62.5 kHz). Only `passband_hz` around the centre is
 * inside the chip's filter; the rest of the span is its roll-off.
 *
 * Bins are relative power in half-dB steps (0..255), not dBm: the FFT has no
 * calibration. Display order -- lowest frequency first, the centre at bin 128.
 * A row is the strongest of a few FFTs, so a short burst survives; `avg` is
 * their mean, for a trace. Retuning clears the rows and moves `gen` on.
 *
 * Meshtastic's radio is lent while this runs, as for a sweep. The ring holds
 * 640 rows (160 KB of PSRAM): an upright waterfall at one pixel a row. */
#define BOARD_LORA_FFT_BINS 256
#define BOARD_LORA_FFT_ROWS 640
typedef struct {
    bool running;        /* tuned and producing rows */
    uint32_t centre_hz;
    uint32_t rate_hz;
    uint32_t passband_hz;    /* ± this much around the centre is inside the filter */
    uint16_t fps_x10;        /* FFTs a second, x10 */
    uint32_t rows;           /* rows since the last tune */
    uint32_t gen;            /* tunes since start */
    uint8_t avg[BOARD_LORA_FFT_BINS];
} board_lora_fft_info_t;
bool board_lora_fft_available(void);
bool board_lora_fft_start(uint32_t centre_hz, uint32_t rate_hz);
/* Move the window; false when not running or the rate is not one of the two. */
bool board_lora_fft_tune(uint32_t centre_hz, uint32_t rate_hz);
void board_lora_fft_stop(void);
bool board_lora_fft_running(void);
bool board_lora_fft_read(board_lora_fft_info_t *out);
/* The newest rows first, BOARD_LORA_FFT_BINS bytes each; how many were copied. */
size_t board_lora_fft_rows(uint8_t *dst, size_t max_rows);

/* --- ADS-B on the LoRa radio: 1090 MHz ----------------------------------------
 *
 * ON THE LR2021, THROUGH THE OOK PACKET ENGINE.
 *
 * 1090 MHz is outside both of the LR2021's datasheet bands, and its raw I/Q
 * stops at 250 kS/s -- an eighth of what Mode S needs. Its OOK modem is what
 * reaches it: the LF path tunes there (lr2021-sdr measured 100-1480 MHz), the
 * modem runs at 2 Mchip/s, and its preamble detector is handed the Mode S
 * preamble as a 16-chip pattern. Every detection is a 30-byte packet of
 * chips; the frame starts a few chips in (adsb_from_chips() finds it).
 * Measured on V1 in Madrid: CRC-clean DF17s through the external
 * antenna at -64..-102 dBm, fixed gain G13 well ahead of the AGC
 * (docs/apps/TRAFFIC.md §8.2).
 *
 * V1'S SX1262 RECEIVES IT TOO, another way (board_sx1262_adsb.cpp): a program
 * in the radio's own CPU samples RSSI every 0.75 us through its 1 MHz filter,
 * and a decoder on the P4 fits Mode S bits to the filter's measured response
 * (antirez/sx1262-adsb, vendored). There the sink gets each word the decoder's
 * CRC accepted, written as the chips the LR2021 would have produced -- 13
 * chips in, two a bit -- so the decoder above it is the same for both radios.
 * Those arrive seconds after the reply, not milliseconds: the decoder runs on
 * idle cycles. Its self-test passes on V1; aircraft are owed (TRAFFIC §8.7).
 *
 * Meshtastic's radio is LENT for as long as this listens, as for a spectrum
 * sweep, and given back on stop. It borrows as a BACKGROUND job: an app that
 * takes the radio makes it give the radio back and wait, and it listens again
 * once the radio is free -- running() stays true throughout, listening() says
 * whether it holds the radio now. On the LR2021 the sink runs on the
 * receiver's own task (core 1) with the packets the LR2021's CPU let through
 * (adsb_chip.h): only those the decoder could accept, a few a second. If the
 * chip's program does not start, it gets every detection instead, several
 * hundred a second, most of them noise. On the SX1262 it runs on the
 * decoder's task. Either way it must be quick and must not block. `rssi_x2`
 * is the packet's RSSI while "on", in half-dB. */
typedef void (*board_adsb_sink)(void *ctx, const uint8_t *chips, size_t n, int16_t rssi_x2);
bool board_lora_adsb_available(void);
bool board_lora_adsb_start(board_adsb_sink sink, void *ctx);
void board_lora_adsb_stop(void);
bool board_lora_adsb_running(void);
bool board_lora_adsb_listening(void);
/* Detector firings since start, frames or not (counted by the chip's handler
 * when it judges them; on the SX1262, the captures its program made). */
uint32_t board_lora_adsb_detections(void);

/* --- FLARM, ADS-L and FANET on the LR2021: 868.2 MHz ----------------------
 *
 * One receiver at a time, because the LR2021 has one packet engine and FSK
 * and LoRa cannot share it (measured, board_lora_air.cpp):
 *
 * - BOARD_AIR868_FSK hears FLARM and ADS-L together. Every match of the
 *   shared pre-sync is BOARD_AIR868_FSK_CHIPS raw chip bytes, Manchester
 *   still on; air868_decode_fsk() sorts them out.
 * - BOARD_AIR868_LORA hears FANET. Only packets whose CRC passed arrive, as
 *   the payload; `snr_x4` is the packet's SNR in quarter-dB.
 *
 * Lent from Meshtastic as a BACKGROUND job, exactly as ADS-B is: running()
 * stays true while an app has the radio, listening() says whether it holds it
 * now. The sink runs on the receiver's task (core 1) and must not block.
 * `rssi_x2` is the packet's RSSI in half-dB. */
#define BOARD_AIR868_FSK_CHIPS 58
typedef enum {
    BOARD_AIR868_FSK = 0,
    BOARD_AIR868_LORA
} board_air868_mode_t;
typedef void (*board_air868_sink)(
    void *ctx, board_air868_mode_t mode, const uint8_t *buf, size_t n, int16_t rssi_x2, int8_t snr_x4);
bool board_lora_air868_available(void);
/* True when started in `mode`, or already running in it. */
bool board_lora_air868_start(board_air868_mode_t mode, board_air868_sink sink, void *ctx);
void board_lora_air868_stop(void);
bool board_lora_air868_running(void);
bool board_lora_air868_listening(void);
/* FSK sync matches, or LoRa packets good and bad, since start. */
uint32_t board_lora_air868_detections(void);

/* --- 2.4 GHz scan (nRF24L01+ on the keyboard expansion) ------------------
 *
 * The same accessory as NFC and sub-GHz, and the same rules: gated on the
 * keyboard, nothing powered until an app asks, and the chip is never Deinit'd
 * because the SPI device belongs to LILYGO's driver object.
 *
 * WHAT THE HARDWARE CAN ACTUALLY TELL US, because it decides the whole shape of
 * the app above it: the nRF24's RPD register is ONE BIT -- "there is more than
 * -64 dBm in this channel" -- with no magnitude and nothing below the
 * threshold. So this layer does not report power. It hops all 126 channels,
 * reads that bit on each, and what comes out is OCCUPANCY OVER TIME.
 *
 * MEASURED ON HARDWARE, and the numbers are why the app looks as it
 * does: the sweep runs at tens of hertz, and a genuinely busy Wi-Fi channel
 * comes out around 65 per-mille -- a dwell of tens of microseconds inside a
 * sweep of tens of milliseconds listens to each channel about a tenth of a
 * percent of the time. Absolute occupancy is therefore a SMALL number, and any
 * colour scale built on percent thresholds from a desk would paint the whole
 * real world as idle. See docs/apps/ESPECTRO.md.
 *
 * It runs on its own task, pinned to core 1 -- the settling wait is a busy-wait
 * and core 0 belongs to the UI. */

/* The dwell/rate trade, which is the only real knob. Longer dwell hears more of
 * what is there and sweeps less often; there is no setting that does both. */
typedef enum {
    BOARD_NRF_FAST = 0,    /* shortest dwell: the most sweeps per second     */
    BOARD_NRF_BALANCED,    /* the default                                     */
    BOARD_NRF_SENSITIVE,   /* ~10x the dwell: catches far more, sweeps less   */
} board_nrf_cadence_t;

/* True when the accessory is attached and its nRF24 came up at boot. */
bool board_nrf_available(void);

/* Wake the chip, put it in RX and start sweeping. Pair with board_nrf_stop().
 * RX ONLY: auto-acknowledge is switched off, which is what guarantees the chip
 * never answers a packet with a transmission of its own. */
bool board_nrf_start(board_nrf_cadence_t cadence);
void board_nrf_stop(void);
bool board_nrf_running(void);

/* Both take effect on the next sweep; the cadence does not disturb history,
 * the window necessarily clears it (rfscan_acc.h says why). */
void board_nrf_set_cadence(board_nrf_cadence_t cadence);
board_nrf_cadence_t board_nrf_cadence(void);
void board_nrf_set_window(uint16_t sweeps);   /* 100 / 300 / 1000 */
uint16_t board_nrf_window(void);

/* Drop the history without stopping the radio. */
void board_nrf_clear(void);

/* What the UI reads, once per frame, under one lock.
 *
 * An ARRAY of per-mille rather than the accumulator itself: the app has no
 * business knowing there is a ring behind this, and copying 126 shorts is
 * cheaper than holding the scan's lock across a redraw. */
typedef struct {
    uint16_t permille[126];   /* occupancy per channel, 0..1000              */
    uint8_t last[16];        /* bitmap: occupied in the most recent sweep    */
    uint16_t max_permille;    /* the busiest channel's occupancy             */
    uint8_t peak_ch;         /* which channel that is                       */
    uint16_t denom;           /* sweeps actually in the window               */
    uint32_t sweeps;          /* sweeps since the last clear                 */
    uint16_t rate_x10;        /* sweeps per second, times ten                */
    bool running;
} board_nrf_snapshot_t;

bool board_nrf_read(board_nrf_snapshot_t *out);

/* Copy up to `max` waterfall rows, NEWEST FIRST, 126 bytes each, every cell a
 * hit count 0..32. Returns the rows copied. */
size_t board_nrf_read_rows(uint8_t *dst, size_t max);

/* --- 2.4 GHz occupancy on the LR2021 ---------------------------------------
 *
 * The nRF24's contract (same snapshot, same rows, same rfscan_acc) from the
 * LR2021's sweep (board_lora_spectrum_*): the 126 channels 2400-2525 MHz under
 * a 1.1 MHz filter, and a channel is occupied on a sweep when its RSSI is over
 * `threshold_dbm`. Where the nRF24's RPD is fixed at -64 dBm, this threshold
 * is chosen, so the same picture can reach far quieter emitters. It is the
 * same sweep, so Meshtastic's radio is lent while it runs (above), and
 * board_lora_spectrum_running() is true; board_lora_spectrum_stop() ends it.
 *
 * The window and the threshold take effect on the next sweep, and both clear
 * the history: occupancy counted under two thresholds is two measurements. */
bool board_lora_occ_start(int8_t threshold_dbm, uint16_t window);
bool board_lora_occ_running(void);
void board_lora_occ_set_threshold(int8_t threshold_dbm);
void board_lora_occ_set_window(uint16_t sweeps);
bool board_lora_occ_read(board_nrf_snapshot_t *out);
size_t board_lora_occ_read_rows(uint8_t *dst, size_t max);

/* Everything the driver wants done before the power button cuts the rails.
 * Safe to call more than once. */
bool board_prepare_power_off(void);

/* Reboot. Does not return.
 *
 * On V1 the drivers are shut down (board_prepare_power_off()) and then
 * esp_restart(): V1 cannot cut its 3V3, and a bare warm reset left the panel
 * hanging the next boot about one time in twelve. On V2 and the AIR it is a
 * POWER CYCLE: the
 * peripherals are shut down, the GPIOs isolated, the 3V3 rail cut, and the P4
 * sleeps 5 s on a timer so the chips really discharge before it boots again --
 * LILYGO's answer, in their own firmware, to parts that come back locked
 * after a reset that never took their power away. A firmware update waiting
 * to be verified, or a changed boot partition, still gets esp_restart(), so
 * the bootloader's rollback sees it; so does any failure on the way down.
 *
 * The caller unmounts the card first. */
void board_restart(void);

/* The IMU to sleep and back.
 *
 * It cannot simply be switched off when no app is looking: auto-rotate reads
 * the accelerometer continuously, from os_ui, whatever is on screen. What it
 * CAN be is asleep whenever the screen is — a device in a pocket has nothing to
 * rotate — which is where os_power calls this. Returns false where there is no
 * IMU. */
bool board_imu_sleep(bool sleep);

#ifdef __cplusplus
}
#endif
