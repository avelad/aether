#include "coproc.h"
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdlib.h>
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"
#include "esp_serial_slave_link/essl_sdio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/sha256.h"
#include "rid_link.h"
#include "board.h"

static const char *TAG = "coproc";

/* SDIO2, and these are not a guess. LILYGO's driver routes the co-processor
 * here (t_display_p4_config.h, namespace esp32c6) and this session watched
 * esp-hosted enumerate over them on the board. The UART alternative would have
 * meant re-muxing two of these same lines and confirming it with a scope. */
#define PIN_CLK  18
#define PIN_CMD  19
#define PIN_D0   14
#define PIN_D1   15
#define PIN_D2   16
#define PIN_D3   17

/* 20 MHz, not the 40 the host will happily negotiate. The link carries small
 * frames and an occasional firmware image; the margin is worth more than the
 * speed on a bus shared with nothing but a co-processor that has to be
 * reachable when everything else has gone wrong. */
#define LINK_KHZ  20000

/* The co-processor's receive buffers are 512 bytes and a rid_link frame fits
 * one of them, asserted at its end. Sending more per packet would make it
 * reassemble. */
/* One frame, and a frame is an Ethernet payload now. */
#define PACKET_MAX  1600

/* Transfers are read and written by DMA, so the buffers are internal, aligned
 * and long-lived rather than stack arrays. Short packets still take the host's
 * bounce buffer -- see the flags in bus_up() -- but the receive path moves whole
 * blocks and this keeps it out of that copy. */
#define DMA_ALIGN   128
#define ALIGN_UP(n) (((n) + DMA_ALIGN - 1) / DMA_ALIGN * DMA_ALIGN)

static sdmmc_card_t s_card;
static essl_handle_t s_essl;
static bool s_up;
static uint8_t s_seq;

/* The receiver is per-link, not per-boot. A link torn down mid-frame leaves a
 * partial one in here, and the next link's first frame would be appended to it
 * and fail its CRC -- a fresh co-processor answering a question that arrived
 * corrupted. coproc_start() resets it. */
static rid_link_rx_t s_rx;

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
        .clk = PIN_CLK, .cmd = PIN_CMD,
        .d0 = PIN_D0, .d1 = PIN_D1, .d2 = PIN_D2, .d3 = PIN_D3,
        .cd = SDMMC_SLOT_NO_CD, .wp = SDMMC_SLOT_NO_WP,
        .width = 4,
        .flags = SDMMC_SLOT_FLAG_INTERNAL_PULLUP,
    };

    if (sdmmc_host_init() != ESP_OK) return false;
    if (sdmmc_host_init_slot(SDMMC_HOST_SLOT_1, &slot) != ESP_OK) return false;
    if (sdmmc_card_init(&host, &s_card) != ESP_OK) {
        ESP_LOGE(TAG, "the co-processor did not enumerate");
        return false;
    }

    const essl_sdio_config_t cfg = { .card = &s_card, .recv_buffer_size = PACKET_MAX };
    if (essl_sdio_init_dev(&s_essl, &cfg) != ESP_OK) return false;
    if (essl_init(s_essl, 1000) != ESP_OK) return false;
    return essl_wait_for_ready(s_essl, 5000) == ESP_OK;
}

bool coproc_start(void)
{
    if (s_up) return true;

    /* FROM COLD, ALWAYS. Whatever was on the other side was mid-conversation
     * with somebody -- the factory firmware, a previous run of ours, an
     * interrupted update -- and there is no message that means "forget all
     * that". The rail is the only reset the P4 has. */
    board_coproc_power(false);
    vTaskDelay(pdMS_TO_TICKS(50));
    board_coproc_power(true);
    vTaskDelay(pdMS_TO_TICKS(1500));      /* its own boot, before the bus */

    rid_link_rx_init(&s_rx);
    if (!bus_up()) { coproc_stop(); return false; }
    s_up = true;
    ESP_LOGI(TAG, "link up");
    return true;
}

void coproc_stop(void)
{
    if (s_essl) { essl_sdio_deinit_dev(s_essl); s_essl = NULL; }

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
     * again simply re-uses it. */
    sdmmc_host_deinit_slot(SDMMC_HOST_SLOT_1);

    /* sdmmc_card_init() allocates this when ALLOC_ALIGNED_BUF is set and
     * nothing in IDF ever frees it -- its own SDIO test frees it by hand.
     * Without this, every open of the screen leaked 512 bytes of DMA-capable
     * internal memory, which is the scarcest kind on this board. */
    free(s_card.host.dma_aligned_buffer);
    s_card.host.dma_aligned_buffer = NULL;

    board_coproc_power(false);
    s_up = false;
}

bool coproc_is_up(void) { return s_up; }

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

/* How long to sleep when the link is quiet. Fifty reads a second is far
 * more than the co-processor produces and costs nothing measurable; the
 * old code did the same read tens of thousands of times a second. */
#define POLL_IDLE_MS 20

typedef enum { PUMP_ANSWERED, PUMP_DRY, PUMP_FAILED } pump_t;

static coproc_obs_cb     s_on_obs;
static rid_link_status_t s_status;
static bool              s_have_status;

/* A DEADLINE, NOT A PACKET COUNT.
 *
 * This gave up after eight packets, which was fine while the co-processor only
 * spoke when spoken to. Once it streamed its own log and a sighting every few
 * milliseconds, eight packets was a few milliseconds of somebody else's
 * traffic: an update's final reply arrived ninth and the transfer was reported
 * as a link failure while the image was in fact being verified. What the
 * caller means is "wait this long for my answer", and other traffic is not a
 * reason to stop waiting -- it is the reason to keep reading. */
static pump_t pump(uint32_t budget_ms, uint32_t wait_ms, uint8_t op,
                   uint8_t *status, uint8_t *out, size_t *outlen)
{
    const int64_t deadline = esp_timer_get_time() + (int64_t)budget_ms * 1000;
    static uint8_t *pkt;
    if (!pkt) {
        pkt = heap_caps_aligned_alloc(DMA_ALIGN, ALIGN_UP(PACKET_MAX),
                                      MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!pkt) return PUMP_FAILED;
    }
    /* Static for the same reason as the scratch above: one reader. */
    static uint8_t rxbody[RID_LINK_PAYLOAD_MAX];
    rid_link_hdr_t hdr;

    for (;;) {
        if (esp_timer_get_time() > deadline) break;
        size_t got = 0;
        /* ZERO, NOT wait_ms. ESSL SPINS.
         *
         * essl_get_packet() with a timeout looks like it blocks and does not:
         * its wait is
         *
         *     do { err = update_rx_data_size(args, wait_remain_ms); ...
         *     } while (wait_remain_ms > 0);
         *
         * and essl_sdio_update_rx_data_size() ignores that argument entirely --
         * it reads one length register over SDIO and returns. So asking it to
         * wait 200 ms is asking it to hammer the bus with register reads for
         * 200 ms, and that is what the receiver did every time the far chip had
         * nothing to say.
         *
         * MEASURED: coproc_link at 74% of a core with the device sitting idle,
         * at the same priority as LVGL, which is why the whole interface felt
         * heavier than it used to. Asking once and sleeping brings it to noise.
         *
         * ESP_ERR_NOT_FINISHED means there is MORE waiting, not that something
         * went wrong -- and the bytes it did read are already in the buffer.
         * Treating it as a failure threw away a packet and reported a dead
         * link; it is the normal case whenever a burst arrives. */
        const esp_err_t rc = essl_get_packet(s_essl, pkt, PACKET_MAX, &got, 0);
        if (rc != ESP_OK && rc != ESP_ERR_NOT_FINISHED) {
            if (op == NO_OP && rc != ESP_ERR_NOT_FOUND) return PUMP_DRY;
            if (rc != ESP_ERR_NOT_FOUND) return PUMP_FAILED;
            /* Nothing there yet. Sleep rather than ask again immediately: a
             * tick of latency is nothing to a scanner, and it is the whole
             * difference between a core spent and a core free. */
            vTaskDelay(pdMS_TO_TICKS(POLL_IDLE_MS));
            continue;
        }

        for (size_t i = 0; i < got; i++) {
            if (!rid_link_rx_byte(&s_rx, pkt[i], &hdr, rxbody)) continue;

            switch (hdr.type) {
            case RID_LINK_MSG_STATUS:
                /* The greeting is a version string, the heartbeat is a packed
                 * status. Both are STATUS, told apart by length -- the
                 * greeting predates the struct and is what an older
                 * co-processor sends. */
                if (hdr.len >= RID_LINK_STATUS_LEN &&
                    rid_link_status_decode(rxbody, hdr.len, &s_status)) {
                    s_have_status = true;
                } else {
                    ESP_LOGI(TAG, "co-processor says: %.*s", (int)hdr.len, rxbody);
                }
                continue;

            case RID_LINK_MSG_LOG:
                /* Printed beside the P4's own, tagged so it is never mistaken
                 * for it. The co-processor has no console of its own. */
                ESP_LOGI(TAG, "c6| %.*s", (int)hdr.len, rxbody);
                continue;

            case RID_LINK_MSG_BLE_OBS: {
                if (!s_on_obs) continue;
                coproc_obs_t o = { .kind = RID_LINK_MSG_BLE_OBS };
                if (rid_link_ble_obs_decode(rxbody, hdr.len, &o.ble)) s_on_obs(&o);
                continue;
            }

            case RID_LINK_MSG_WIFI_OBS: {
                if (!s_on_obs) continue;
                coproc_obs_t o = { .kind = RID_LINK_MSG_WIFI_OBS };
                if (rid_link_wifi_obs_decode(rxbody, hdr.len, &o.wifi)) s_on_obs(&o);
                continue;
            }

            case RID_LINK_MSG_ODID: {
                if (!s_on_obs) continue;
                coproc_obs_t o = { .kind = RID_LINK_MSG_ODID };
                if (rid_link_odid_decode(rxbody, hdr.len, &o.odid)) s_on_obs(&o);
                continue;
            }

            case RID_LINK_MSG_GATT: {
                if (!s_on_obs) continue;
                coproc_obs_t o = { .kind = RID_LINK_MSG_GATT };
                if (rid_link_gatt_decode(rxbody, hdr.len, &o.gatt)) s_on_obs(&o);
                continue;
            }

            case RID_LINK_MSG_RSP:
                if (op == NO_OP || hdr.len < 2) continue;
                if (rxbody[0] != op) continue;      /* an answer to something else */
                if (status) *status = rxbody[1];
                if (out && outlen) {
                    const size_t extra = hdr.len - 2;
                    if (extra > *outlen) return PUMP_FAILED;
                    memcpy(out, rxbody + 2, extra);
                    *outlen = extra;
                }
                return PUMP_ANSWERED;

            default:
                continue;
            }
        }
    }
    if (op != NO_OP)
        ESP_LOGW(TAG, "no reply to request 0x%02x in %ums", op, (unsigned)budget_ms);
    return (op == NO_OP) ? PUMP_DRY : PUMP_FAILED;
}

static bool request(uint8_t op, const void *arg, size_t arglen,
                    uint8_t *status, uint8_t *out, size_t *outlen, uint32_t wait_ms)
{
    static uint8_t body[RID_LINK_BODY_MAX];
    if (arglen + 1 > sizeof body) {
        ESP_LOGE(TAG, "op %u: %u bytes is more than a frame holds", op, (unsigned)arglen);
        return false;
    }
    body[0] = op;
    if (arglen) memcpy(body + 1, arg, arglen);

    /* essl rounds the length up to four and reads that much, so this is a real
     * buffer of a known size rather than whatever the stack happens to hold. */
    static uint8_t *frame;
    if (!frame) {
        frame = heap_caps_aligned_alloc(DMA_ALIGN, ALIGN_UP(RID_LINK_FRAME_MAX + 4),
                                        MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!frame) return false;
    }
    /* Static: one task owns this link at a time -- svc_scan's, or whoever has
     * borrowed it -- which is the same invariant svc_scan_link_borrow() exists
     * to keep. */
    static uint8_t scratch[RID_LINK_PAYLOAD_MAX];
    const size_t n = rid_link_frame(RID_LINK_MSG_REQ, s_seq++, body, arglen + 1,
                                    frame, RID_LINK_FRAME_MAX, scratch, sizeof scratch);
    if (n == 0) { ESP_LOGE(TAG, "op %u: could not frame %u bytes", op, (unsigned)arglen); return false; }
    /* SAY WHICH HALF FAILED. A send that never left and a reply that never
     * came look identical from the caller, and the co-processor's registers
     * report zero packets in either way. */
    const esp_err_t sent = essl_send_packet(s_essl, frame, n, wait_ms);
    if (sent != ESP_OK) {
        ESP_LOGE(TAG, "send of %u bytes failed: %s", (unsigned)n, esp_err_to_name(sent));
        return false;
    }

    /* OTA_DATA is answered only on failure -- acknowledging every chunk would
     * halve the throughput of an update that already crawls. A caller that
     * wants no reply passes NULL. */
    if (!status) return true;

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

    static uint8_t *pkt;
    if (!pkt) {
        pkt = heap_caps_aligned_alloc(DMA_ALIGN, ALIGN_UP(PACKET_MAX),
                                      MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!pkt) return false;
    }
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
    if (!s_up) { ESP_LOGW(TAG, "no link to report on"); return; }

    static const char *stage_name[] = {
        "(nothing)", "boot", "link up", "greeted", "looping",
        "got a frame", "replied",
        "mode set", "ble port up", "ble task", "ble synced", "listening",
    };
    uint8_t stage = 0, rx = 0, frames = 0, tx = 0;
    essl_read_reg(s_essl, 0, &stage,  200);
    essl_read_reg(s_essl, 1, &rx,     200);
    essl_read_reg(s_essl, 2, &frames, 200);
    essl_read_reg(s_essl, 3, &tx,     200);
    uint8_t log_in = 0, log_out = 0;
    essl_read_reg(s_essl, 4, &log_in,  200);
    essl_read_reg(s_essl, 5, &log_out, 200);

    /* Bound from the table, not from a number typed beside it. The two drifted
     * the moment the radio's stages were added, and every new stage printed as
     * "?" -- a diagnostic that had the answer and would not say it. */
    const size_t names = sizeof stage_name / sizeof stage_name[0];
    ESP_LOGW(TAG, "co-processor: stage %u (%s), %u packets in, %u frames "
                  "decoded, %u frames out, %u log lines -> %u frames",
             stage, stage < names ? stage_name[stage] : "?", rx, frames, tx,
             log_in, log_out);
}

bool coproc_log_tail(char *out, size_t cap)
{
    if (!s_up || !out || cap == 0) return false;
    uint8_t st = 0;
    size_t n = cap - 1;
    if (!request(RID_LINK_REQ_LOG_TAIL, NULL, 0, &st, (uint8_t *)out, &n, 1000)
        || st != RID_LINK_ST_OK) return false;
    out[n] = '\0';
    return true;
}

bool coproc_version(char *out, size_t cap)
{
    if (!s_up || !out || cap == 0) return false;
    uint8_t st = 0;
    uint8_t buf[64];
    size_t len = sizeof buf;
    if (!request(RID_LINK_REQ_VERSION, NULL, 0, &st, buf, &len, 1000)) return false;
    if (st != RID_LINK_ST_OK) return false;
    if (len >= cap) len = cap - 1;
    memcpy(out, buf, len);
    out[len] = '\0';
    return true;
}

bool coproc_update(const char *path, void (*progress)(int pct))
{
    if (!s_up || !path) return false;

    FILE *f = fopen(path, "rb");
    if (!f) { ESP_LOGE(TAG, "cannot open %s", path); return false; }
    fseek(f, 0, SEEK_END);
    const long total = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (total <= 0) { fclose(f); return false; }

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
    const uint8_t begin[4] = { (uint8_t)len32, (uint8_t)(len32 >> 8),
                               (uint8_t)(len32 >> 16), (uint8_t)(len32 >> 24) };
    uint8_t st = 0;
    if (!request(RID_LINK_REQ_OTA_BEGIN, begin, sizeof begin, &st, NULL, NULL, 5000)
        || st != RID_LINK_ST_OK) {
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
        const size_t n = fread(chunk, 1, sizeof chunk, f);
        if (n == 0) break;
        mbedtls_sha256_update(&sha, chunk, n);

        if (!request(RID_LINK_REQ_OTA_DATA, chunk, n, NULL, NULL, NULL, 2000)) {
            ESP_LOGE(TAG, "the link stopped at %ld of %ld bytes", sent, total);
            goto fail;
        }
        sent += (long)n;

        if (progress) {
            const int pct = (int)((sent * 100) / total);
            if (pct != last_pct) { progress(pct); last_pct = pct; }
        }
    }

    uint8_t digest[32];
    mbedtls_sha256_finish(&sha, digest);
    mbedtls_sha256_free(&sha);
    fclose(f);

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
    fclose(f);
    return false;
}

void coproc_on_observation(coproc_obs_cb cb) { s_on_obs = cb; }

bool coproc_gatt_request(uint8_t op, const void *arg, size_t arglen)
{
    if (!s_up) return false;
    uint8_t st = 0xFF;
    /* A SHORT WAIT, because the reply says only that the walk STARTED. The
     * co-processor answers before it has connected to anything -- it could not
     * do otherwise, a connection takes seconds -- so this is a handshake, not
     * a result, and the caller's link task must get back to pumping. */
    if (!request(op, arg, arglen, &st, NULL, NULL, 500)) return false;
    return st == RID_LINK_ST_OK;
}

void coproc_poll(uint32_t wait_ms)
{
    if (!s_up) return;
    pump(wait_ms, wait_ms, NO_OP, NULL, NULL, NULL);
}

bool coproc_status(rid_link_status_t *out)
{
    if (!s_have_status || out == NULL) return false;
    *out = s_status;
    return true;
}

bool coproc_set_mode(uint8_t mode, uint8_t radios)
{
    if (!s_up) return false;

    uint8_t body[2];
    body[0] = mode;
    /* Which ears to run. The co-processor's two cannot listen at once, so this
     * is not a hint -- it is the difference between the Wi-Fi survey getting
     * the whole radio and getting four seconds in ten of it. */
    body[1] = radios;
    static uint8_t *frame;
    if (!frame) {
        frame = heap_caps_aligned_alloc(DMA_ALIGN, ALIGN_UP(RID_LINK_FRAME_MAX + 4),
                                        MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!frame) return false;
    }
    static uint8_t scratch[RID_LINK_PAYLOAD_MAX];
    const size_t n = rid_link_frame(RID_LINK_MSG_MODE_SET, s_seq++, body, 2,
                                    frame, RID_LINK_FRAME_MAX, scratch, sizeof scratch);
    if (n == 0) return false;
    if (essl_send_packet(s_essl, frame, n, 1000) != ESP_OK) return false;

    /* The co-processor answers a mode change with its status, so waiting for
     * one is waiting for the change to have happened -- and the mode it
     * reports is the mode it actually entered, not the one that was asked
     * for. A radio that refused to start says so here. */
    s_have_status = false;
    for (int i = 0; i < 8 && !s_have_status; i++) pump(500, 200, NO_OP, NULL, NULL, NULL);
    /* THE MODE, NOT THE EARS. A co-processor whose Wi-Fi would not start has
     * still entered the mode, and answering false here would have the caller
     * treat a working BLE half as a dead link. What came up is in the status'
     * `radios`, for whoever wants to say so on a screen. */
    return s_have_status && s_status.mode == mode;
}
