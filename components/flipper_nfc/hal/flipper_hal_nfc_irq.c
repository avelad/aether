/* NFC IRQ, ESP-IDF port of Flipper's furi_hal_nfc_irq.c.
 *
 * The ST25R3916's interrupt line is keyboard-expansion st25r3916::kInt, a real
 * P4 GPIO: 26 on V1, 27 on V2, 13 on AIR. It is active-high and level-held while any
 * interrupt is pending, so get_irq reads the chip's IRQ registers in a loop
 * until the line drops -- exactly as upstream. The rising-edge ISR raises the
 * IRQ event flag; the poller thread wakes and reads the cause. */
#include "furi_hal_nfc_i.h"

#include <drivers/st25r3916.h>

#include "driver/gpio.h"
#include "sdkconfig.h"

/* Kept here rather than read from the LILYGO header, which is C++; board_nfc.cpp
 * asserts the two agree. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
#define NFC_IRQ_GPIO ((gpio_num_t)13) /* onboard st25r3916::kInt, AIR */
#elif defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#define NFC_IRQ_GPIO ((gpio_num_t)27) /* st25r3916::kInt, V2 */
#else
#define NFC_IRQ_GPIO ((gpio_num_t)26) /* st25r3916::kInt, V1 */
#endif

static void nfc_irq_isr(void *context)
{
    (void)context;
    furi_hal_nfc_event_set(FuriHalNfcEventInternalTypeIrq);
}

uint32_t furi_hal_nfc_get_irq(const FuriHalSpiBusHandle *handle)
{
    uint32_t irq = 0;
    /* Upstream loops unbounded while the line is asserted, trusting the chip to
     * drop it once the IRQ registers are read. This runs on the highest-priority
     * NFC worker, so if the line ever stays high (a persistent condition on this
     * port) an unbounded loop freezes the whole system -- no panic, just silence.
     * Bound it: a legitimate burst needs only a handful of reads. */
    for (int i = 0; i < 64 && gpio_get_level(NFC_IRQ_GPIO); i++) {
        irq |= st25r3916_get_irq(handle);
    }
    return irq;
}

void furi_hal_nfc_init_gpio_isr(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << (int)NFC_IRQ_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_POSEDGE,
    };
    gpio_config(&cfg);

    static bool isr_service_installed = false;
    if (!isr_service_installed) {
        /* No IRAM flag: the handler and furi_thread_flags_set run from flash. */
        gpio_install_isr_service(0);
        isr_service_installed = true;
    }
    gpio_isr_handler_add(NFC_IRQ_GPIO, nfc_irq_isr, NULL);
    gpio_intr_enable(NFC_IRQ_GPIO);
}

void furi_hal_nfc_deinit_gpio_isr(void)
{
    gpio_intr_disable(NFC_IRQ_GPIO);
    gpio_isr_handler_remove(NFC_IRQ_GPIO);
}
