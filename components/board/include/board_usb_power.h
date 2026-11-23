#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BOARD_USB_ETH = 1,
    BOARD_USB_TYPE_A = 2
};
typedef struct {
    uint8_t requested;
    uint8_t applied;
    bool known;
    bool failed;
} board_usb_power_status_t;

/* V2 only. Requests never touch I2C; the battery/PD worker owns the rails. */
bool board_usb_power_request(uint8_t user, bool enabled);
void board_usb_power_status(board_usb_power_status_t *out);
void board_usb_power_set_shutdown(bool (*stop)(void));
bool board_usb_power_shutdown(void);

#ifdef __cplusplus
}
/* Called only by the battery worker, outside PD negotiation deadlines. */
void board_usb_power_poll();
void board_usb_power_reset();
bool board_usb_power_stop();
#endif
