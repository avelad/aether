/* ISO15693 transparent-mode coding. Times are microseconds from a monotonic
 * clock; TX RMT words use 80 MHz. No chip/RTOS dependency. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define NFC_V_FRAME_MAX  256
#define NFC_V_TX_SYMBOLS (NFC_V_FRAME_MAX * 8 + 8)
typedef struct {
    uint8_t data[NFC_V_FRAME_MAX], byte, parts, state;
    size_t length;
    uint64_t first, last, origin;
    bool slow, ready, high;
} flipper_nfc_v_decoder_t;
void flipper_nfc_v_decoder_reset(flipper_nfc_v_decoder_t *d);
/* Feed demodulator edges. A complete frame includes its ISO13239 CRC. */
bool flipper_nfc_v_decoder_edge(flipper_nfc_v_decoder_t *d, bool level, uint64_t us);
bool flipper_nfc_v_decoder_idle(flipper_nfc_v_decoder_t *d, uint64_t us);
size_t flipper_nfc_v_encode(
    const uint8_t *data, size_t length, bool slow, bool sof_only, uint32_t *symbols, size_t capacity);
bool flipper_nfc_signal_tx_v(const uint8_t *data, size_t length, bool slow, bool sof_only);
bool flipper_nfc_v_signal_init(void);
void flipper_nfc_v_signal_deinit(void);
bool flipper_nfc_v_signal_enter(void);
void flipper_nfc_v_signal_exit(void);
bool flipper_nfc_v_signal_arm(void);
bool flipper_nfc_v_signal_read(uint8_t *data, size_t cap, size_t *length);
uint64_t flipper_nfc_v_signal_deadline(void);
bool flipper_nfc_v_signal_transmit(const uint8_t *data, size_t length, bool sof_only);
#ifdef __cplusplus
}
#endif
