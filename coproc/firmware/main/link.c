#include "link.h"
#include <string.h>
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "link";

/* THESE PINS ARE NOT VERIFIED ON THIS BOARD. The two chips are joined by SDIO
 * and the plan re-muxes two of those lines as a UART on both sides -- the trick
 * the esp32-p4 project confirmed at 921600 between a P4 and a C6. Which pins
 * the T-Display-P4 routes is item 1 of ARCHITECTURE §13's list of things to put
 * a scope on, and nothing here should be trusted until it has been. */
#define LINK_UART    UART_NUM_1
#define LINK_TX_PIN  21
#define LINK_RX_PIN  20
#define LINK_BAUD    921600
#define LINK_RX_BUF  4096

static rid_link_rx_t s_rx;
static uint8_t s_seq;

bool link_init(void)
{
    const uart_config_t cfg = {
        .baud_rate  = LINK_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (uart_driver_install(LINK_UART, LINK_RX_BUF, 0, 0, NULL, 0) != ESP_OK) return false;
    if (uart_param_config(LINK_UART, &cfg) != ESP_OK) return false;
    if (uart_set_pin(LINK_UART, LINK_TX_PIN, LINK_RX_PIN,
                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) return false;

    rid_link_rx_init(&s_rx);
    ESP_LOGI(TAG, "up on tx=%d rx=%d at %d baud", LINK_TX_PIN, LINK_RX_PIN, LINK_BAUD);
    return true;
}

bool link_send(uint8_t type, const void *body, size_t len)
{
    uint8_t frame[RID_LINK_FRAME_MAX];
    const size_t n = rid_link_frame(type, s_seq++, body, len, frame, sizeof frame);
    if (n == 0) return false;
    return uart_write_bytes(LINK_UART, frame, n) == (int)n;
}

int link_recv(uint8_t *type, uint8_t *body, size_t cap, uint32_t timeout_ms)
{
    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    for (;;) {
        uint8_t byte;
        const int64_t left = deadline - esp_timer_get_time();
        if (left <= 0) return -1;

        if (uart_read_bytes(LINK_UART, &byte, 1, pdMS_TO_TICKS(left / 1000 + 1)) != 1)
            continue;

        /* The receiver writes into a full-size body of its own: it has no
         * idea how much room this caller has, and RID_LINK_PAYLOAD_MAX is
         * what its contract asks for. */
        static uint8_t rxbody[RID_LINK_PAYLOAD_MAX];
        rid_link_hdr_t hdr;
        if (rid_link_rx_byte(&s_rx, byte, &hdr, rxbody)) {
            if (hdr.len > cap) {
                ESP_LOGW(TAG, "frame of %u bytes into %u", hdr.len, (unsigned)cap);
                continue;
            }
            memcpy(body, rxbody, hdr.len);
            *type = hdr.type;
            return (int)hdr.len;
        }
    }
}
