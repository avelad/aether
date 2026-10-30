/* NFC-A PICC Manchester/subcarrier waveform, independent of chip/RTOS. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define FLIPPER_NFC_SIGNAL_MAX_BITS 512
#define FLIPPER_NFC_SIGNAL_MAX_SYMBOLS 2600
/* RMT words at 80MHz. SOF, LSB-first data, and explicit packed parity; no parity
 * for short (1..7-bit) frames. Returns zero for invalid/capacity errors. */
size_t flipper_nfc_signal_encode(const uint8_t *data, const uint8_t *parity,
                                size_t bits, uint32_t *symbols, size_t capacity);
bool flipper_nfc_signal_init(void);
void flipper_nfc_signal_deinit(void);
bool flipper_nfc_signal_tx(const uint8_t *data, const uint8_t *parity, size_t bits);
bool flipper_nfc_signal_supported(void);
#ifdef __cplusplus
}
#endif
