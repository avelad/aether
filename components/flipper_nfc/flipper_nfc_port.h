/* Shared internals of the ported NFC stack's board-facing runners
 * (flipper_nfc_mfc.c read/write and flipper_nfc_emu.c). Private to this
 * component. See docs/FLIPPER-NFC-PORT.md. */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Undo furi_hal_nfc_init so the next call (or RFAL) starts clean: tear the
 * GPIO26 ISR down, free the HAL's event object and mutex, and null them so a
 * subsequent furi_hal_nfc_init passes its `mutex == NULL` check. Upstream
 * Flipper inits the HAL once at boot and never tears it down; on the P4 the
 * chip is shared with RFAL, so every self-contained runner deinits on the way
 * out. Defined in flipper_nfc_mfc.c. */
void flipper_nfc_hal_deinit(void);

#ifdef __cplusplus
}
#endif
