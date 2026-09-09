#pragma once
/* The NFC reader/store. Registered like every app; hidden from Home unless the
 * keyboard accessory (which carries the ST25R3916) is attached. See
 * app_nfc.c and board_nfc.h. */
void app_nfc_register(void);
