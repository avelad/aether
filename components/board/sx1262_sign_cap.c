/* sx1262_sign_cap.h has the contract.
 *
 * ESP-IDF's PARLIO driver claims its pins and wants a transaction at a time;
 * this needs two pins that SPI owns and a ring without an end, so it sets the
 * peripheral up through the HAL, in the order LakeShark does
 * (SAMS0N1TE/LakeShark, sx126x_sign_iq.inc, GPL-3.0). */
#include "sx1262_sign_cap.h"

#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_private/gdma.h"
#include "esp_private/periph_ctrl.h"
#include "esp_rom_gpio.h"
#include "hal/cache_ll.h"
#include "hal/dma_types.h"
#include "hal/parlio_ll.h"
#include "soc/gdma_channel.h"
#include "soc/gpio_sig_map.h"

#define PARLIO_HZ 160000000u
#define ALIGN     128
#define OWNER_DMA (1u << 31)

static gdma_channel_handle_t s_dma;
static dma_descriptor_align8_t *s_desc;
static uint8_t *s_raw;
static unsigned s_next;

/* The DMA writes the descriptors too: both sides use the uncached alias. */
static volatile dma_descriptor_align8_t *desc(unsigned n)
{
    return (volatile dma_descriptor_align8_t *)CACHE_LL_L2MEM_NON_CACHE_ADDR(&s_desc[n % SX_CAP_BLOCKS]);
}

static volatile uint32_t *desc_word(unsigned n)
{
    return (volatile uint32_t *)desc(n);
}

static void arm(unsigned n)
{
    *desc_word(n) = SX_CAP_BLOCK | OWNER_DMA;
}

static bool full(unsigned n)
{
    return !(*desc_word(n) & OWNER_DMA);
}

bool sx_cap_open(void)
{
    if (s_dma) {
        return true;
    }
    const size_t raw = (size_t)SX_CAP_BLOCK * SX_CAP_BLOCKS;
    s_raw = heap_caps_aligned_calloc(ALIGN, 1, raw, MALLOC_CAP_SPIRAM);
    s_desc = heap_caps_aligned_calloc(ALIGN, SX_CAP_BLOCKS, sizeof *s_desc, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    const gdma_channel_alloc_config_t alloc = {.direction = GDMA_CHANNEL_DIRECTION_RX};
    const gdma_strategy_config_t strategy = {.owner_check = false, .auto_update_desc = true};
    const gdma_transfer_config_t transfer = {.max_data_burst_size = 64, .access_ext_mem = true};
    /* calloc's zeros leave the cache now, not later over the first samples. */
    const int flush = ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE;
    if (s_raw && s_desc && esp_cache_msync(s_raw, raw, flush) == ESP_OK &&
        esp_cache_msync(s_desc, SX_CAP_BLOCKS * sizeof *s_desc, flush) == ESP_OK &&
        gdma_new_axi_channel(&alloc, &s_dma) == ESP_OK &&
        gdma_connect(s_dma, GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_PARLIO, 0)) == ESP_OK &&
        gdma_apply_strategy(s_dma, &strategy) == ESP_OK && gdma_config_transfer(s_dma, &transfer) == ESP_OK) {
        PERIPH_RCC_ATOMIC()
        {
            parlio_ll_enable_bus_clock(0, true);
            parlio_ll_reset_register(0);
        }
        return true;
    }
    sx_cap_close();
    return false;
}

void sx_cap_close(void)
{
    if (s_dma) {
        PERIPH_RCC_ATOMIC()
        {
            parlio_ll_enable_bus_clock(0, false);
        }
        gdma_disconnect(s_dma);
        gdma_del_channel(s_dma);
        s_dma = NULL;
    }
    heap_caps_free(s_desc);
    heap_caps_free(s_raw);
    s_desc = NULL;
    s_raw = NULL;
}

void sx_cap_start(int miso_pin, int busy_pin, uint32_t photos_per_s)
{
    parl_io_dev_t *hw = &PARL_IO;
    const hal_utils_clk_div_t div = {.integer = PARLIO_HZ / photos_per_s, .denominator = 1};
    PERIPH_RCC_ATOMIC()
    {
        parlio_ll_rx_reset_clock(hw);
        parlio_ll_rx_set_clock_source(hw, PARLIO_CLK_SRC_PLL_F160M);
        parlio_ll_rx_set_clock_div(hw, &div);
        parlio_ll_rx_enable_clock(hw, true);
    }
    esp_rom_gpio_connect_in_signal((uint32_t)miso_pin, PARLIO_RX_DATA0_PAD_IN_IDX, false);
    esp_rom_gpio_connect_in_signal((uint32_t)busy_pin, PARLIO_RX_DATA1_PAD_IN_IDX, false);
    parlio_ll_rx_set_bus_width(hw, 2);
    parlio_ll_rx_enable_clock_gating(hw, false);
    parlio_ll_rx_set_sample_clock_edge(hw, PARLIO_SAMPLE_EDGE_POS);
    parlio_ll_rx_set_bit_pack_order(hw, PARLIO_BIT_PACK_ORDER_LSB);
    parlio_ll_rx_set_soft_recv_mode(hw);
    parlio_ll_rx_set_recv_bit_len(hw, SX_CAP_BLOCK * 8);
    parlio_ll_rx_set_eof_condition(hw, PARLIO_LL_RX_EOF_COND_RX_FULL);
    parlio_ll_rx_enable_timeout(hw, false);
    parlio_ll_rx_update_config(hw);
    for (unsigned n = 0; n < SX_CAP_BLOCKS; n++) {
        desc(n)->buffer = s_raw + (size_t)n * SX_CAP_BLOCK;
        desc(n)->next = &s_desc[(n + 1) % SX_CAP_BLOCKS];
        arm(n);
    }
    s_next = 0;
    gdma_reset(s_dma);
    parlio_ll_rx_reset_fifo(hw);
    gdma_start(s_dma, (intptr_t)s_desc);
    parlio_ll_rx_start(hw, true);
    parlio_ll_rx_start_soft_recv(hw, true);
    parlio_ll_rx_update_config(hw);
}

void sx_cap_stop(void)
{
    parlio_ll_rx_start_soft_recv(&PARL_IO, false);
    parlio_ll_rx_start(&PARL_IO, false);
    parlio_ll_rx_update_config(&PARL_IO);
    gdma_stop(s_dma);
    PERIPH_RCC_ATOMIC()
    {
        parlio_ll_rx_enable_clock(&PARL_IO, false);
    }
}

const uint8_t *sx_cap_next(bool *lost)
{
    /* The block behind the oldest is the last the DMA writes before it laps. */
    if (full(s_next + SX_CAP_BLOCKS - 1)) {
        *lost = true;
        return NULL;
    }
    if (!full(s_next)) {
        return NULL;
    }
    uint8_t *p = s_raw + (size_t)s_next * SX_CAP_BLOCK;
    esp_cache_msync(p, SX_CAP_BLOCK, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    return p;
}

void sx_cap_done(void)
{
    arm(s_next);
    s_next = (s_next + 1) % SX_CAP_BLOCKS;
}
