#include "flipper_nfc_type4.h"
#include <furi.h>
#include "flipper_nfc_isodep.h"
#include "flipper_nfc_port.h"
#include <furi_hal_nfc.h>
#include <furi_hal.h>
#include <nfc/nfc_poller.h>
#include <nfc/protocols/iso14443_4a/iso14443_4a_poller_i.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef struct {
    const volatile bool *stop;
    volatile unsigned *progress;
    board_nfc_tag_t *tag;
    uint8_t *document;
    size_t capacity, *size;
    FuriThreadId caller;
    Iso14443_4aPoller *poller;
    BitBuffer *tx, *rx;
    bool ok;
    const board_nfc_tag_t *expected;
    const nfc_content_request_t *request;
    flipper_passport_capture_t *passport;
    volatile bool abort;
} Context;
static void random_bytes(void *context, uint8_t *bytes, size_t size)
{
    (void)context;
    furi_hal_random_fill_buf(bytes, size);
}
static bool frame(
    void *context, const uint8_t *tx, size_t size, uint8_t *rx, size_t cap, size_t *got, uint32_t wait)
{
    Context *c = context;
    if (c->stop && *c->stop) {
        c->abort = true;
    }
    if (c->abort) {
        return false;
    }
    bit_buffer_copy_bytes(c->tx, tx, size);
    bit_buffer_reset(c->rx);
    if (iso14443_3a_poller_send_standard_frame(c->poller->iso14443_3a_poller, c->tx, c->rx, wait) !=
        Iso14443_3aErrorNone) {
        return false;
    }
    *got = bit_buffer_get_size_bytes(c->rx);
    if (*got > cap) {
        return false;
    }
    memcpy(rx, bit_buffer_get_data(c->rx), *got);
    return true;
}
static NfcCommand callback(NfcGenericEvent event, void *context)
{
    Context *c = context;
    Iso14443_4aPollerEvent *e = event.event_data;
    if (c->abort || (c->stop && *c->stop)) {
        c->abort = true;
        furi_thread_flags_set(c->caller, 1);
        return NfcCommandStop;
    }
    if (e->type == Iso14443_4aPollerEventTypeError) {
        return NfcCommandContinue;
    }
    c->poller = event.instance;
    const Iso14443_4aData *data = iso14443_4a_poller_get_data(c->poller);
    const Iso14443_3aData *base = data->iso14443_3a_data;
    bool writing = c->request && c->request->write_length;
    bool credentials = c->request && c->request->iso_pin_length;
    if (c->expected &&
        (base->uid_len != c->expected->uid_len || memcmp(base->uid, c->expected->uid, base->uid_len) != 0) &&
        (writing || credentials ||
            !(base->uid_len == 4 && base->uid[0] == 0x08 && c->expected->uid_len == 4 &&
                c->expected->uid[0] == 0x08))) {
        furi_thread_flags_set(c->caller, 1);
        return NfcCommandStop;
    }
    flipper_isodep_t session = {
        .frame = frame, .context = c, .stop = &c->abort, .fwt_fc = iso14443_4a_get_fwt_fc_max(data)};
    flipper_type4_io_t io = {.exchange = flipper_isodep_exchange,
        .context = &session,
        .stop = &c->abort,
        .progress = c->progress,
        .request = c->request,
        .random = random_bytes,
        .passport = c->passport};
    c->ok = writing ? flipper_type4_write_desfire(&io)
                    : flipper_type4_read(&io, data, c->tag, c->document, c->capacity, c->size);
    furi_thread_flags_set(c->caller, 1);
    return NfcCommandStop;
}
bool flipper_nfc_type4_run(const volatile bool *stop, volatile unsigned *progress, board_nfc_tag_t *tag,
    uint8_t *document, size_t cap, size_t *size)
{
    return flipper_nfc_content_run(NULL, NULL, stop, progress, tag, document, cap, size, NULL);
}
bool flipper_nfc_content_run(const board_nfc_tag_t *expected, const nfc_content_request_t *request,
    const volatile bool *stop, volatile unsigned *progress, board_nfc_tag_t *tag, uint8_t *document,
    size_t cap, size_t *size, flipper_passport_capture_t *passport)
{
    if (furi_hal_nfc_init() != FuriHalNfcErrorNone) {
        flipper_nfc_hal_deinit();
        return false;
    }
    Context c = {.stop = stop,
        .progress = progress,
        .tag = tag,
        .document = document,
        .capacity = cap,
        .size = size,
        .caller = furi_thread_get_current_id(),
        .tx = bit_buffer_alloc(260),
        .rx = bit_buffer_alloc(260),
        .expected = expected,
        .request = request,
        .passport = passport};
    Nfc *nfc = nfc_alloc();
    NfcPoller *poller = nfc_poller_alloc(nfc, NfcProtocolIso14443_4a);
    furi_thread_flags_clear(1);
    nfc_poller_start(poller, callback, &c);
    for (unsigned waited = 0; waited < 60000; waited += 100) {
        if (furi_thread_flags_wait(1, FuriFlagWaitAny, 100) == 1 || (stop && *stop)) {
            break;
        }
    }
    c.abort = true;
    nfc_poller_stop(poller);
    nfc_poller_free(poller);
    nfc_free(nfc);
    bit_buffer_free(c.tx);
    bit_buffer_free(c.rx);
    flipper_nfc_hal_deinit();
    return c.ok && !(stop && *stop);
}
