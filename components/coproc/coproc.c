#include "coproc.h"
#include <stdio.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <stdlib.h>
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"
#include "esp_serial_slave_link/essl_sdio.h"
#include "mbedtls/sha256.h"
#include "rid_link.h"
#include "board.h"

static const char *TAG = "coproc";

/* SDIO2, and these are not a guess. LILYGO's driver routes the co-processor
 * here (device/t_display_p4/v1/config.h, namespace esp32c6 -- it was
 * t_display_p4_config.h before driver 2.3.0) and this session watched
 * esp-hosted enumerate over them on the board. The UART alternative would have
 * meant re-muxing two of these same lines and confirming it with a scope. */
#define PIN_CLK 18
#define PIN_CMD 19
#define PIN_D0  14
#define PIN_D1  15
#define PIN_D2  16
#define PIN_D3  17

/* 20 MHz, not the 40 the host will happily negotiate and esp-hosted defaults
 * to. The link carries small frames and an occasional firmware image; the
 * margin is worth more than the speed on a bus shared with nothing but a
 * co-processor that has to be reachable when everything else has gone wrong.
 *
 * AND 40 BUYS NOTHING, measured with the link test:
 *
 *              20 MHz                    40 MHz
 *   payload    3.79 / 3.75 / 3.71 MB/s   3.77 / 3.73 / 3.69 MB/s
 *   per read   3139 B                    2145 B
 *   damaged    0 / 0 / 1 cobs            0 / 0 / 1 cobs
 *
 * Doubling the clock makes each transfer faster and each BATCH proportionally
 * smaller -- the host drains the far chip sooner, so it finds less waiting --
 * and the fixed cost per transaction eats the difference. The
 * ceiling is not this number: it is the co-processor's framing, which produces
 * about 4900 frames in two seconds either way.
 *
 * (The one damaged frame is the same on both, in the same run, and is the
 * benchmark's own edge: the window closes mid-frame and the next one's first
 * delimiter closes the fragment. It is not the bus.)
 *
 * Raise this when the far chip can fill it, and measure again -- not before. */
#define LINK_KHZ 20000

/* SLCHOST_SLC0_RX_NEW_PACKET_INT, from the co-processor's sdio_slc_host_reg.h.
 * Named here rather than included because that header is the C6's, and this is
 * the P4's build. */
#define LINK_INT_NEW_PACKET (1u << 23)

/* THE SLAVE'S SIDE OF THE READ, ADDRESSED DIRECTLY.
 *
 * These are the same three numbers ESSL uses internally and esp-hosted spells
 * out; they are here because the read below does not go through ESSL. See
 * the comment on link_take() for why.
 *
 * LINK_PKT_LEN_REG  the running total of bytes the slave has published, in
 *                   function 1's address space. It only ever counts up, and
 *                   wraps at LINK_BYTE_MAX.
 * LINK_CMD53_END    reads are addressed BACKWARDS from here: the address is
 *                   the end minus the length, which is how the slave learns
 *                   how much of its stream the host is claiming. */
#define LINK_PKT_LEN_REG 0x060
#define LINK_CMD53_END   0x1F800
#define LINK_BYTE_MAX    0x100000
#define LINK_BYTE_MASK   0x0FFFFF

/* The co-processor's receive buffers are 512 bytes and a rid_link frame fits
 * one of them, asserted at its end. Sending more per packet would make it
 * reassemble. */
/* One frame, and a frame is an Ethernet payload now. This is the P4 -> C6
 * direction and it is a CONTRACT: it must equal RECV_BUF_SIZE in the
 * co-processor's link.c, because ESSL counts the far side's buffers in units
 * of it. It is not the size of anything read in the other direction -- that is
 * READ_MAX, below, and the two are deliberately different now. */
#define PACKET_MAX 1600

/* HOW MUCH TO TAKE PER TRANSACTION, C6 -> P4. Not the size of a frame.
 *
 * MEASURED on this board at 20 MHz, 4-bit, reading raw blocks:
 *
 *      512 B per transfer -> 1.70 MB/s   (301 us of transaction)
 *     1536 B per transfer -> 2.54 MB/s
 *     4096 B per transfer -> 3.43 MB/s  (1193 us)
 *     8192 B per transfer -> 6.97 MB/s  (1175 us)
 *
 * 4096 and 8192 take the SAME time as each other for twice the data, which
 * says the transaction is the cost and the bytes inside it are nearly free.
 * Eight kilobytes is where doubling stops paying for itself; past it we would
 * be spending scarce internal DMA memory to buy very little.
 *
 * There is more than one frame to collect only because the co-processor
 * sends in stream mode -- SDIO_SLAVE_SEND_STREAM in its link.c. In packet mode
 * the length register never offers more than a single frame however large a
 * buffer is held up to it. */
#define READ_MAX 8192

/* Transfers are read and written by DMA, so the buffers are internal, aligned
 * and long-lived rather than stack arrays. Short packets still take the host's
 * bounce buffer -- see the flags in bus_up() -- but the receive path moves whole
 * blocks and this keeps it out of that copy. */
#define DMA_ALIGN   128
#define ALIGN_UP(n) (((n) + DMA_ALIGN - 1) / DMA_ALIGN * DMA_ALIGN)

static sdmmc_card_t s_card;
static essl_handle_t s_essl;
static bool s_up;
static bool s_slot_up;   /* slot 1 is ours to deinitialise: see coproc_stop() */
static uint8_t s_seq;

/* The receiver is per-link, not per-boot. A link torn down mid-frame leaves a
 * partial one in here, and the next link's first frame would be appended to it
 * and fail its CRC -- a fresh co-processor answering a question that arrived
 * corrupted. coproc_start() resets it. */
static rid_link_rx_t s_rx;


/* HOW MANY BYTES WE HAVE CLAIMED OF THE SLAVE'S STREAM, and the reason this
 * file keeps its own copy: the read path below does not go through ESSL, so
 * ESSL's rx_got_bytes does not advance and cannot be asked. It wraps exactly
 * where the slave's counter wraps. Reset with the receiver in coproc_start(),
 * because a power-cycled co-processor starts counting from zero and a stale
 * total here would make every length come out as nonsense. */
static uint32_t s_rx_taken;

/* A cache-line aligned home for register reads. sdmmc refuses a DMA transfer
 * whose buffer or LENGTH is not a multiple of the cache line and falls back to
 * copying through the driver's bounce buffer; four bytes can never satisfy the
 * length half of that test, so this is read a whole line at a time and the
 * first word taken out of it. */
#define LINK_REG_READ 64
static uint8_t *s_reg;

/* THE LINK'S OWN BUFFERS, TAKEN AT BOOT AND KEPT (coproc_init()). Asked for at
 * the first use instead, they are asked for whenever a radio first wakes the
 * co-processor, and with every radio off that is an app opening an I/Q
 * session: measured on V1, the largest DMA block left by then is 6 KB, the
 * receive buffer does not fit, and every request fails on a link that is up. */
static uint8_t *s_pkt;        /* pump(): READ_MAX */
static uint8_t *s_req_frame;  /* request(): one frame */
static uint8_t *s_mode_frame; /* coproc_set_mode(): one frame */
#define FRAME_BUF ALIGN_UP(RID_LINK_FRAME_MAX + 4)

/* The buffer, allocated if coproc_init() could not. */
static bool dma_buf(uint8_t **buf, size_t size)
{
    if (!*buf) {
        *buf = heap_caps_aligned_alloc(DMA_ALIGN, size, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!*buf) {
            ESP_LOGE(TAG, "no DMA memory for a %u-byte link buffer (largest block %u)", (unsigned)size,
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
        }
    }
    return *buf != NULL;
}

void coproc_init(void)
{
    dma_buf(&s_pkt, ALIGN_UP(READ_MAX));
    dma_buf(&s_req_frame, FRAME_BUF);
    dma_buf(&s_mode_frame, FRAME_BUF);
    dma_buf(&s_reg, LINK_REG_READ);
}

/* What coproc_link_test() counts. Kept here rather than passed down because
 * the counting happens in two different places -- the wire figures in
 * link_take(), the frame figures in pump()'s dispatch -- and threading a
 * context through both for a diagnostic would cost more than it is worth. */
static uint32_t s_test_frames, s_test_payload, s_wire_bytes, s_wire_reads;

/* ONE BUS, TWO TASKS, AND A LOCK BETWEEN THEM.
 *
 * Every static buffer and every ESSL counter in this file assumes one task at a
 * time, and carrying an Ethernet interface adds a second: esp_netif transmits
 * from lwIP's task, whenever lwIP has something to send, while the owner is in
 * the middle of reading. ESSL keeps its own count of the slave's free buffers,
 * and two tasks updating it leaves one believing there are none, for ever: the
 * P4 stops transmitting, no acknowledgements go back, and a download stops dead
 * (seen as frames out to the air frozen while frames in kept arriving).
 *
 * Per OPERATION, not per pump: a pump holds this only for the length of one
 * read, because holding it for a whole poll budget would be a transmit waiting
 * two hundred milliseconds behind a receive that has nothing to do. */
static SemaphoreHandle_t s_bus;

static inline bool bus_lock(uint32_t ms)
{
    return s_bus != NULL && xSemaphoreTakeRecursive(s_bus, pdMS_TO_TICKS(ms)) == pdTRUE;
}
static inline void bus_unlock(void)
{
    xSemaphoreGiveRecursive(s_bus);
}
static uint32_t s_polls, s_waits, s_us_avail, s_us_take, s_us_wait, s_us_parse;

static bool bus_up(void)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    /* ALLOC_ALIGNED_BUF IS NOT OPTIONAL FOR SHORT PACKETS.
     *
     * sdmmc checks the buffer with the host's own alignment callback, and that
     * callback is given the length as well as the address:
     *
     *     is_aligned = host.check_buffer_alignment(slot, datap, buflen);
     *     if (datalen > 0 && !is_aligned)
     *         if (datalen > SDMMC_IO_BLOCK_SIZE || host.dma_aligned_buffer == NULL)
     *             return ESP_ERR_INVALID_ARG;  // "unaligned buffer while
     *                                          //  ALLOC_ALIGNED_BUF not set"
     *
     * A request frame is nine bytes. No amount of care with the address makes
     * a nine-byte length satisfy a cache-line check, so every short packet
     * needs the driver's bounce buffer -- and the driver only allocates one if
     * this flag asks for it. Assigning to .flags instead of OR-ing into them
     * dropped it, and the failure surfaced as ESP_ERR_INVALID_ARG from a send,
     * which reads as a rejected packet rather than a missing buffer. */
    host.flags |= SDMMC_HOST_FLAG_4BIT | SDMMC_HOST_FLAG_ALLOC_ALIGNED_BUF;
    host.max_freq_khz = LINK_KHZ;
    host.slot = SDMMC_HOST_SLOT_1;

    sdmmc_slot_config_t slot = {
        .clk = PIN_CLK,
        .cmd = PIN_CMD,
        .d0 = PIN_D0,
        .d1 = PIN_D1,
        .d2 = PIN_D2,
        .d3 = PIN_D3,
        .cd = SDMMC_SLOT_NO_CD,
        .wp = SDMMC_SLOT_NO_WP,
        .width = 4,
        .flags = SDMMC_SLOT_FLAG_INTERNAL_PULLUP,
    };

    if (sdmmc_host_init() != ESP_OK) {
        return false;
    }
    if (sdmmc_host_init_slot(SDMMC_HOST_SLOT_1, &slot) != ESP_OK) {
        return false;
    }
    s_slot_up = true;
    if (sdmmc_card_init(&host, &s_card) != ESP_OK) {
        ESP_LOGE(TAG, "the co-processor did not enumerate");
        return false;
    }

    if (!dma_buf(&s_reg, LINK_REG_READ)) {
        return false;
    }
    /* Recursive: request() takes it to send and then calls pump(), which takes
     * it again to read the answer. */
    if (s_bus == NULL) {
        s_bus = xSemaphoreCreateRecursiveMutex();
        if (s_bus == NULL) {
            return false;
        }
    }

    const essl_sdio_config_t cfg = {.card = &s_card, .recv_buffer_size = PACKET_MAX};
    if (essl_sdio_init_dev(&s_essl, &cfg) != ESP_OK) {
        return false;
    }
    if (essl_init(s_essl, 1000) != ESP_OK) {
        return false;
    }
    if (essl_wait_for_ready(s_essl, 5000) != ESP_OK) {
        return false;
    }

    /* LET THE FAR CHIP KNOCK, INSTEAD OF ASKING IT EVERY 20 ms.
     *
     * SDIO has an interrupt line -- DAT1, which this slot already wires -- and
     * the slave drives it when it publishes a packet. Two things have to be
     * true for that to reach us, and neither is on by default:
     *
     *   sdmmc_io_enable_int()  reconfigures D1 as INPUT_OUTPUT so the host can
     *                          read its level; without it sdmmc_io_wait_int()
     *                          answers ESP_ERR_NOT_SUPPORTED.
     *   essl_set_intr_ena()    writes the slave's own enable mask at 0xDC.
     *                          Un-set, the status bit is raised inside the C6
     *                          and never pulls the line.
     *
     * Bit 23 is SLCHOST_SLC0_RX_NEW_PACKET_INT -- "the slave has published
     * something" -- confirmed in the C6's own sdio_slc_host_reg.h and the same
     * bit esp-hosted waits on.
     *
     * NEITHER FAILURE IS FATAL, DELIBERATELY. If this does not take, pump()
     * polls: its wait has a timeout, so the worst case is the polling
     * interval rather than a link that never wakes. */
    if (sdmmc_io_enable_int(&s_card) != ESP_OK) {
        ESP_LOGW(TAG, "no SDIO interrupt line; falling back to polling");
    } else if (essl_set_intr_ena(s_essl, LINK_INT_NEW_PACKET, 200) != ESP_OK) {
        ESP_LOGW(TAG, "the co-processor would not enable its interrupt; polling");
    }

    return true;
}

/* --- the read path, off ESSL ---------------------------------------------
 *
 * ESSL IS STILL THE SEND PATH AND STILL OWNS THE REGISTERS. Only the bulk read
 * moved, and it moved for one reason that its API cannot express: a read whose
 * length is not a multiple of 512 costs TWO SDIO transactions, a block-mode one
 * for the whole blocks and a byte-mode one for the tail --
 *
 *     int block_n = len_remain / block_size;
 *     if (block_n != 0) ... sdmmc_io_read_blocks(...)
 *     else              ... sdmmc_io_read_bytes(...)
 *
 * -- and a COBS-framed stream almost never lands on a 512-byte boundary. The
 * transaction is the cost on this bus, not the bytes inside it, so that tail
 * is close to half a transfer for a handful of bytes.
 *
 * So, as esp-hosted does (H_SDIO_RX_BLOCK_ONLY_XFER), ask for the
 * length rounded UP to a whole number of blocks. The slave pads what it does
 * not have with zeros, and zeros are what COBS uses as its frame delimiter, so
 * the padding is not merely harmless here -- the decoder steps over it.
 *
 * That cannot be done through essl_get_packet(), which refuses to read more
 * than the slave says is available, and it cannot be done behind ESSL's back
 * either: essl_sdio_get_packet() adds whatever it read to its own byte
 * counter, so a padded read would desynchronise the count and every length
 * after it (reading raw blocks beside ESSL leaves the next ESSL pass reading
 * windows of zeros: CRC failures and not one frame). So the counter lives
 * here, and ESSL's copy of it is not consulted. */
static bool link_avail(uint32_t *out)
{
    if (sdmmc_io_read_bytes(&s_card, 1, LINK_PKT_LEN_REG, s_reg, LINK_REG_READ) != ESP_OK) {
        return false;
    }

    uint32_t total;
    memcpy(&total, s_reg, sizeof total);
    total &= LINK_BYTE_MASK;

    /* Both counters wrap, and the slave's may have wrapped since ours did, so
     * the difference is taken modulo the wrap rather than subtracted. */
    *out = (total + LINK_BYTE_MAX - s_rx_taken) % LINK_BYTE_MAX;
    return true;
}

static bool link_take(uint8_t *buf, uint32_t len)
{
    /* Rounded up, never down: the address carries the REAL length -- that is
     * how the slave knows how much of its stream we are claiming -- while the
     * transfer carries the padded one. Claiming the padding would advance the
     * far side past data it never sent. */
    const uint32_t blocks = (len + 511u) & ~511u;

    if (sdmmc_io_read_blocks(&s_card, 1, LINK_CMD53_END - len, buf, blocks) != ESP_OK) {
        return false;
    }

    s_rx_taken = (s_rx_taken + len) % LINK_BYTE_MAX;
    s_wire_bytes += blocks;   /* what the bus really moved, padding and all */
    s_wire_reads++;
    return true;
}

bool coproc_start(void)
{
    if (s_up) {
        return true;
    }

    /* FROM COLD, ALWAYS. Whatever was on the other side was mid-conversation
     * with somebody -- the factory firmware, a previous run of ours, an
     * interrupted update -- and there is no message that means "forget all
     * that". The rail is the only reset the P4 has. */
    board_coproc_power(false);
    vTaskDelay(pdMS_TO_TICKS(50));
    board_coproc_power(true);
    vTaskDelay(pdMS_TO_TICKS(1500));      /* its own boot, before the bus */

    rid_link_rx_init(&s_rx);
    s_rx_taken = 0;                       /* the far chip just started counting */
    if (!bus_up()) {
        coproc_stop();
        return false;
    }
    s_up = true;
    ESP_LOGI(TAG, "link up");
    return true;
}

static coproc_periph_cb s_on_periph;

void coproc_stop(void)
{
    if (s_essl) {
        essl_sdio_deinit_dev(s_essl);
        s_essl = NULL;
    }

    /* OUR SLOT, NEVER THE PERIPHERAL.
     *
     * sdmmc_host_deinit() is not the opposite of sdmmc_host_init(): it walks
     * every slot on the controller and tears the whole thing down --
     *
     *     for (int slot = 0; slot < SOC_SDMMC_NUM_SLOTS; slot++)
     *         if (sdmmc_host_slot_initialized(slot))
     *             sdmmc_host_deinit_slot_internal(slot);
     *     sdmmc_host_deinit_internal();
     *
     * -- and slot 0 is the mounted microSD. Calling it here killed the card
     * every time the co-processor was put away: the first visit to the screen
     * worked, and the second rebooted the device the moment it stat()ed the
     * image on /sdcard. The controller is shared, so it is never ours to
     * deinitialise. sdmmc_host_init() is idempotent -- it says so and returns
     * ESP_OK when the card already brought it up -- so bringing the link up
     * again simply re-uses it.
     *
     * AND ONLY ONCE PER INIT. sdmmc_host_deinit_slot() counts slots, not which
     * one: a second call takes the card's own count and shuts the controller
     * down under it, and the next file operation asserts on a freed mutex.
     * Two owners putting the link away one after the other is normal. */
    if (s_slot_up) {
        s_slot_up = false;
        sdmmc_host_deinit_slot(SDMMC_HOST_SLOT_1);
    }

    /* sdmmc_card_init() allocates this when ALLOC_ALIGNED_BUF is set and
     * nothing in IDF ever frees it -- its own SDIO test frees it by hand.
     * Without this, every open of the screen leaked 512 bytes of DMA-capable
     * internal memory, which is the scarcest kind on this board. */
    free(s_card.host.dma_aligned_buffer);
    s_card.host.dma_aligned_buffer = NULL;

    board_coproc_power(false);
    const bool was_up = s_up;
    s_up = false;

    /* Whatever the peripheral was doing ended with the power, and the chip
     * cannot say so itself. */
    if (was_up && s_on_periph) {
        const rid_link_periph_t off = {.state = RID_LINK_PERIPH_OFF, .why = RID_LINK_PERIPH_WHY_NONE};
        s_on_periph(&off);
    }
}

bool coproc_is_up(void)
{
    return s_up;
}

/* One request, one reply. The link is otherwise C6->P4 telemetry, so nothing
 * else is competing for the reply and a straight round trip is honest. */
/* ONE READER, THREE KINDS OF FRAME.
 *
 * Everything the co-processor says arrives on the same channel: the greeting,
 * the STATUS heartbeat, a stream of observations, and the answer to whatever
 * was last asked. A reader that knows about only one of those throws the rest
 * away -- which is how the version query once discarded the greeting it was
 * waiting behind. So there is one reader, and it dispatches.
 *
 * `op` is the request being waited for, or NO_OP when nothing is. */
#define NO_OP 0xFF

/* HOW LONG TO WAIT WHEN THE LINK IS QUIET -- a ceiling, not an interval.
 *
 * bus_up() enables the slave's new-packet interrupt, so the wait ends the
 * moment the far chip has something, and this only bounds it if that interrupt
 * never comes -- a co-processor that refused the enable, or a host that has no
 * line to watch. Then the link polls every twenty milliseconds, which is why
 * this is twenty and not two hundred. */
#define POLL_IDLE_MS 20

typedef enum {
    PUMP_ANSWERED,
    PUMP_DRY,
    PUMP_FAILED
} pump_t;

static coproc_obs_cb s_on_obs;
static coproc_eth_cb s_on_eth;
static coproc_sta_cb s_on_sta;
static coproc_periph_data_cb s_on_periph_data;
static rid_link_status_t s_status;
static bool s_have_status;

static void wait_for_packet(void)
{
    const int64_t t_w = esp_timer_get_time();
    if (bus_lock(200)) {
        essl_clear_intr(s_essl, LINK_INT_NEW_PACKET, 0);
        bus_unlock();
    }
    /* NOT UNDER THE LOCK. This is a wait, and a transmit behind it would
     * be a packet held back for as long as the far side has nothing to
     * say -- which is exactly when a transmit is most worth sending. */
    essl_wait_int(s_essl, POLL_IDLE_MS);
    s_us_wait += (uint32_t)(esp_timer_get_time() - t_w);
    s_waits++;
}

/* An observation, to whoever listens for them. */
static void obs_dispatch(const rid_link_hdr_t *hdr, const uint8_t *rxbody)
{
    if (!s_on_obs) {
        return;
    }
    coproc_obs_t o = {.kind = hdr->type};
    bool ok = false;
    switch (hdr->type) {
    case RID_LINK_MSG_BLE_OBS:
        ok = rid_link_ble_obs_decode(rxbody, hdr->len, &o.ble);
        break;
    case RID_LINK_MSG_WIFI_OBS:
        ok = rid_link_wifi_obs_decode(rxbody, hdr->len, &o.wifi);
        break;
    case RID_LINK_MSG_ODID:
        ok = rid_link_odid_decode(rxbody, hdr->len, &o.odid);
        break;
    case RID_LINK_MSG_GATT:
        ok = rid_link_gatt_decode(rxbody, hdr->len, &o.gatt);
        break;
    default:
        break;
    }
    if (ok) {
        s_on_obs(&o);
    }
}

/* A reply: the answer to op, or to something else. */
static pump_t rsp_dispatch(const rid_link_hdr_t *hdr, const uint8_t *rxbody, uint8_t op, uint8_t *status,
    uint8_t *out, size_t *outlen)
{
    if (op == NO_OP || hdr->len < 2) {
        return PUMP_DRY;
    }
    if (rxbody[0] != op) {
        return PUMP_DRY;      /* an answer to something else */
    }
    if (status) {
        *status = rxbody[1];
    }
    if (out && outlen) {
        const size_t extra = hdr->len - 2;
        if (extra > *outlen) {
            return PUMP_FAILED;
        }
        memcpy(out, rxbody + 2, extra);
        *outlen = extra;
    }
    return PUMP_ANSWERED;
}

/* Routes one frame from the co-processor. PUMP_DRY: not the answer awaited, keep reading. */
static pump_t frame_dispatch(const rid_link_hdr_t *hdr, const uint8_t *rxbody, uint8_t op, uint8_t *status,
    uint8_t *out, size_t *outlen)
{
    switch (hdr->type) {
    case RID_LINK_MSG_STATUS:
        /* The greeting is a version string, the heartbeat is a packed
         * status. Both are STATUS, told apart by length -- the
         * greeting predates the struct and is what an older
         * co-processor sends. */
        if (hdr->len >= RID_LINK_STATUS_LEN && rid_link_status_decode(rxbody, hdr->len, &s_status)) {
            s_have_status = true;
        } else {
            ESP_LOGI(TAG, "co-processor says: %.*s", (int)hdr->len, rxbody);
        }
        return PUMP_DRY;

    case RID_LINK_MSG_LOG:
        /* Printed beside the P4's own, tagged so it is never mistaken
         * for it. The co-processor has no console of its own. */
        ESP_LOGI(TAG, "c6| %.*s", (int)hdr->len, rxbody);
        return PUMP_DRY;

    case RID_LINK_MSG_BLE_OBS:
    case RID_LINK_MSG_WIFI_OBS:
    case RID_LINK_MSG_ODID:
    case RID_LINK_MSG_GATT:
        obs_dispatch(hdr, rxbody);
        return PUMP_DRY;

    case RID_LINK_MSG_ETH:
        /* Straight through. No table, no copy, no queue of our own:
         * the netif below takes it into lwIP and everything past that
         * is somebody else's buffer discipline. */
        if (s_on_eth) {
            s_on_eth(rxbody, hdr->len);
        }
        return PUMP_DRY;

    case RID_LINK_MSG_STA: {
        if (!s_on_sta) {
            return PUMP_DRY;
        }
        rid_link_sta_t st;
        if (rid_link_sta_decode(rxbody, hdr->len, &st)) {
            s_on_sta(&st);
        }
        return PUMP_DRY;
    }

    case RID_LINK_MSG_PERIPH: {
        rid_link_periph_t p;
        if (s_on_periph && rid_link_periph_decode(rxbody, hdr->len, &p)) {
            s_on_periph(&p);
        }
        return PUMP_DRY;
    }

    case RID_LINK_MSG_PERIPH_DATA:
        if (s_on_periph_data) {
            s_on_periph_data(rxbody, hdr->len);
        }
        return PUMP_DRY;

    case RID_LINK_MSG_LINK_TEST:
        /* Filler. Counted and dropped -- see coproc_link_test(). */
        s_test_frames++;
        s_test_payload += hdr->len;
        return PUMP_DRY;

    case RID_LINK_MSG_RSP:
        return rsp_dispatch(hdr, rxbody, op, status, out, outlen);

    default:
        return PUMP_DRY;
    }
}

/* A DEADLINE, NOT A PACKET COUNT.
 *
 * This gave up after eight packets, which was fine while the co-processor only
 * spoke when spoken to. Once it streamed its own log and a sighting every few
 * milliseconds, eight packets was a few milliseconds of somebody else's
 * traffic: an update's final reply arrived ninth and the transfer was reported
 * as a link failure while the image was in fact being verified. What the
 * caller means is "wait this long for my answer", and other traffic is not a
 * reason to stop waiting -- it is the reason to keep reading. */
static pump_t pump(
    uint32_t budget_ms, uint32_t wait_ms, uint8_t op, uint8_t *status, uint8_t *out, size_t *outlen)
{
    const int64_t deadline = esp_timer_get_time() + (int64_t)budget_ms * 1000;
    if (!dma_buf(&s_pkt, ALIGN_UP(READ_MAX))) {
        return PUMP_FAILED;
    }
    uint8_t *const pkt = s_pkt;
    /* Static for the same reason as the scratch above: one reader. */
    static uint8_t rxbody[RID_LINK_PAYLOAD_MAX];
    rid_link_hdr_t hdr;

    for (;;) {
        if (esp_timer_get_time() > deadline) {
            break;
        }

        /* ASK HOW MUCH IS THERE, THEN TAKE ALL OF IT IN ONE TRANSACTION.
         *
         * essl_get_packet() asking for a whole buffer costs two transactions it
         * does not need: it re-reads the length register on every call, because
         * ESSL does that whenever its cached count is short of the size asked
         * for and a whole buffer always is; and it splits the read in two
         * whenever the length is not a multiple of 512, which for a COBS stream
         * is nearly always.
         *
         * MEASURED, C6 -> P4 at 20 MHz: reading raw 1536-byte blocks ran at
         * 2.54 MB/s and the same 1536 bytes through ESSL at 1.27 MB/s. Exactly
         * half, which is what one extra transaction costs when the transaction
         * is the expense and the bytes are nearly free.
         *
         * So the length is asked for once and the answer is taken whole, in a
         * single block-mode read -- see link_avail() and link_take().
         *
         * AND NOTHING BLOCKS ON ESSL. Its timeout is a spin:
         *
         *     do { err = update_rx_data_size(args, wait_remain_ms); ...
         *     } while (wait_remain_ms > 0);
         *
         * and update_rx_data_size() ignores the argument entirely. Asking it to
         * wait 200 ms was asking it to hammer the bus with register reads for
         * 200 ms -- MEASURED at 74% of a core with the device idle, at LVGL's
         * priority. The waiting is done below, on the interrupt. */
        uint32_t avail = 0;
        const int64_t t_a = esp_timer_get_time();
        if (!bus_lock(200)) {
            continue;          /* somebody else is mid-transfer */
        }
        const bool ok_avail = link_avail(&avail);
        bus_unlock();
        s_us_avail += (uint32_t)(esp_timer_get_time() - t_a);
        s_polls++;
        if (!ok_avail) {
            return op == NO_OP ? PUMP_DRY : PUMP_FAILED;
        }

        if (avail == 0) {
            /* NOTHING YET -- SO WAIT TO BE TOLD, not on a timer.
             *
             * The interrupt is level-held: the slave pulls DAT1 low and leaves
             * it there until the status bit is cleared, so clearing is what
             * arms the next wait. Skip it and sdmmc_io_wait_int() sees a line
             * that is already low and returns instantly, forever -- the busy
             * spin this whole path exists to avoid.
             *
             * Clearing before waiting rather than after leaves one narrow race:
             * a packet published between the length read above and this clear
             * raises a bit we then wipe, and is not seen until the wait times
             * out. That is bounded by POLL_IDLE_MS, the polling latency, so the
             * rare case is a short delay rather than a stall. */
            wait_for_packet();
            continue;
        }

        /* More than a bufferful is not a problem and not an error: what is
         * left stays in the slave's stream and the next pass round this loop
         * claims it. READ_MAX is a whole number of blocks, so the rounding
         * inside link_take() can never overrun the buffer. */
        if (avail > READ_MAX) {
            avail = READ_MAX;
        }

        const size_t got = avail;
        const int64_t t_t = esp_timer_get_time();
        if (!bus_lock(200)) {
            continue;
        }
        const bool ok_take = link_take(pkt, avail);
        bus_unlock();
        s_us_take += (uint32_t)(esp_timer_get_time() - t_t);
        if (!ok_take) {
            return op == NO_OP ? PUMP_DRY : PUMP_FAILED;
        }
        const int64_t t_p = esp_timer_get_time();

        /* A BLOCK AT A TIME. This fed rid_link_rx_byte() one byte per call, and
         * with 6 KB arriving per read that was six thousand cross-module calls
         * to append single bytes -- MEASURED at 216 us of the 267 us it took to
         * parse a frame, against 50 us for the COBS and CRC passes that are the
         * actual work. Identical decoding; test/host asserts that directly. */
        /* THE WHOLE READ, EVEN PAST THE ANSWER. The frames behind the reply in
         * this read are frames like any other -- a file-service byte, an
         * Ethernet frame -- and returning at the reply threw them away with
         * no error anywhere: measured on V1, one 244-byte Bluetooth frame in
         * 903 lost and the copy stalled. So the rest is dispatched as
         * unsolicited traffic and the answer returned after. */
        pump_t answer = PUMP_DRY;
        for (size_t i = 0; i < got;) {
            bool have = false;
            i += rid_link_rx_block(&s_rx, pkt + i, got - i, &hdr, rxbody, &have);
            if (!have) {
                continue;
            }

            const pump_t r = frame_dispatch(&hdr, rxbody, answer == PUMP_DRY ? op : NO_OP, status, out, outlen);
            if (r != PUMP_DRY && answer == PUMP_DRY) {
                answer = r;
            }
        }
        s_us_parse += (uint32_t)(esp_timer_get_time() - t_p);
        if (answer != PUMP_DRY) {
            return answer;
        }
    }
    if (op != NO_OP) {
        ESP_LOGW(TAG, "no reply to request 0x%02x in %ums", op, (unsigned)budget_ms);
    }
    return (op == NO_OP) ? PUMP_DRY : PUMP_FAILED;
}

static bool request(uint8_t op, const void *arg, size_t arglen, uint8_t *status, uint8_t *out, size_t *outlen,
    uint32_t wait_ms)
{
    static uint8_t body[RID_LINK_BODY_MAX];
    if (arglen + 1 > sizeof body) {
        ESP_LOGE(TAG, "op %u: %u bytes is more than a frame holds", op, (unsigned)arglen);
        return false;
    }
    body[0] = op;
    if (arglen) {
        memcpy(body + 1, arg, arglen);
    }

    /* essl rounds the length up to four and reads that much, so this is a real
     * buffer of a known size rather than whatever the stack happens to hold. */
    if (!dma_buf(&s_req_frame, FRAME_BUF)) {
        return false;
    }
    uint8_t *const frame = s_req_frame;
    /* Static: one task owns this link at a time -- svc_scan's, or whoever has
     * borrowed it -- which is the same invariant svc_scan_link_borrow() exists
     * to keep. */
    static uint8_t scratch[RID_LINK_PAYLOAD_MAX];
    const size_t n = rid_link_frame(
        RID_LINK_MSG_REQ, s_seq++, body, arglen + 1, frame, RID_LINK_FRAME_MAX, scratch, sizeof scratch);
    if (n == 0) {
        ESP_LOGE(TAG, "op %u: could not frame %u bytes", op, (unsigned)arglen);
        return false;
    }
    /* SAY WHICH HALF FAILED. A send that never left and a reply that never
     * came look identical from the caller, and the co-processor's registers
     * report zero packets in either way. */
    if (!bus_lock(1000)) {
        return false;
    }
    const esp_err_t sent = essl_send_packet(s_essl, frame, n, wait_ms);
    bus_unlock();
    if (sent != ESP_OK) {
        ESP_LOGE(TAG, "send of %u bytes failed: %s", (unsigned)n, esp_err_to_name(sent));
        return false;
    }

    /* OTA_DATA is answered only on failure -- acknowledging every chunk would
     * halve the throughput of an update that already crawls. A caller that
     * wants no reply passes NULL. */
    if (!status) {
        return true;
    }

    /* DRAIN UNTIL THE ANSWER, DO NOT READ ONCE.
     *
     * The co-processor greets the link the moment it is up -- a STATUS frame
     * carrying its firmware version -- and anything else it has to say arrives
     * on the same channel. Reading a single packet and discarding it for not
     * being the reply threw that greeting away AND left the request
     * unanswered.
     *
     * Worse, it stalled the far side: sdio_slave_transmit() blocks until the
     * host takes the packet, so a greeting nobody reads holds the
     * co-processor's main loop before it ever reaches its first request. The
     * link came up, the version query timed out, and both were the same
     * unread frame. */

    return pump(wait_ms, wait_ms, op, status, out, outlen) == PUMP_ANSWERED;
}

/* THE SIDE CHANNEL, read from the host.
 *
 * The co-processor cannot speak: its SDIO slave holds GPIO16 and 17, which are
 * UART0's pins. These four registers travel over the same bus but not the
 * packet path, so they report on the mechanism being debugged instead of
 * sharing its fate. */
void coproc_report(void)
{
    if (!s_up) {
        ESP_LOGW(TAG, "no link to report on");
        return;
    }

    static const char *stage_name[] = {
        "(nothing)",
        "boot",
        "link up",
        "greeted",
        "looping",
        "got a frame",
        "replied",
        "mode set",
        "ble port up",
        "ble task",
        "ble synced",
        "listening",
    };
    uint8_t stage = 0;
    uint8_t rx = 0;
    uint8_t frames = 0;
    uint8_t tx = 0;
    if (!bus_lock(500)) {
        ESP_LOGW(TAG, "the link is busy");
        return;
    }
    essl_read_reg(s_essl, 0, &stage, 200);
    essl_read_reg(s_essl, 1, &rx, 200);
    essl_read_reg(s_essl, 2, &frames, 200);
    essl_read_reg(s_essl, 3, &tx, 200);
    uint8_t log_in = 0;
    uint8_t log_out = 0;
    essl_read_reg(s_essl, 4, &log_in, 200);
    essl_read_reg(s_essl, 5, &log_out, 200);
    bus_unlock();

    /* Bound from the table, not from a number typed beside it. The two drifted
     * the moment the radio's stages were added, and every new stage printed as
     * "?" -- a diagnostic that had the answer and would not say it. */
    const size_t names = sizeof stage_name / sizeof stage_name[0];
    ESP_LOGW(TAG,
        "co-processor: stage %u (%s), %u packets in, %u frames "
        "decoded, %u frames out, %u log lines -> %u frames",
        stage, stage < names ? stage_name[stage] : "?", rx, frames, tx, log_in, log_out);
}

/* Mirrors LINK_STAGE_LINK_UP in coproc/firmware/main/link.h: the stage our
 * firmware writes the moment its SDIO slave starts, before the host can
 * enumerate it. */
#define LINK_STAGE_LINK_UP 2

/* Once foreign, foreign until the P4 restarts: replacing that firmware takes a
 * USB-TTL flash, and the P4 runs its preparation image for that. */
static bool s_foreign;

bool coproc_foreign(void)
{
    return s_foreign;
}

coproc_fw_t coproc_identify(char *hint, size_t cap)
{
    if (hint && cap) {
        hint[0] = '\0';
    }
    if (!s_up || !bus_lock(500)) {
        return COPROC_FW_UNKNOWN;
    }

    /* THE STAGE REGISTER IS OURS ALONE. Our firmware writes it before its slave
     * can be enumerated, and a power cycle -- which coproc_start() always does
     * -- clears it, so a chip that enumerates and leaves it at zero is not
     * running our firmware, whatever else it is. */
    uint8_t stage = 0;
    const bool read = essl_read_reg(s_essl, 0, &stage, 200) == ESP_OK;

    /* Whatever it pushed unasked. LILYGO's ESP-AT slave announces itself in
     * text; kept only to name it in the log, never as the verdict. */
    uint32_t avail = 0;
    if (hint && cap > 1 && link_avail(&avail) && avail > 0) {
        if (avail > 512) {
            avail = 512;
        }
        uint8_t *raw = heap_caps_aligned_alloc(DMA_ALIGN, 512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (raw && link_take(raw, avail)) {
            size_t n = 0;
            for (uint32_t i = 0; i < avail && n + 1 < cap; i++) {
                const uint8_t c = raw[i];
                if (c >= 0x20 && c < 0x7f) {
                    hint[n++] = (char)c;
                } else if (n > 0 && hint[n - 1] != ' ') {
                    hint[n++] = ' ';
                }
            }
            while (n > 0 && hint[n - 1] == ' ') {
                n--;
            }
            hint[n] = '\0';
        }
        free(raw);
    }
    bus_unlock();

    ESP_LOGW(TAG, "identify: stage register %s %u, %u bytes unasked%s%s", read ? "=" : "unreadable,", stage,
        (unsigned)avail, hint && hint[0] ? ": " : "", hint ? hint : "");
    if (!read) {
        return COPROC_FW_UNKNOWN;
    }
    if (stage >= LINK_STAGE_LINK_UP) {
        return COPROC_FW_OURS;
    }
    s_foreign = true;
    return COPROC_FW_FOREIGN;
}

bool coproc_log_tail(char *out, size_t cap)
{
    if (!s_up || !out || cap == 0) {
        return false;
    }
    uint8_t st = 0;
    size_t n = cap - 1;
    if (!request(RID_LINK_REQ_LOG_TAIL, NULL, 0, &st, (uint8_t *)out, &n, 1000) || st != RID_LINK_ST_OK) {
        return false;
    }
    out[n] = '\0';
    return true;
}

bool coproc_version(char *out, size_t cap)
{
    if (!s_up || !out || cap == 0) {
        return false;
    }
    uint8_t st = 0;
    uint8_t buf[64];
    size_t len = sizeof buf;
    if (!request(RID_LINK_REQ_VERSION, NULL, 0, &st, buf, &len, 1000)) {
        return false;
    }
    if (st != RID_LINK_ST_OK) {
        return false;
    }
    if (len >= cap) {
        len = cap - 1;
    }
    memcpy(out, buf, len);
    out[len] = '\0';
    return true;
}

void coproc_on_eth(coproc_eth_cb cb)
{
    s_on_eth = cb;
}
void coproc_on_sta(coproc_sta_cb cb)
{
    s_on_sta = cb;
}

bool coproc_sta_connect(
    const uint8_t *ssid, size_t ssid_len, const char *password, const char *identity, const char *username)
{
    if (!s_up || ssid == NULL || ssid_len == 0 || ssid_len > 32) {
        return false;
    }
    const size_t plen = password ? strlen(password) : 0;
    const size_t ulen = username ? strlen(username) : 0;
    /* No username, no Enterprise: an identity on its own is not a join the
     * far side can make, so it is not sent. */
    const size_t ilen = (ulen && identity) ? strlen(identity) : 0;
    if (plen > RID_LINK_STA_PASS_MAX || ilen > RID_LINK_STA_IDENT_MAX || ulen > RID_LINK_STA_IDENT_MAX) {
        return false;
    }

    const rid_link_sta_join_t j = {
        .ssid = ssid,
        .ssid_len = (uint8_t)ssid_len,
        .pass = (const uint8_t *)password,
        .pass_len = (uint8_t)plen,
        .ident = (const uint8_t *)identity,
        .ident_len = (uint8_t)ilen,
        .user = (const uint8_t *)username,
        .user_len = (uint8_t)ulen,
    };
    uint8_t arg[RID_LINK_STA_JOIN_MAX];
    const size_t n = rid_link_sta_join_encode(&j, arg, sizeof arg);
    if (n == 0) {
        return false;
    }

    uint8_t st = 0;
    if (!request(RID_LINK_REQ_STA_CONNECT, arg, n, &st, NULL, NULL, 3000)) {
        return false;
    }
    if (st != RID_LINK_ST_OK) {
        ESP_LOGE(TAG, "the co-processor would not start the join (status %u)", st);
        return false;
    }
    return true;
}

bool coproc_sta_disconnect(void)
{
    if (!s_up) {
        return false;
    }
    uint8_t st = 0;
    return request(RID_LINK_REQ_STA_DISCONNECT, NULL, 0, &st, NULL, NULL, 2000) && st == RID_LINK_ST_OK;
}

bool coproc_sta_refresh(void)
{
    if (!s_up) {
        return false;
    }
    uint8_t st = 0;
    return request(RID_LINK_REQ_STA_STATUS, NULL, 0, &st, NULL, NULL, 1000) && st == RID_LINK_ST_OK;
}

bool coproc_sta_scan(void)
{
    if (!s_up) {
        return false;
    }
    uint8_t st = 0;
    return request(RID_LINK_REQ_STA_SCAN, NULL, 0, &st, NULL, NULL, 2000) && st == RID_LINK_ST_OK;
}

bool coproc_eth_send(const uint8_t *frame, size_t len)
{
    if (!s_up || frame == NULL || len == 0 || len > RID_LINK_ETH_MAX) {
        return false;
    }

    /* ONE FRAME PER SDIO PACKET, WHICH IS A CONTRACT AND NOT AN ACCIDENT. The
     * co-processor's link_recv() hands every RID_LINK_MSG_ETH in a buffer to
     * the radio, so more than one here would still arrive -- but nothing else
     * on this link survives being batched, and mixing the two rules in one
     * sender is how that stops being true quietly.
     *
     * Static buffers, single writer: the same invariant request() relies on,
     * and svc_scan_link_borrow() is what keeps it. */
    static uint8_t *out;
    if (!out) {
        out = heap_caps_aligned_alloc(
            DMA_ALIGN, ALIGN_UP(RID_LINK_FRAME_MAX + 4), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!out) {
            return false;
        }
    }
    static uint8_t scratch[RID_LINK_PAYLOAD_MAX];

    const size_t n = rid_link_frame(
        RID_LINK_MSG_ETH, s_seq++, frame, len, out, RID_LINK_FRAME_MAX, scratch, sizeof scratch);
    if (n == 0) {
        return false;
    }
    /* A short wait, not none and not forever: ESSL blocks until the far side
     * has a free receive buffer, and the honest answer when it has not is to
     * drop the frame and let the stack above retransmit. Blocking here would
     * stall whichever task is holding the link. */
    if (!bus_lock(100)) {
        return false;
    }
    const esp_err_t rc = essl_send_packet(s_essl, out, n, 20);
    bus_unlock();
    return rc == ESP_OK;
}

bool coproc_link_test(uint32_t ms, coproc_link_test_t *out)
{
    if (!s_up || !out || ms == 0) {
        return false;
    }
    if (ms > 5000) {
        ms = 5000;      /* the far chip clamps here too */
    }

    const uint8_t arg[2] = {(uint8_t)(ms >> 8), (uint8_t)ms};
    uint8_t st = 0;
    if (!request(RID_LINK_REQ_LINK_TEST, arg, sizeof arg, &st, NULL, NULL, 2000)) {
        return false;
    }
    if (st != RID_LINK_ST_OK) {
        /* An older co-processor answers nothing at all to an opcode it does not
         * know, so this is the reply of one that knows and refused. */
        ESP_LOGE(TAG, "the co-processor refused the link test (status %u)", st);
        return false;
    }

    /* ZEROED AFTER THE REQUEST, NOT BEFORE. Sending it and waiting for the
     * answer is itself traffic, and counting that would flatter the result. */
    s_test_frames = s_test_payload = s_wire_bytes = s_wire_reads = 0;
    s_polls = s_waits = s_us_avail = s_us_take = s_us_wait = s_us_parse = 0;
    /* Snapshotted, not zeroed: the receiver's counters belong to the link, not
     * to this measurement, and resetting them would erase evidence of damage
     * that happened before anyone thought to look. */
    const uint32_t crc0 = s_rx.bad_crc;
    const uint32_t cobs0 = s_rx.bad_cobs;
    const uint32_t ver0 = s_rx.bad_ver;
    const uint32_t over0 = s_rx.overruns;
    const int64_t t0 = esp_timer_get_time();

    /* The far side is now spinning on its send queue for `ms`; read for the
     * same window. NO_OP means "dispatch whatever turns up", which is what the
     * counters above hang off. */
    pump(ms, ms, NO_OP, NULL, NULL, NULL);

    out->us = (uint32_t)(esp_timer_get_time() - t0);
    out->frames = s_test_frames;
    out->payload = s_test_payload;
    out->wire = s_wire_bytes;
    out->reads = s_wire_reads;
    out->polls = s_polls;
    out->waits = s_waits;
    out->us_avail = s_us_avail;
    out->us_take = s_us_take;
    out->us_wait = s_us_wait;
    out->us_parse = s_us_parse;
    out->bad_crc = s_rx.bad_crc - crc0;
    out->bad_cobs = s_rx.bad_cobs - cobs0;
    out->bad_ver = s_rx.bad_ver - ver0;
    out->overruns = s_rx.overruns - over0;

    ESP_LOGI(TAG,
        "link test: %u frames, %u B payload, %u B on the wire in "
        "%u reads over %u ms",
        (unsigned)out->frames, (unsigned)out->payload, (unsigned)out->wire, (unsigned)out->reads,
        (unsigned)(out->us / 1000));
    if (out->us) {
        ESP_LOGI(TAG,
            "link test: %.2f MB/s payload, %.2f MB/s on the wire, "
            "%u bytes per read",
            (double)out->payload / out->us, (double)out->wire / out->us,
            (unsigned)(out->reads ? out->wire / out->reads : 0));
        ESP_LOGI(TAG,
            "link test: %u polls (%u empty), avail %uus/call, "
            "take %uus/call, wait %uus/call, parse %uus/call",
            (unsigned)out->polls, (unsigned)out->waits,
            (unsigned)(out->polls ? out->us_avail / out->polls : 0),
            (unsigned)(out->reads ? out->us_take / out->reads : 0),
            (unsigned)(out->waits ? out->us_wait / out->waits : 0),
            (unsigned)(out->reads ? out->us_parse / out->reads : 0));
        ESP_LOGI(TAG, "link test: of %ums -> avail %ums, take %ums, wait %ums, parse %ums",
            (unsigned)(out->us / 1000), (unsigned)(out->us_avail / 1000), (unsigned)(out->us_take / 1000),
            (unsigned)(out->us_wait / 1000), (unsigned)(out->us_parse / 1000));
        ESP_LOGI(TAG, "link test: damaged — crc %u, cobs %u, version %u, overrun %u", (unsigned)out->bad_crc,
            (unsigned)out->bad_cobs, (unsigned)out->bad_ver, (unsigned)out->overruns);
    }
    return true;
}

/* WHERE THE IMAGE COMES FROM IS NOT THE TRANSFER'S BUSINESS. A file on the
 * card and a blob linked into this app are the same 965 KB as far as the far
 * side is concerned, and having one copy of the push means the SD-card route
 * and the built-in one cannot drift in what they verify. */
typedef size_t (*img_read_t)(void *ctx, uint8_t *buf, size_t max);

static size_t read_file(void *ctx, uint8_t *buf, size_t max)
{
    return fread(buf, 1, max, (FILE *)ctx);
}

typedef struct {
    const uint8_t *p;
    size_t left;
} mem_src_t;

static size_t read_mem(void *ctx, uint8_t *buf, size_t max)
{
    mem_src_t *m = ctx;
    const size_t n = m->left < max ? m->left : max;
    memcpy(buf, m->p, n);
    m->p += n;
    m->left -= n;
    return n;
}

static bool update_stream(img_read_t rd, void *ctx, long total, void (*progress)(int pct))
{
    /* THE HASH IS COMPUTED HERE AND CHECKED THERE. The co-processor's
     * bootloader will say the image is not corrupt; it cannot say it is the
     * image this file holds. A transfer that loses a chunk and happens to end
     * on a valid boundary is exactly the sort of thing that boots and then
     * behaves oddly. */
    /* QUIET THE FAR SIDE BEFORE ASKING IT FOR ANYTHING.
     *
     * A co-processor mid-scan fills its send queue with observations, and the
     * replies this transfer depends on cannot get past them: an OTA_BEGIN that
     * was answered correctly and never arrived reads here as "the co-processor
     * refused the update (status 0)".
     *
     * Newer firmware stops its own radios when a transfer begins; this is what
     * gets an update INTO firmware that does not. The mode is not restored
     * here -- the caller restarts the link and sets it again, which is the only
     * order that works across a reboot into a new image anyway. */
    coproc_set_mode(RID_LINK_MODE_QUIET, 0);
    vTaskDelay(pdMS_TO_TICKS(300));

    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);

    const uint32_t len32 = (uint32_t)total;
    const uint8_t begin[4] = {
        (uint8_t)len32, (uint8_t)(len32 >> 8), (uint8_t)(len32 >> 16), (uint8_t)(len32 >> 24)};
    uint8_t st = 0;
    if (!request(RID_LINK_REQ_OTA_BEGIN, begin, sizeof begin, &st, NULL, NULL, 5000) ||
        st != RID_LINK_ST_OK) {
        ESP_LOGE(TAG, "the co-processor refused the update (status %u)", st);
        goto fail;
    }

    /* One frame per chunk, and the chunk is what a rid_link body holds minus
     * the opcode byte. Small, and the bus is not the slow part -- the flash
     * write on the far side is. */
    uint8_t chunk[RID_LINK_BODY_MAX - 1];   /* the opcode takes the other byte */
    long sent = 0;
    int last_pct = -1;
    for (;;) {
        const size_t n = rd(ctx, chunk, sizeof chunk);
        if (n == 0) {
            break;
        }
        mbedtls_sha256_update(&sha, chunk, n);

        if (!request(RID_LINK_REQ_OTA_DATA, chunk, n, NULL, NULL, NULL, 2000)) {
            ESP_LOGE(TAG, "the link stopped at %ld of %ld bytes", sent, total);
            goto fail;
        }
        sent += (long)n;

        if (progress) {
            const int pct = (int)((sent * 100) / total);
            if (pct != last_pct) {
                progress(pct);
                last_pct = pct;
            }
        }
    }

    uint8_t digest[32];
    mbedtls_sha256_finish(&sha, digest);
    mbedtls_sha256_free(&sha);

    if (!request(RID_LINK_REQ_OTA_END, digest, sizeof digest, &st, NULL, NULL, 10000)) {
        ESP_LOGE(TAG, "no answer to the end of the update");
        return false;
    }
    if (st != RID_LINK_ST_OK) {
        ESP_LOGE(TAG, "the co-processor rejected the image (status %u)", st);
        return false;
    }

    ESP_LOGW(TAG, "image accepted; it boots on the co-processor's next start");
    return true;

fail:
    mbedtls_sha256_free(&sha);
    return false;
}

bool coproc_update(const char *path, void (*progress)(int pct))
{
    if (!s_up || !path) {
        return false;
    }

    FILE *f = fopen(path, "rb");
    if (!f) {
        ESP_LOGE(TAG, "cannot open %s", path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    const long total = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (total <= 0) {
        fclose(f);
        return false;
    }

    const bool ok = update_stream(read_file, f, total, progress);
    fclose(f);
    return ok;
}

bool coproc_update_image(const uint8_t *img, size_t len, void (*progress)(int pct))
{
    if (!s_up || img == NULL || len == 0) {
        return false;
    }
    mem_src_t m = {.p = img, .left = len};
    return update_stream(read_mem, &m, (long)len, progress);
}

/* The version an ESP-IDF application image carries in its own header:
 * esp_app_desc_t sits immediately after the image header and the first segment
 * header, which is where esp_ota_get_partition_description() reads it from.
 * Reading it out of the blob means the P4 never has to be told separately what
 * it is carrying, and cannot be told wrong. */
/* The SHA-256 the co-processor's bootloader keeps for the partition it booted.
 * False when the far side is older than the request, which is the answer that
 * sends the caller to the version string instead. */
bool coproc_app_sha(uint8_t out[32])
{
    if (!s_up || out == NULL) {
        return false;
    }
    uint8_t st = 0;
    size_t len = 32;
    if (!request(RID_LINK_REQ_APP_SHA, NULL, 0, &st, out, &len, 2000)) {
        return false;
    }
    return st == RID_LINK_ST_OK && len == 32;
}

bool coproc_image_version(const uint8_t *img, size_t len, char *out, size_t cap)
{
    const size_t off = 24 + 8;                  /* image header + segment 0 */
    if (img == NULL || out == NULL || cap == 0) {
        return false;
    }
    if (len < off + sizeof(esp_app_desc_t)) {
        return false;
    }

    esp_app_desc_t d;
    memcpy(&d, img + off, sizeof d);
    if (d.magic_word != ESP_APP_DESC_MAGIC_WORD) {
        return false;
    }

    const size_t n = strnlen(d.version, sizeof d.version);
    if (n == 0 || n >= cap) {
        return false;
    }
    memcpy(out, d.version, n);
    out[n] = '\0';
    return true;
}

bool coproc_image_elf_sha(const uint8_t *img, size_t len, uint8_t out[32])
{
    const size_t off = 24 + 8;
    if (img == NULL || out == NULL) {
        return false;
    }
    if (len < off + sizeof(esp_app_desc_t)) {
        return false;
    }

    esp_app_desc_t d;
    memcpy(&d, img + off, sizeof d);
    if (d.magic_word != ESP_APP_DESC_MAGIC_WORD) {
        return false;
    }
    memcpy(out, d.app_elf_sha256, sizeof d.app_elf_sha256);
    return true;
}

void coproc_on_observation(coproc_obs_cb cb)
{
    s_on_obs = cb;
}

bool coproc_gatt_request(uint8_t op, const void *arg, size_t arglen)
{
    if (!s_up) {
        return false;
    }
    uint8_t st = 0xFF;
    /* A SHORT WAIT, because the reply says only that the walk STARTED. The
     * co-processor answers before it has connected to anything -- it could not
     * do otherwise, a connection takes seconds -- so this is a handshake, not
     * a result, and the caller's link task must get back to pumping. */
    if (!request(op, arg, arglen, &st, NULL, NULL, 500)) {
        return false;
    }
    return st == RID_LINK_ST_OK;
}

void coproc_poll(uint32_t wait_ms)
{
    if (!s_up) {
        return;
    }
    pump(wait_ms, wait_ms, NO_OP, NULL, NULL, NULL);
}

bool coproc_status(rid_link_status_t *out)
{
    if (!s_have_status || out == NULL) {
        return false;
    }
    *out = s_status;
    return true;
}

bool coproc_set_mode(uint8_t mode, uint8_t radios)
{
    if (!s_up) {
        return false;
    }

    uint8_t body[2];
    body[0] = mode;
    /* Which ears to run. The co-processor's two cannot listen at once, so this
     * is not a hint -- it is the difference between the Wi-Fi survey getting
     * the whole radio and getting four seconds in ten of it. */
    body[1] = radios;
    if (!dma_buf(&s_mode_frame, FRAME_BUF)) {
        return false;
    }
    uint8_t *const frame = s_mode_frame;
    static uint8_t scratch[RID_LINK_PAYLOAD_MAX];
    const size_t n = rid_link_frame(
        RID_LINK_MSG_MODE_SET, s_seq++, body, 2, frame, RID_LINK_FRAME_MAX, scratch, sizeof scratch);
    if (n == 0) {
        return false;
    }
    if (!bus_lock(2000)) {
        return false;
    }
    const esp_err_t sent = essl_send_packet(s_essl, frame, n, 1000);
    bus_unlock();
    if (sent != ESP_OK) {
        return false;
    }

    /* The co-processor answers a mode change with its status, so waiting for
     * one is waiting for the change to have happened -- and the mode it
     * reports is the mode it actually entered, not the one that was asked
     * for. A radio that refused to start says so here.
     *
     * WAIT FOR THE RIGHT STATUS, NOT FOR ANY STATUS. This took the FIRST one
     * that arrived and checked its mode, and the co-processor also sends one
     * every second unasked -- so a heartbeat generated a moment before the
     * switch answered for the switch, reporting the mode it was still in.
     *
     * It hid for as long as the only mode change was the one at startup: the
     * co-processor reports RID_SCAN before it has been told anything (see
     * send_status), so a stale heartbeat happened to give the right answer.
     * Coming BACK from RID_LINK_MODE_WIFI_STA was the first time it could not,
     * and MEASURED it did not: svc_scan logged "the co-processor would not
     * start listening", tore the link down and recovered by power-cycling the
     * far chip, four seconds during which nothing was heard. */
    s_have_status = false;
    for (int i = 0; i < 8; i++) {
        pump(500, 200, NO_OP, NULL, NULL, NULL);
        /* THE MODE, NOT THE EARS. A co-processor whose Wi-Fi would not start
         * has still entered the mode, and answering false here would have the
         * caller treat a working BLE half as a dead link. What came up is in
         * the status' `radios`, for whoever wants to say so on a screen. */
        if (s_have_status && s_status.mode == mode) {
            return true;
        }
        s_have_status = false;
    }
    ESP_LOGW(TAG, "mode %u was asked for and never confirmed", mode);
    return false;
}

void coproc_on_periph(coproc_periph_cb state, coproc_periph_data_cb data)
{
    s_on_periph = state;
    s_on_periph_data = data;
}

bool coproc_periph_send(const uint8_t *data, size_t len)
{
    if (!s_up || data == NULL || len == 0 || len > RID_LINK_BODY_MAX) {
        return false;
    }
    /* The link's owner calls this, like every sender here (svc_scan's
     * pending lane); the buffers are its own, so it may run beside an
     * Ethernet frame going out from the network task. */
    static uint8_t *out;
    if (!out) {
        out = heap_caps_aligned_alloc(
            DMA_ALIGN, ALIGN_UP(RID_LINK_FRAME_MAX + 4), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!out) {
            return false;
        }
    }
    static uint8_t scratch[RID_LINK_PAYLOAD_MAX];
    const size_t n = rid_link_frame(
        RID_LINK_MSG_PERIPH_DATA, s_seq++, data, len, out, RID_LINK_FRAME_MAX, scratch, sizeof scratch);
    if (n == 0 || !bus_lock(500)) {
        return false;
    }
    /* Patient, unlike Ethernet: nothing above retransmits a file-service
     * byte, so a full far side is waited for rather than dropped. */
    const esp_err_t rc = essl_send_packet(s_essl, out, n, 500);
    bus_unlock();
    return rc == ESP_OK;
}

bool coproc_sdr_capture(const rid_link_sdr_req_t *req, rid_link_sdr_cap_t *cap, int16_t *iq)
{
    if (!s_up || req == NULL || cap == NULL || iq == NULL) {
        return false;
    }
    uint8_t arg[RID_LINK_SDR_REQ_LEN];
    uint8_t out[RID_LINK_SDR_CAP_LEN];
    size_t outlen = sizeof out;
    uint8_t st = 0xFF;
    if (!rid_link_sdr_req_encode(req, arg, sizeof arg)) {
        return false;
    }
    /* A timed burst may wait up to RID_LINK_SDR_AT_AHEAD_MAX on the far side. */
    const uint32_t wait_ms = 1000u + ((req->flags & RID_LINK_SDR_AT) ? 1000u * RID_LINK_SDR_AT_AHEAD_MAX /
                                                                          RID_LINK_SDR_CLOCK_HZ
                                                                    : 0u);
    if (!request(RID_LINK_REQ_SDR_CAPTURE, arg, sizeof arg, &st, out, &outlen, wait_ms)) {
        ESP_LOGW(TAG, "baseband capture: no answer");
        return false;
    }
    if (st == RID_LINK_ST_OK && rid_link_sdr_cap_decode(out, outlen, cap) &&
        (cap->flags & (RID_LINK_SDR_MISSED | RID_LINK_SDR_EARLY))) {
        cap->n = 0;
        return true;
    }
    if (st != RID_LINK_ST_OK || !rid_link_sdr_cap_decode(out, outlen, cap) || cap->n == 0) {
        ESP_LOGW(TAG, "baseband capture refused: status %u, %u bytes", st, (unsigned)outlen);
        return false;
    }
    /* The samples in READ-sized pieces: one RSP holds RID_LINK_SDR_READ_MAX. */
    static uint8_t packed[RID_LINK_BODY_MAX];
    for (uint16_t off = 0; off < cap->n;) {
        const uint16_t count =
            (uint16_t)(cap->n - off > RID_LINK_SDR_READ_MAX ? RID_LINK_SDR_READ_MAX : cap->n - off);
        const uint8_t rd[4] = {(uint8_t)off, (uint8_t)(off >> 8), (uint8_t)count, (uint8_t)(count >> 8)};
        size_t got = sizeof packed;
        if (!request(RID_LINK_REQ_SDR_READ, rd, sizeof rd, &st, packed, &got, 1000) || st != RID_LINK_ST_OK ||
            rid_link_sdr_unpack(packed, got, iq + 2 * off, count) != count) {
            ESP_LOGW(TAG, "baseband read at %u: status %u, %u bytes", off, st, (unsigned)got);
            return false;
        }
        off = (uint16_t)(off + count);
    }
    return true;
}

bool coproc_periph_request(uint8_t op, const void *arg, size_t arglen, uint8_t *out, size_t *outlen)
{
    if (!s_up) {
        return false;
    }
    uint8_t st = 0xFF;
    size_t cap = outlen ? *outlen : 0;
    if (!request(op, arg, arglen, &st, out, outlen ? &cap : NULL, 1000)) {
        return false; /* an older co-processor answers nothing */
    }
    if (outlen) {
        *outlen = cap;
    }
    return st == RID_LINK_ST_OK;
}
