/*
 * The radios' SPI transfers keep a DMA reserve of their own.
 *
 * WHY. Every radio reaches its chip through spi_device_polling_transmit()
 * (LILYGO's HardwareSpi and board_lora_iq.cpp), with a few bytes that sit on
 * the caller's stack, often in PSRAM. ESP-IDF then allocates an internal DMA
 * bounce buffer for each direction, on every transfer. A receive buffer needs
 * one even in internal RAM, unless its length is a whole number of cache
 * lines, so a caller's own DMA buffers do not avoid it: rounding the length up
 * would clock extra bytes, and those pop the CC1101's and the ST25R3916's
 * FIFOs. When the heap has nothing left for an instant, the allocation fails,
 * and ESP-IDF 5.5.5's clean-up (uninstall_priv_desc) copies the reply from the
 * buffer it never got: a load fault and a restart.
 *
 * WHAT. The link wraps two functions (CMakeLists.txt). While a task is inside
 * spi_device_polling_transmit(), its heap_caps_aligned_alloc() is served from
 * a static region registered as a heap of its own, under a capability nobody
 * else asks for. ESP-IDF gives the buffer back with a plain free(), which
 * finds the heap by address. Every other allocation goes through untouched.
 *
 * If neither the reserve nor the shared heap has room, the transfer fails with
 * ESP_ERR_NO_MEM and nothing is copied: the caller loses that transfer.
 */
#include <stdatomic.h>
#include <stdlib.h>

#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_heap_caps_init.h"
#include "esp_log.h"
#include "heap_memory_layout.h"
#include "sdkconfig.h"

#define LINE CONFIG_CACHE_L1_CACHE_LINE_SIZE
/* The longest exchange is the LR2021's 1 KB FIFO frame: its send buffer is DMA
 * memory already, so 1088 bytes for the reply. The others need up to 576 bytes
 * each way. radio_bus_lock() keeps the shared bus to one of them at a time. */
#define RESERVE_BYTES 3072
#define CAP_RADIO_SPI (1u << 30) /* no MALLOC_CAP_* of ESP-IDF's */

esp_err_t __real_spi_device_polling_transmit(spi_device_handle_t handle, spi_transaction_t *trans);
void *__real_heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t caps);
esp_err_t __wrap_spi_device_polling_transmit(spi_device_handle_t handle, spi_transaction_t *trans);
void *__wrap_heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t caps);

typedef struct {
    spi_transaction_t *trans;
    void *sent; /* the send bounce buffer, while the receive one is still due */
} transfer_t;

static WORD_ALIGNED_ATTR uint8_t s_reserve[RESERVE_BYTES];
static __thread transfer_t *t_transfer;
/* How many tasks are inside a transfer. Zero is the usual answer, and it keeps
 * the allocations made before the scheduler starts, when there is no
 * thread-local storage yet, away from t_transfer. */
static atomic_uint s_inside;

/* Runs with the other global constructors: the heap is up, the scheduler and
 * the radios are not. */
static void __attribute__((constructor)) reserve_init(void)
{
    const uint32_t caps[SOC_MEMORY_TYPE_NO_PRIOS] = {CAP_RADIO_SPI};
    const esp_err_t e =
        heap_caps_add_region_with_caps(caps, (intptr_t)s_reserve, (intptr_t)s_reserve + sizeof s_reserve);
    if (e != ESP_OK) {
        ESP_EARLY_LOGE("radio_spi", "no DMA reserve: %d", (int)e);
    }
}

esp_err_t __wrap_spi_device_polling_transmit(spi_device_handle_t handle, spi_transaction_t *trans)
{
    transfer_t transfer = {.trans = trans};
    const size_t rxlength = trans->rxlength;
    t_transfer = &transfer;
    atomic_fetch_add(&s_inside, 1u);
    const esp_err_t e = __real_spi_device_polling_transmit(handle, trans);
    atomic_fetch_sub(&s_inside, 1u);
    t_transfer = NULL;
    if (e != ESP_OK) {
        trans->rxlength = rxlength;
    }
    return e;
}

/* In internal RAM, as the heap function it stands in for. */
IRAM_ATTR void *__wrap_heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t caps)
{
    transfer_t *const x = atomic_load(&s_inside) ? t_transfer : NULL;
    if (!x) {
        return __real_heap_caps_aligned_alloc(alignment, size, caps);
    }
    void *p = __real_heap_caps_aligned_alloc(LINE, (size + LINE - 1u) & ~(size_t)(LINE - 1u), CAP_RADIO_SPI);
    if (!p) {
        p = __real_heap_caps_aligned_alloc(alignment, size, caps);
    }
    if (p) {
        x->sent = p;
        return p;
    }
    /* ESP-IDF's clean-up now copies rxlength bits from a null pointer and
     * forgets a send buffer it already had: leave it nothing to copy, and free
     * that buffer here. */
    x->trans->rxlength = 0;
    free(x->sent);
    x->sent = NULL;
    return NULL;
}
