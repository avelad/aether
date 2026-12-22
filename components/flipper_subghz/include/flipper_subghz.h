/* The sub-GHz port's whole surface, as plain C for the board layer.
 *
 * Underneath: Flipper Zero's CC1101 driver and protocol decoders, vendored at
 * libraries/flipper-subghz/, driven by an ESP-IDF HAL of our own (RMT edge
 * capture, the shared Furi shim, the CC1101 on the keyboard accessory's SPI).
 * See docs/apps/SUBGHZ.md.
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
/* A decoded signal serialised as a `.sub` key file. The protocol's own
 * serialize() writes the WHOLE file -- header, frequency, preset, key -- so
 * this text is the file, not a fragment of it. 384 bytes covers every protocol
 * this build registers with room to spare. */
#define FLIPPER_SUBGHZ_SUB_MAX 384

typedef struct {
    const char *protocol; /* static, from the registry */
    uint8_t hash; /* the decoder's hash of the parcel: dedupes repeats */
    bool rolling; /* a counter the receiver remembers: cannot be replayed */
    char text[192];
    /* Serialised WHEN DECODED, not when saved: the decoder is a rolling state
     * machine and by the time somebody presses Save it describes a later
     * signal. Empty when the protocol has no serializer. */
    char sub[FLIPPER_SUBGHZ_SUB_MAX];
} flipper_subghz_decoded_t;

/* True for the families whose frame carries a counter the receiver will not
 * accept twice. Recognising one is useful; replaying it is not possible, and
 * the app says so rather than letting a person try. */
bool flipper_subghz_protocol_is_rolling(const char *name);

/* Called on the worker task, never from an ISR. `pulses`/`count` are the raw
 * timing list that produced this decode (signed microseconds, positive =
 * carrier on), so a decoded signal can still be saved and replayed verbatim. */
typedef void (*flipper_subghz_decoded_cb)(
    const flipper_subghz_decoded_t *decoded, const int32_t *pulses, size_t count, void *ctx);

/* Every captured run, in order, for raw recording. Also on the worker task. */
typedef void (*flipper_subghz_pulse_cb)(int32_t signed_us, void *ctx);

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
    flipper_subghz_decoded_cb on_decoded, flipper_subghz_pulse_cb on_pulse, void *ctx);
void flipper_subghz_rx_stop(void);
/* The chip in RX and its GDO0 timed, every run to `on_pulse` as the RMT saw it
 * (signed us, positive = high; the end of a transmission as one long low
 * run), with no decoder and no glitch filter -- for
 * os_rf's PULSES, whose app decodes. The RSSI cache is kept as by
 * flipper_subghz_rx_start(). Stop with flipper_subghz_rx_stop(). */
bool flipper_subghz_rx_start_pulses(flipper_subghz_pulse_cb on_pulse, void *ctx);

/* The same worker, fed by a radio that has no pin for the RMT to time: the
 * LR2021, whose runs board.cpp slices from its I/Q stream. The chip is not
 * touched; push signed runs (positive = carrier on, a low run of 10 ms or more
 * ends a frame) and keep the RSSI cache current. Stop with
 * flipper_subghz_rx_stop(). The push never blocks: a full ring drops, counted
 * by flipper_subghz_rx_dropped(). */
bool flipper_subghz_rx_start_external(
    flipper_subghz_decoded_cb on_decoded, flipper_subghz_pulse_cb on_pulse, void *ctx);
void flipper_subghz_rx_push(int32_t run);
void flipper_subghz_rx_set_rssi(float dbm);

/* Tell the worker where the chip is tuned, so a decode can be serialised into a
 * `.sub` that records it. The board calls this; nothing else should. */
void flipper_subghz_rx_set_radio(uint32_t frequency, uint8_t preset);

/* Serialise a live decoder instance into `.sub` text. Called by the worker the
 * moment a decoder fires; see flipper_subghz_decoded_t.sub. */
bool flipper_subghz_serialize_decoded(
    void *decoder_base, uint32_t frequency, flipper_subghz_preset_t preset, char *out, size_t cap);

/* Captured runs the worker could not keep up with. Zero is the only healthy
 * value: it is exposed so a starved worker cannot look like a quiet band. */
uint32_t flipper_subghz_rx_dropped(void);

/* --- analysing ------------------------------------------------------------
 *
 * Sweeping frequencies is receiving WITHOUT the worker: the caller's task tunes
 * the chip and reads it directly. Never call these while rx is running -- the
 * whole port rests on one owner of the bus at a time. */
void flipper_subghz_rx_chip_only(void);
float flipper_subghz_rssi_now(void);

/* --- packets ---------------------------------------------------------------
 *
 * The chip's packet handler, for board_radio.h: no worker, no RMT; the
 * caller's task is the only one on the chip. Begin writes `regs` (address,
 * value) over the loaded preset and enters RX. Level is the bytes waiting in
 * the RX FIFO, -2 when it overflowed (restart then), -1 when the chip did not
 * answer. Read takes 1..64 of them; never the last one while the packet is
 * still arriving (errata SWRZ020). Restart flushes and receives again. */
bool flipper_subghz_packet_begin(const uint8_t (*regs)[2], size_t count);
int flipper_subghz_packet_level(void);
bool flipper_subghz_packet_read(uint8_t *dst, size_t n);
bool flipper_subghz_packet_restart(void);

/* --- spectrum --------------------------------------------------------------
 *
 * Hopping on stored calibrations (CC1101 datasheet §28.2): calibrate each step
 * once, keep its FSCAL3/2/1, and hop by writing the frequency and its
 * calibration together. Same ownership rule as the analyser: the worker is not
 * running, and the caller's task is the only one on the chip.
 *
 * `chanbw` is MDMCFG4's top nibble, CHANBW_E:CHANBW_M -- the receive filter,
 * fXOSC / (8 * (4 + M) * 2^E): 0x00 is 812 kHz, 0xF0 is 58 kHz. Autocalibration
 * is switched off; flipper_subghz_load_preset() puts it back. */
bool flipper_subghz_spectrum_begin(uint8_t chanbw);
bool flipper_subghz_calibrate(uint32_t hz, uint8_t fscal[3]);
bool flipper_subghz_hop(uint32_t hz, const uint8_t fscal[3]);

/* --- `.sub` files --------------------------------------------------------- */

typedef struct {
    char filetype[48]; /* "Flipper SubGhz Key File" or "... RAW File" */
    char protocol[32]; /* "RAW" for a raw capture */
    uint32_t frequency;
    flipper_subghz_preset_t preset;
} flipper_subghz_file_info_t;

/* Write a decoded signal's serialisation (flipper_subghz_decoded_t.sub) to a
 * key file, or a timing list to a RAW file. Both interchange with a Flipper. */
bool flipper_subghz_file_save_key(const char *path, const char *sub_text);
bool flipper_subghz_file_save_raw(const char *path, uint32_t frequency, flipper_subghz_preset_t preset,
    const int32_t *pulses, size_t count);

bool flipper_subghz_file_info(const char *path, flipper_subghz_file_info_t *out);

/* ANY `.sub` becomes a pulse list: a RAW file's timings verbatim, or the frame
 * the protocol's own encoder generates from its key. Returns how many runs. */
size_t flipper_subghz_file_pulses(const char *path, int32_t *buf, size_t cap);

/* The encoder path without a file: re-encode a signal from the serialisation a
 * live decode produced. Returns 0 when the protocol has no encoder, which is
 * the caller's cue to fall back to the timings it captured. */
size_t flipper_subghz_pulses_from_sub(const char *sub_text, int32_t *buf, size_t cap);

/* Offline decoding uses independent protocol instances and never touches the
 * radio. Run on a worker: a large capture must not occupy the LVGL task.
 * A progress callback returning false cancels the operation. */
typedef struct {
    flipper_subghz_decoded_t decoded;
    uint32_t frames;
} flipper_subghz_decode_result_t;
typedef bool (*flipper_subghz_decode_progress_cb)(size_t done, size_t total, void *ctx);
bool flipper_subghz_decode_raw(const int32_t *pulses, size_t count, uint32_t frequency,
    flipper_subghz_preset_t preset, flipper_subghz_decode_result_t *results, size_t capacity, size_t *found,
    flipper_subghz_decode_progress_cb progress, void *ctx);

/* Compare the complete protocol key and bit count, rather than the decoder's
 * eight-bit hash. Timing estimates (TE/Guard_time) do not identify a button. */
bool flipper_subghz_same_key(const char *a, const char *b);

/* --- transmitting --------------------------------------------------------- */

/* Replay a pulse list. Blocks until the last edge has left, then returns the
 * chip to idle. Receiving must be stopped first (one radio, one direction).
 *
 * THE CALLER IS RESPONSIBLE FOR THE LEGALITY OF WHAT THIS SENDS: the app asks
 * before every shot and the band follows the antenna switch. */
bool flipper_subghz_tx_raw(const int32_t *pulses, size_t count);

#ifdef __cplusplus
}
#endif
