#include <furi_hal_nfc_i.h>

FuriHalNfcEventInternal *furi_hal_nfc_event = NULL;

void furi_hal_nfc_event_init(void)
{
    furi_hal_nfc_event = malloc(sizeof(FuriHalNfcEventInternal));
}

FuriHalNfcError furi_hal_nfc_event_start(void)
{
    furi_check(furi_hal_nfc_event);

    furi_hal_nfc_event->thread = furi_thread_get_current_id();
    furi_thread_flags_clear(FURI_HAL_NFC_EVENT_INTERNAL_ALL);

    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_event_stop(void)
{
    furi_check(furi_hal_nfc_event);

    furi_hal_nfc_event->thread = NULL;

    return FuriHalNfcErrorNone;
}

void furi_hal_nfc_event_set(FuriHalNfcEventInternalType event)
{
    furi_check(furi_hal_nfc_event);

    if (furi_hal_nfc_event->thread) {
        furi_thread_flags_set(furi_hal_nfc_event->thread, event);
    }
}

FuriHalNfcError furi_hal_nfc_abort(void)
{
    furi_hal_nfc_event_set(FuriHalNfcEventInternalTypeAbort);
    return FuriHalNfcErrorNone;
}

/* The chip's interrupt bits, as the HAL's event bits. */
static FuriHalNfcEvent irq_events(uint32_t irq)
{
    static const struct {
        uint32_t mask;
        FuriHalNfcEvent event;
    } map[] = {
        {ST25R3916_IRQ_MASK_OSC, FuriHalNfcEventOscOn},
        {ST25R3916_IRQ_MASK_TXE, FuriHalNfcEventTxEnd},
        {ST25R3916_IRQ_MASK_RXS, FuriHalNfcEventRxStart},
        {ST25R3916_IRQ_MASK_RXE, FuriHalNfcEventRxEnd},
        {ST25R3916_IRQ_MASK_COL, FuriHalNfcEventCollision},
        {ST25R3916_IRQ_MASK_EON, FuriHalNfcEventFieldOn},
        {ST25R3916_IRQ_MASK_EOF, FuriHalNfcEventFieldOff},
        {ST25R3916_IRQ_MASK_WU_A, FuriHalNfcEventListenerActive},
        {ST25R3916_IRQ_MASK_WU_A_X, FuriHalNfcEventListenerActive},
        {ST25R3916_IRQ_MASK_WU_F, FuriHalNfcEventListenerActive},
    };
    FuriHalNfcEvent event = 0;
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
        if (irq & map[i].mask) {
            event |= map[i].event;
        }
    }
    return event;
}
/* Consume one internal flag, if raised, as its public event. */
static FuriHalNfcEvent take_flag(uint32_t flags, uint32_t internal, FuriHalNfcEvent event)
{
    if (!(flags & internal)) {
        return 0;
    }
    furi_thread_flags_clear(internal);
    return event;
}
FuriHalNfcEvent furi_hal_nfc_wait_event_common(uint32_t timeout_ms)
{
    furi_check(furi_hal_nfc_event);
    furi_check(furi_hal_nfc_event->thread);

    FuriHalNfcEvent event = 0;
    uint32_t event_timeout = timeout_ms == FURI_HAL_NFC_EVENT_WAIT_FOREVER ? FuriWaitForever : timeout_ms;
    uint32_t event_flag =
        furi_thread_flags_wait(FURI_HAL_NFC_EVENT_INTERNAL_ALL, FuriFlagWaitAny, event_timeout);
    if (event_flag == (unsigned)FuriFlagErrorTimeout) {
        return FuriHalNfcEventTimeout;
    }
    if (event_flag & FuriHalNfcEventInternalTypeIrq) {
        furi_thread_flags_clear(FuriHalNfcEventInternalTypeIrq);
        event |= irq_events(furi_hal_nfc_get_irq(&furi_hal_spi_bus_handle_nfc));
    }
    event |=
        take_flag(event_flag, FuriHalNfcEventInternalTypeTimerFwtExpired, FuriHalNfcEventTimerFwtExpired);
    event |= take_flag(
        event_flag, FuriHalNfcEventInternalTypeTimerBlockTxExpired, FuriHalNfcEventTimerBlockTxExpired);
    event |= take_flag(event_flag, FuriHalNfcEventInternalTypeAbort, FuriHalNfcEventAbortRequest);
    return event;
}

bool furi_hal_nfc_event_wait_for_specific_irq(
    const FuriHalSpiBusHandle *handle, uint32_t mask, uint32_t timeout_ms)
{
    furi_check(furi_hal_nfc_event);
    furi_check(furi_hal_nfc_event->thread);

    bool irq_received = false;
    uint32_t event_flag = furi_thread_flags_wait(FuriHalNfcEventInternalTypeIrq, FuriFlagWaitAny, timeout_ms);
    if (event_flag == FuriHalNfcEventInternalTypeIrq) {
        uint32_t irq = furi_hal_nfc_get_irq(handle);
        irq_received = ((irq & mask) == mask);
        furi_thread_flags_clear(FuriHalNfcEventInternalTypeIrq);
    }

    return irq_received;
}
