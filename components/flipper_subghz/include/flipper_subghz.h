/* The sub-GHz port's whole surface, as plain C for the board layer.
 *
 * Underneath: Flipper Zero's CC1101 driver and protocol decoders, vendored at
 * libraries/flipper-subghz/, driven by an ESP-IDF HAL of our own (RMT edge
 * capture, the shared Furi shim, the CC1101 on the keyboard accessory's SPI).
 * See docs/SUBGHZ-PORT.md.
 *
 * Nothing here is LVGL-aware and nothing here touches NVS: board_subghz owns
 * the radio's power and the app owns the screen. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The modulations Flipper's own preset tables cover. OOK 650 kHz is what almost
 * every gate and barrier remote uses and is the default; the FM presets are for
 * sensors and the odd European gate. The tables (registers AND the PA values
 * after them) are upstream's, unedited. */
typedef enum {
    FLIPPER_SUBGHZ_PRESET_OOK650 = 0,
    FLIPPER_SUBGHZ_PRESET_OOK270,
    FLIPPER_SUBGHZ_PRESET_FM238,
    FLIPPER_SUBGHZ_PRESET_FM476,
    FLIPPER_SUBGHZ_PRESET_COUNT,
} flipper_subghz_preset_t;

/* What a decoder found. `text` is the protocol's OWN rendering -- every
 * protocol lays its fields out differently (key, serial, button, Te…) and
 * upstream's UI prints exactly this, so parsing it into columns of our own
 * would be inventing a structure the protocols do not share. The first line is
 * the summary; the rest are its details. */
typedef struct {
    const char* protocol; /* static, from the registry */
    uint8_t hash; /* the decoder's hash of the parcel: dedupes repeats */
    bool rolling; /* a counter the receiver remembers: cannot be replayed */
    char text[192];
} flipper_subghz_decoded_t;

/* True for the families whose frame carries a counter the receiver will not
 * accept twice. Recognising one is useful; replaying it is not possible, and
 * the app says so rather than letting a person try. */
bool flipper_subghz_protocol_is_rolling(const char* name);

/* Called on the worker task, never from an ISR. `pulses`/`count` are the raw
 * timing list that produced this decode (signed microseconds, positive =
 * carrier on), so a decoded signal can still be saved and replayed verbatim. */
typedef void (*flipper_subghz_decoded_cb)(
    const flipper_subghz_decoded_t* decoded,
    const int32_t* pulses,
    size_t count,
    void* ctx);

/* Every captured run, in order, for raw recording. Also on the worker task. */
typedef void (*flipper_subghz_pulse_cb)(int32_t signed_us, void* ctx);

/* --- the chip ------------------------------------------------------------- */

/* Wake the CC1101 and verify it answers (PARTNUM 0, VERSION non-zero). The
 * caller must already have powered the accessory's RF rail and pointed its
 * antenna switch at the band -- that is board_subghz's job. */
bool flipper_subghz_begin(void);
void flipper_subghz_end(void);
bool flipper_subghz_is_connected(void);
uint8_t flipper_subghz_version(void);

/* Returns the frequency actually programmed, which is quantised by the
 * synthesiser and so is rarely exactly what was asked for. */
uint32_t flipper_subghz_set_frequency(uint32_t hz);
void flipper_subghz_load_preset(flipper_subghz_preset_t preset);

/* Current received signal strength, dBm. Meaningful only while receiving.
 *
 * SAMPLED BY THE WORKER, not read here: one task owns the chip (the rule the
 * NFC port learned the hard way), so this returns the most recent cached
 * reading rather than putting an SPI transaction on the caller's task. It is
 * refreshed every few milliseconds, which is finer than any UI needs and fine
 * enough to gate a recording on. */
float flipper_subghz_rssi(void);

/* --- receiving ------------------------------------------------------------ */

/* Put the chip in RX, start the capture and run every registered decoder over
 * the stream. Either callback may be NULL. */
bool flipper_subghz_rx_start(
    flipper_subghz_decoded_cb on_decoded,
    flipper_subghz_pulse_cb on_pulse,
    void* ctx);
void flipper_subghz_rx_stop(void);

/* Captured runs the worker could not keep up with. Zero is the only healthy
 * value: it is exposed so a starved worker cannot look like a quiet band. */
uint32_t flipper_subghz_rx_dropped(void);

/* --- transmitting --------------------------------------------------------- */

/* Replay a pulse list. Blocks until the last edge has left, then returns the
 * chip to idle. Receiving must be stopped first (one radio, one direction).
 *
 * THE CALLER IS RESPONSIBLE FOR THE LEGALITY OF WHAT THIS SENDS: the app asks
 * before every shot and the band follows the antenna switch. */
bool flipper_subghz_tx_raw(const int32_t* pulses, size_t count);

#ifdef __cplusplus
}
#endif
