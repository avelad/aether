#include "link.h"
#include <string.h>
#include "driver/sdio_slave.h"
#include "esp_log.h"
#include <stdarg.h>
#include <stdio.h>
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "link";

/* The host reads in fixed-size buffers, so this is a contract between the two
 * chips and not a local choice: everything the P4 sends arrives in units of
 * this, and a frame smaller than one still costs a whole buffer. A rid_link
 * frame never exceeds RID_LINK_FRAME_MAX, so one buffer holds one frame and
 * the P4 never has to reassemble.
 *
 * 32-bit aligned and DMA-capable, which the driver requires of every buffer. */
/* A whole frame, which is 1.5 KB now that this link is meant to carry an
 * Ethernet payload. The static assert below is what says so, and it is what
 * caught this the first time the payload grew. */
#define RECV_BUF_SIZE 1600
/* DEEP ENOUGH FOR A STATION, not just a sniffer. Eight of each was enough for
 * sightings and replies; carrying the P4's network it was a wall. A TCP window
 * arrives off the air in bursts, and on_rx() in sta.c runs on the Wi-Fi task
 * and blocks while this queue is full -- so a shallow queue stalls the radio's
 * own receive path behind the host's next read. MEASURED on V1,
 * 16 MB over HTTP from the LAN, everything else as shipped with this change:
 *
 *     8 / 8      1416, 683 KB/s -- on_rx waited on the queue 6726 times
 *     16 / 32    2220, 2883, 2746, 2122 KB/s -- 194 waits
 *
 * 40 frames x 1.6 KB, about 64 KB of the C6's heap; 211 KB stays free with the
 * station up. */
#define RECV_BUF_COUNT 16
#define SEND_QUEUE_LEN 32

_Static_assert(
    RID_LINK_FRAME_MAX <= RECV_BUF_SIZE, "a frame must fit one receive buffer or the P4 has to reassemble");

static uint8_t *s_bufs[RECV_BUF_COUNT];
static rid_link_rx_t s_rx;
static uint8_t s_seq;
/* The send pool's lock (link_send_waiting()). */
static SemaphoreHandle_t s_send_lock;

void link_mark(uint8_t reg, uint8_t value)
{
    sdio_slave_write_reg(reg, value);
}

static uint8_t s_rx_count, s_frames, s_tx_count;

bool link_init(void)
{
    if (!s_send_lock) {
        s_send_lock = xSemaphoreCreateMutex();
        if (!s_send_lock) {
            return false;
        }
    }
    sdio_slave_config_t cfg = {
        /* STREAM, NOT PACKET -- AND IT IS THE WHOLE SPEED OF THIS LINK.
         *
         * In packet mode the HAL takes ONE queued buffer per transfer
         * (RINGBUF_GET_ONE in the HAL's send_check_new_packet) and
         * advances the host's length register by that one packet. The host
         * then spends a whole SDIO transaction -- command, turnaround,
         * response, and the length register read before it -- to move at most
         * one frame.
         *
         * MEASURED on this board, 20 MHz, 4-bit, C6 -> P4:
         *
         *      512 B per transfer -> 1.70 MB/s
         *     1536 B per transfer -> 2.54 MB/s
         *     4096 B per transfer -> 3.43 MB/s
         *     8192 B per transfer -> 6.97 MB/s
         *
         * 4096 and 8192 take the same time as each other. The transaction is
         * the cost; the bytes inside it are nearly free. So the size of the
         * transfer is almost the entire story, and packet mode is what caps
         * that size at one frame no matter how large a buffer the host holds
         * up to it.
         *
         * Stream mode chains every queued buffer into one DMA transfer and
         * publishes the batch's total length at once. The host reads it as one
         * transfer and the COBS decoder splits the frames back out -- which is
         * what a byte-stream decoder was always for, and why nothing above
         * this line changes.
         *
         * Espressif measure the same choice on the same silicon and publish it
         * (esp-hosted docs/sdio.md section 9.1): 33 Mbit/s in packet mode,
         * 80 Mbit/s in stream mode, and stream is their default. It was never
         * ours because this line asked for packet on the day it was written,
         * for a reason it did not record.
         *
         * The buffer lifecycle is unchanged -- sdio_slave_send_get_finished()
         * still hands back every queued pointer -- so the pool in
         * link_send_queued() below is unaffected, and so is an older P4 that
         * has not been updated yet: ESSL was already a byte-stream reader. */
        .sending_mode = SDIO_SLAVE_SEND_STREAM,
        .send_queue_size = SEND_QUEUE_LEN,
        .recv_buffer_size = RECV_BUF_SIZE,
        .event_cb = NULL,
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
        if (!s_bufs[i]) {
            ESP_LOGE(TAG, "no DMA memory for buffer %d", i);
            return false;
        }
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
    /* ONE MECHANISM, NOT TWO.
     *
     * This used sdio_slave_transmit(), which blocks until the host collects
     * the packet. The driver does not allow that beside sdio_slave_send_queue()
     * -- once the observation stream started queueing, every reply answered
     * "already sent without return before" and was lost. Nothing in the reply
     * needed the blocking form anyway: what a caller wants from link_send() is
     * that the frame was accepted, and the queue says that.
     *
     * It retries, unlike link_send_queued(), because a reply is not an
     * observation: dropping one leaves the P4 waiting on an answer that will
     * never come, where a dropped sighting is simply one of thousands. */
    for (int try = 0; try < 20; try++) {
        if (link_send_queued(type, body, len)) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return false;
}

bool link_send_queued(uint8_t type, const void *body, size_t len)
{
    return link_send_waiting(type, body, len, 0);
}

static bool send_locked(uint8_t type, const void *body, size_t len, uint32_t wait_ms);

bool link_send_waiting(uint8_t type, const void *body, size_t len, uint32_t wait_ms)
{
    /* ONE SENDER AT A TIME. The pool's statics are not reentrant, and the
     * management peripheral sends from two tasks: NimBLE's (the peer's writes,
     * its state) and the main loop (what waited, logs). Two senders at once
     * would take the same slot and one frame would overwrite the other. A
     * task already inside -- a log line raised by the send itself -- is
     * refused rather than let in. */
    if (!s_send_lock || xSemaphoreGetMutexHolder(s_send_lock) == xTaskGetCurrentTaskHandle()) {
        return false;
    }
    if (xSemaphoreTake(s_send_lock, pdMS_TO_TICKS(wait_ms + 100)) != pdTRUE) {
        return false;
    }
    const bool ok = send_locked(type, body, len, wait_ms);
    xSemaphoreGive(s_send_lock);
    return ok;
}

static bool send_locked(uint8_t type, const void *body, size_t len, uint32_t wait_ms)
{
    /* A POOL, NOT A BUFFER.
     *
     * The queue keeps the pointer until the transfer actually happens, so one
     * static buffer can only ever have one frame in flight. That was true of
     * the greeting and stopped being true the moment observations started
     * streaming: the second queued frame overwrote the first while the host
     * was still reading it. Nothing complained -- it is a data corruption, not
     * an error -- which is the worst way for this to fail.
     *
     * Finished transfers are reclaimed here rather than in a callback, because
     * that is the only place that needs to know. When the host stops reading,
     * the pool empties, this refuses, and the caller counts a drop: exactly
     * the backpressure SCANNERS §8.2 asks for, rather than a stall. */
    /* ALLOCATED, NOT DECLARED -- and every slot aligned, not just the first.
     *
     * s_tx[N][RID_LINK_FRAME_MAX] with __attribute__((aligned(4))) aligns the
     * ARRAY, not each row, and RID_LINK_FRAME_MAX is 255. So slot 0 was
     * aligned and the other seven were not, sdio_slave_send_queue() refused
     * them -- "buffer to send should be DMA capable and 32-bit aligned" -- and
     * because a refusal does not advance the index, it stuck on slot 1 and
     * every frame after the first was lost.
     *
     * It hid itself, too: each refusal logged, the log hook tried to send the
     * line, that send was refused, and the flood of forty lines a second was
     * the diagnostic eating the channel it needed. The same allocation the
     * receive buffers use, for the same reason. */
    static uint8_t *s_tx[SEND_QUEUE_LEN];
    static int s_next;
    static int s_inflight;

    if (s_tx[0] == NULL) {
        for (int i = 0; i < SEND_QUEUE_LEN; i++) {
            s_tx[i] = heap_caps_aligned_alloc(4, (RID_LINK_FRAME_MAX + 3) & ~3u, MALLOC_CAP_DMA);
            if (s_tx[i] == NULL) {
                return false;
            }
        }
    }

    void *done = NULL;
    while (s_inflight > 0 && sdio_slave_send_get_finished(&done, 0) == ESP_OK) {
        s_inflight--;
    }

    if (s_inflight >= SEND_QUEUE_LEN) {
        /* THE POOL IS FULL, WHICH MEANS THE HOST HAS NOT COLLECTED YET.
         *
         * A caller that passes 0 is told so and drops the frame -- the
         * backpressure an observation stream wants, where one lost sighting out
         * of thousands beats a stall.
         *
         * A caller that passes a timeout waits ON THE DRIVER instead, and that
         * distinction matters more than it looks. Polling this and sleeping a
         * tick when refused MEASURED a cap of 1134 frames in 2000 ms on the
         * whole link: one FreeRTOS tick is 1 ms, the host drains a batch in far
         * less, and the sender spends nearly all of the window asleep. The host
         * then never finds more than about a frame and a half waiting, so the
         * batching this transport is built around never happens -- 2301 bytes
         * per read against a design figure of 8192.
         *
         * Blocking here hands the slot back the instant the transfer completes,
         * with no polling interval anywhere in the path. */
        if (wait_ms == 0) {
            return false;
        }
        if (sdio_slave_send_get_finished(&done, pdMS_TO_TICKS(wait_ms)) != ESP_OK) {
            return false;
        }
        s_inflight--;
    }

    uint8_t *frame = s_tx[s_next];
    /* One scratch, like s_next: link_send_waiting()'s lock keeps one sender
     * in here. */
    static uint8_t scratch[RID_LINK_PAYLOAD_MAX];
    const size_t n =
        rid_link_frame(type, s_seq++, body, len, frame, RID_LINK_FRAME_MAX, scratch, sizeof scratch);
    if (n == 0) {
        return false;
    }
    const bool ok = sdio_slave_send_queue(frame, n, frame, 0) == ESP_OK;
    if (ok) {
        s_next = (s_next + 1) % SEND_QUEUE_LEN;
        s_inflight++;
    }
    /* Counted here too. Leaving the greeting out of the tally made the
     * registers report "0 frames out" while frames were plainly arriving at
     * the other end, which is the one thing a diagnostic must never do. */
    if (ok) {
        link_mark(LINK_REG_TX_COUNT, ++s_tx_count);
    }
    return ok;
}

uint32_t link_flood(uint32_t ms)
{
    /* NO ZERO BYTES, DELIBERATELY. Zero is COBS's delimiter, so a body full of
     * them would be encoded with one overhead byte per run and would measure
     * the encoder rather than the bus. Filler with none of them is the
     * best case the framing can offer, which is the honest ceiling to quote. */
    static uint8_t filler[RID_LINK_BODY_MAX];
    if (filler[0] == 0) {
        for (size_t i = 0; i < sizeof filler; i++) {
            filler[i] = (uint8_t)(i | 1u);
        }
    }

    const TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(ms);
    uint32_t frames = 0;

    /* Waits on the driver rather than on the clock -- see link_send_waiting().
     * The wait is also what keeps the idle task, and therefore the task
     * watchdog, alive across the window: this blocks, it does not spin. */
    while ((int32_t)(xTaskGetTickCount() - end) < 0) {
        if (link_send_waiting(RID_LINK_MSG_LINK_TEST, filler, sizeof filler, 20)) {
            frames++;
        }
    }
    return frames;
}

/* THE CHIP WITH NO CONSOLE, GIVEN ONE.
 *
 * UART0 is free here, but nothing is attached to it in normal use -- reaching
 * it costs a USB-TTL adapter and taking the device apart, which is exactly the
 * situation the register side-channel was invented to survive. Four bytes of
 * registers is a poor console: it took a stage enum and three reflashes to
 * learn that the BLE controller was not synchronising, and it could not say
 * why.
 *
 * rid_link reserved a message for this from the start. Now it is used: every
 * ESP_LOG line goes to the P4, which prints it beside its own.
 *
 * Re-entrancy is the whole risk. A log call inside the send path would call
 * this again, and the flag is what stops that being an infinite regress rather
 * than a stack overflow on a chip that cannot be attached to. */
static bool s_log_busy;
static uint8_t s_log_in, s_log_out;
static char s_log_tail[160];

size_t link_log_tail(char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return 0;
    }
    const size_t n = strnlen(s_log_tail, sizeof s_log_tail);
    const size_t take = n < cap ? n : cap;
    memcpy(out, s_log_tail, take);
    return take;
}

static int log_to_link(const char *fmt, va_list ap)
{
    link_mark(LINK_REG_LOG_IN, ++s_log_in);
    if (s_log_busy) {
        return 0;
    }
    s_log_busy = true;

    char line[192];
    const int n = vsnprintf(line, sizeof line, fmt, ap);
    /* Kept whether or not it can be sent -- see RID_LINK_REQ_LOG_TAIL. */
    if (n > 0) {
        size_t keep = (size_t)n < sizeof s_log_tail - 1 ? (size_t)n : sizeof s_log_tail - 1;
        while (keep && (line[keep - 1] == '\n' || line[keep - 1] == '\r')) {
            keep--;
        }
        memcpy(s_log_tail, line, keep);
        s_log_tail[keep] = '\0';
    }
    if (n > 0) {
        size_t len = (size_t)n < sizeof line - 1 ? (size_t)n : sizeof line - 1;
        /* One line per frame, without the newline the console wanted. */
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            len--;
        }
        if (len > RID_LINK_BODY_MAX) {
            len = RID_LINK_BODY_MAX;
        }
        if (len && link_send_queued(RID_LINK_MSG_LOG, line, len)) {
            link_mark(LINK_REG_LOG_OUT, ++s_log_out);
        }
    }

    s_log_busy = false;
    return n;
}

void link_log_to_host(bool on)
{
    esp_log_set_vprintf(on ? log_to_link : vprintf);
}

static bool (*s_eth_sink)(const uint8_t *frame, size_t len);

void link_set_eth_sink(bool (*fn)(const uint8_t *frame, size_t len))
{
    s_eth_sink = fn;
}

int link_recv(uint8_t *type, uint8_t *body, size_t cap, uint32_t timeout_ms)
{
    sdio_slave_buf_handle_t h;
    uint8_t *data = NULL;
    size_t len = 0;

    if (sdio_slave_recv(&h, &data, &len, pdMS_TO_TICKS(timeout_ms)) != ESP_OK) {
        return -1;
    }
    link_mark(LINK_REG_RX_COUNT, ++s_rx_count);

    /* The packet is fed through rid_link's stream decoder rather than being
     * treated as a packet. That looks wasteful over a packet channel, and it is
     * what keeps this end identical to a stream one: the same decoder, the same
     * CRC, the same counters, and no second code path to disagree with the
     * first. A block at a time rather than a byte at a time only because the
     * calls cost more than the decoding did -- see rid_link_rx_block(). */
    static uint8_t rxbody[RID_LINK_PAYLOAD_MAX];
    rid_link_hdr_t hdr;
    int out = -1;

    for (size_t i = 0; i < len;) {
        bool have = false;
        i += rid_link_rx_block(&s_rx, data + i, len - i, &hdr, rxbody, &have);
        if (!have) {
            continue;
        }
        link_mark(LINK_REG_FRAMES, ++s_frames);

        /* Taken here, not returned -- see link_set_eth_sink(). Every frame in
         * the buffer reaches the radio; only one of anything else would. */
        if (hdr.type == RID_LINK_MSG_ETH) {
            if (s_eth_sink) {
                s_eth_sink(rxbody, hdr.len);
            }
            continue;
        }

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
