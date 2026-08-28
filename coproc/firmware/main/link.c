#include "link.h"
#include <string.h>
#include "driver/sdio_slave.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

static const char *TAG = "link";

/* The host reads in fixed-size buffers, so this is a contract between the two
 * chips and not a local choice: everything the P4 sends arrives in units of
 * this, and a frame smaller than one still costs a whole buffer. A rid_link
 * frame never exceeds RID_LINK_FRAME_MAX, so one buffer holds one frame and
 * the P4 never has to reassemble.
 *
 * 32-bit aligned and DMA-capable, which the driver requires of every buffer. */
#define RECV_BUF_SIZE   512
#define RECV_BUF_COUNT  8
#define SEND_QUEUE_LEN  8

_Static_assert(RID_LINK_FRAME_MAX <= RECV_BUF_SIZE,
               "a frame must fit one receive buffer or the P4 has to reassemble");

static uint8_t *s_bufs[RECV_BUF_COUNT];
static rid_link_rx_t s_rx;
static uint8_t s_seq;

void link_mark(uint8_t reg, uint8_t value)
{
    sdio_slave_write_reg(reg, value);
}

static uint8_t s_rx_count, s_frames, s_tx_count;

bool link_init(void)
{
    sdio_slave_config_t cfg = {
        .sending_mode    = SDIO_SLAVE_SEND_PACKET,
        .send_queue_size = SEND_QUEUE_LEN,
        .recv_buffer_size = RECV_BUF_SIZE,
        .event_cb        = NULL,
        /* No internal pull-ups: the header says they are not sufficient for
         * stable communication and are for debug only. This board wires the
         * bus properly, and asking for them here would paper over it if it
         * did not. */
        .flags = 0,
    };
    if (sdio_slave_initialize(&cfg) != ESP_OK) {
        ESP_LOGE(TAG, "sdio_slave_initialize failed");
        return false;
    }

    for (int i = 0; i < RECV_BUF_COUNT; i++) {
        s_bufs[i] = heap_caps_aligned_alloc(4, RECV_BUF_SIZE, MALLOC_CAP_DMA);
        if (!s_bufs[i]) { ESP_LOGE(TAG, "no DMA memory for buffer %d", i); return false; }
        sdio_slave_buf_handle_t h = sdio_slave_recv_register_buf(s_bufs[i]);
        if (!h || sdio_slave_recv_load_buf(h) != ESP_OK) {
            ESP_LOGE(TAG, "buffer %d refused by the driver", i);
            return false;
        }
    }

    if (sdio_slave_start() != ESP_OK) {
        ESP_LOGE(TAG, "sdio_slave_start failed");
        return false;
    }

    rid_link_rx_init(&s_rx);
    link_mark(LINK_REG_STAGE, LINK_STAGE_LINK_UP);
    ESP_LOGI(TAG, "SDIO slave up, %d x %d byte buffers", RECV_BUF_COUNT, RECV_BUF_SIZE);
    return true;
}

bool link_send(uint8_t type, const void *body, size_t len)
{
    /* DMA-capable and alive until the transfer finishes -- sdio_slave_transmit
     * blocks until it has, so one static buffer is enough and a stack one
     * would not be. */
    static uint8_t frame[RID_LINK_FRAME_MAX] __attribute__((aligned(4)));
    const size_t n = rid_link_frame(type, s_seq++, body, len, frame, sizeof frame);
    if (n == 0) return false;
    const bool ok = sdio_slave_transmit(frame, n) == ESP_OK;
    if (ok) link_mark(LINK_REG_TX_COUNT, ++s_tx_count);
    return ok;
}

bool link_send_queued(uint8_t type, const void *body, size_t len)
{
    /* Its own buffer: the queue keeps the pointer until the transfer happens,
     * so it must not be the one link_send() is about to overwrite. */
    static uint8_t frame[RID_LINK_FRAME_MAX] __attribute__((aligned(4)));
    const size_t n = rid_link_frame(type, s_seq++, body, len, frame, sizeof frame);
    if (n == 0) return false;
    const bool ok = sdio_slave_send_queue(frame, n, NULL, 0) == ESP_OK;
    /* Counted here too. Leaving the greeting out of the tally made the
     * registers report "0 frames out" while frames were plainly arriving at
     * the other end, which is the one thing a diagnostic must never do. */
    if (ok) link_mark(LINK_REG_TX_COUNT, ++s_tx_count);
    return ok;
}

int link_recv(uint8_t *type, uint8_t *body, size_t cap, uint32_t timeout_ms)
{
    sdio_slave_buf_handle_t h;
    uint8_t *data = NULL;
    size_t len = 0;

    if (sdio_slave_recv(&h, &data, &len, pdMS_TO_TICKS(timeout_ms)) != ESP_OK)
        return -1;
    link_mark(LINK_REG_RX_COUNT, ++s_rx_count);

    /* The packet is fed through rid_link a byte at a time. That looks wasteful
     * over a packet channel, and it is what keeps this end identical to a
     * stream one: the same decoder, the same CRC, the same counters, and no
     * second code path to disagree with the first. */
    static uint8_t rxbody[RID_LINK_PAYLOAD_MAX];
    rid_link_hdr_t hdr;
    int out = -1;

    for (size_t i = 0; i < len; i++) {
        if (!rid_link_rx_byte(&s_rx, data[i], &hdr, rxbody)) continue;
        link_mark(LINK_REG_FRAMES, ++s_frames);
        if (hdr.len > cap) {
            ESP_LOGW(TAG, "frame of %u bytes into %u", hdr.len, (unsigned)cap);
            continue;
        }
        memcpy(body, rxbody, hdr.len);
        *type = hdr.type;
        out = (int)hdr.len;
        /* Keep draining: a buffer may hold more than one frame, and the rest
         * would be lost with it. Only the last is returned -- which is why
         * RECV_BUF_SIZE is sized so the P4 sends one frame per buffer. */
    }

    sdio_slave_recv_load_buf(h);
    return out;
}
