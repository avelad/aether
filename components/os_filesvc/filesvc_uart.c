/*
 * The file service on UART0, the console: on V1 the board's USB-C port, a
 * CH343 bridge (docs/FILE-SERVICE.md §2).
 *
 * Installing the driver moves the console's output onto it too
 * (uart_vfs_dev_use_driver), so logs and frames share one writer:
 * uart_write_bytes() holds the port for the whole of its buffer, and a frame,
 * written in one call, cannot have a log line inside it.
 */
#include "filesvc_port.h"

#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "os_ui.h"

#define PORT   UART_NUM_0
#define RX_BUF (16 * 1024) /* four requests of data in flight */
#define TX_BUF (8 * 1024)
/* The driver moves the 128-byte RX FIFO into RX_BUF when it holds this many.
 * Its default, 120, leaves 8 bytes: 27 us at 3 Mbaud before a late interrupt
 * loses one. 32 leaves 96, ~320 us. */
#define RX_FULL_THRESH 32

static const char *TAG = "filesvc";

/* What has arrived, as soon as anything has. uart_read_bytes() returns only
 * once it has `cap` bytes or the timeout passes, so asking it for a buffer's
 * worth would hold a short request (a HELLO is a dozen bytes) for the whole
 * timeout: wait for the first byte, then take what is buffered. */
static int uart_read(uint8_t *buf, size_t cap, int timeout_ms)
{
    if (cap == 0 || uart_read_bytes(PORT, buf, 1, pdMS_TO_TICKS(timeout_ms)) != 1) {
        return 0;
    }
    size_t more = 0;
    uart_get_buffered_data_len(PORT, &more);
    if (more > cap - 1) {
        more = cap - 1;
    }
    const int n = more ? uart_read_bytes(PORT, buf + 1, (uint32_t)more, 0) : 0;
    return 1 + (n > 0 ? n : 0);
}

static void uart_write(const uint8_t *buf, size_t n)
{
    uart_write_bytes(PORT, buf, n);
}

static bool uart_baud(uint32_t baud)
{
    uart_wait_tx_done(PORT, pdMS_TO_TICKS(200));
    return uart_set_baudrate(PORT, baud) == ESP_OK;
}

static const filesvc_port_t UART_PORT = {.read = uart_read, .write = uart_write, .set_baud = uart_baud};

/* An interrupt runs on the core that installs it, and the shell starts this
 * service from LVGL's. There, every write-back of a drawn area holds interrupts
 * off for longer than the FIFO's headroom: measured on V1 at 3 Mbaud with the
 * install curtain up, 14 of 300 frames lost a byte. So it goes on the other. */
#define ISR_CORE (1 - OS_UI_TASK_CORE)

typedef struct {
    SemaphoreHandle_t done;
    esp_err_t err;
} install_t;

static void install_task(void *arg)
{
    install_t *in = arg;
    in->err = uart_driver_install(PORT, RX_BUF, TX_BUF, 0, NULL, 0);
    xSemaphoreGive(in->done);
    vTaskDelete(NULL);
}

static esp_err_t install(void)
{
    install_t in = {.done = xSemaphoreCreateBinary(), .err = ESP_ERR_NO_MEM};
    if (!in.done) {
        return in.err;
    }
    if (xTaskCreatePinnedToCore(install_task, "uart_install", 4096, &in, OS_UI_TASK_PRIO, NULL, ISR_CORE) == pdPASS) {
        xSemaphoreTake(in.done, portMAX_DELAY);
    }
    vSemaphoreDelete(in.done);
    return in.err;
}

const filesvc_port_t *filesvc_port(void)
{
    if (!uart_is_driver_installed(PORT)) {
        const esp_err_t err = install();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "UART0 driver: %s", esp_err_to_name(err));
            return NULL;
        }
        uart_set_rx_full_threshold(PORT, RX_FULL_THRESH);
        uart_vfs_dev_use_driver(PORT);
    }
    return &UART_PORT;
}
