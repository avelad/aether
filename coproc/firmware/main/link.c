#include "link.h"
#include <string.h>
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "link";

/* THESE PINS ARE NOT VERIFIED ON THIS BOARD. The two chips are joined by SDIO,
 * and the plan is to re-mux two of those lines as a UART on both sides -- the
 * same trick the esp32-p4 project confirmed at 921600 baud between a P4 and a
 * C6. Which C6 pins the T-Display-P4 routes is item 1 in ARCHITECTURE §13's
 * list of things to check with a scope, and nothing here should be trusted
 * until it has been. */
#define LINK_UART      UART_NUM_1
#define LINK_TX_PIN    21
#define LINK_RX_PIN    20
#define LINK_BAUD      921600
#define LINK_RX_BUF    4096

#define FRAME_MAX      1200          /* body; OTA data rides in chunks */
#define COBS_DELIM     0x00

static uint16_t crc16(const uint8_t *p, size_t n)
{
    /* CCITT, the same polynomial and seed as components/rid_link, so a frame
     * built by one side is checked identically by the other. */
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint16_t)p[i] << 8;
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

static size_t cobs_encode(const uint8_t *in, size_t n, uint8_t *out)
{
    size_t rd = 0, wr = 1, code_at = 0;
    uint8_t code = 1;
    while (rd < n) {
        if (in[rd] == 0) {
            out[code_at] = code;
            code_at = wr++;
            code = 1;
            rd++;
        } else {
            out[wr++] = in[rd++];
            if (++code == 0xFF) { out[code_at] = code; code_at = wr++; code = 1; }
        }
    }
    out[code_at] = code;
    return wr;
}

static size_t cobs_decode(const uint8_t *in, size_t n, uint8_t *out, size_t cap)
{
    size_t rd = 0, wr = 0;
    while (rd < n) {
        uint8_t code = in[rd++];
        if (code == 0) return 0;
        for (uint8_t i = 1; i < code && rd < n; i++) {
            if (wr >= cap) return 0;
            out[wr++] = in[rd++];
        }
        if (code < 0xFF && rd < n) {
            if (wr >= cap) return 0;
            out[wr++] = 0;
        }
    }
    return wr;
}

bool link_init(void)
{
    const uart_config_t cfg = {
        .baud_rate = LINK_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (uart_driver_install(LINK_UART, LINK_RX_BUF, 0, 0, NULL, 0) != ESP_OK) return false;
    if (uart_param_config(LINK_UART, &cfg) != ESP_OK) return false;
    if (uart_set_pin(LINK_UART, LINK_TX_PIN, LINK_RX_PIN,
                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) return false;
    ESP_LOGI(TAG, "up on tx=%d rx=%d at %d baud", LINK_TX_PIN, LINK_RX_PIN, LINK_BAUD);
    return true;
}

bool link_send(link_msg_t type, const void *body, size_t len)
{
    if (len > FRAME_MAX) return false;

    uint8_t raw[FRAME_MAX + 3];
    raw[0] = (uint8_t)type;
    if (len) memcpy(raw + 1, body, len);
    const uint16_t c = crc16(raw, len + 1);
    raw[len + 1] = (uint8_t)(c >> 8);
    raw[len + 2] = (uint8_t)(c & 0xFF);

    uint8_t enc[sizeof raw + sizeof raw / 254 + 2];
    const size_t n = cobs_encode(raw, len + 3, enc);
    enc[n] = COBS_DELIM;
    return uart_write_bytes(LINK_UART, enc, n + 1) == (int)(n + 1);
}

int link_recv(link_msg_t *type, uint8_t *body, size_t cap, uint32_t timeout_ms)
{
    static uint8_t acc[FRAME_MAX * 2];
    static size_t used;

    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    for (;;) {
        /* A delimiter already in hand? Take that frame before reading more. */
        for (size_t i = 0; i < used; i++) {
            if (acc[i] != COBS_DELIM) continue;

            uint8_t raw[FRAME_MAX + 3];
            const size_t n = cobs_decode(acc, i, raw, sizeof raw);
            memmove(acc, acc + i + 1, used - i - 1);
            used -= i + 1;

            if (n < 3) break;                    /* runt: drop and carry on */
            const uint16_t want = (uint16_t)((raw[n - 2] << 8) | raw[n - 1]);
            if (crc16(raw, n - 2) != want) {
                ESP_LOGW(TAG, "crc mismatch, frame dropped");
                break;
            }
            const size_t blen = n - 3;
            if (blen > cap) break;
            *type = (link_msg_t)raw[0];
            if (blen) memcpy(body, raw + 1, blen);
            return (int)blen;
        }

        const int64_t left = deadline - esp_timer_get_time();
        if (left <= 0) return -1;

        const int got = uart_read_bytes(LINK_UART, acc + used, sizeof acc - used,
                                        pdMS_TO_TICKS(left / 1000 + 1));
        if (got > 0) used += (size_t)got;

        /* A stream that never delimits must not grow for ever. */
        if (used == sizeof acc) { used = 0; ESP_LOGW(TAG, "no delimiter; buffer reset"); }
    }
}
