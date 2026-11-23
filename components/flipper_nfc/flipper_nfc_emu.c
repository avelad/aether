/* Flipper-backed NFC-A card emulation. See include/flipper_nfc_emu.h and
 * docs/apps/NFC.md (layer 4, listener).
 *
 * We drive Flipper's listener protocol stack directly, without its NfcListener
 * front-end (nfc_listener.c). That front-end pulls in nfc_device.c -- the
 * all-protocols data model plus flipper_format load/save -- which we do not
 * carry. Instead we build the same 1-2 element listener chain by hand, the way
 * nfc_listener_list_alloc() does, holding the emulated data ourselves:
 *
 *   UID mode          Nfc -> iso14443_3a listener
 *   Ultralight mode   Nfc -> iso14443_3a listener -> mf_ultralight listener
 *
 * The base (iso14443_3a) listener configures the ST25R3916 as a target and
 * loads the UID/ATQA/SAK for hardware anticollision; a child listener (if any)
 * runs off the base's per-frame callback and serves the protocol's commands.
 * Our nfc_start callback dispatches raw Nfc events into the chain head, exactly
 * like nfc_listener_start_callback(). */
#include "flipper_nfc_emu.h"
#include "flipper_desfire_target.h"
#include "flipper_ndef_target.h"
#include "flipper_nfc_file.h"
#include "flipper_nfc_felica.h"
#include "flipper_nfc_ul_unlock.h"
#include <nfc/helpers/felica_crc.h>
#include <mbedtls/platform_util.h>
#include "flipper_nfc_port.h"
#include "nfc_memory.h"
#include "flipper_nfc_signal.h"
#include "flipper_nfc_v_i.h"
#include "flipper_nfc_v_signal.h"
#include <nfc/protocols/iso15693_3/iso15693_3_listener_defs.h>
#include <nfc/protocols/iso15693_3/iso15693_3_listener.h>
#include <nfc/protocols/iso15693_3/iso15693_3_listener_i.h>
#include <nfc/protocols/slix/slix_listener_defs.h>
#include <nfc/helpers/iso13239_crc.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <nfc/protocols/mf_classic/mf_classic_listener_defs.h>

#include <furi_hal.h>
#include <furi_hal_nfc.h> /* furi_hal_nfc_init, FuriHalNfcError */

#include <nfc/nfc.h>
#include <nfc/protocols/nfc_generic_event.h> /* NfcGenericEvent, NfcProtocolInvalid */
#include <nfc/protocols/nfc_listener_base.h> /* NfcListenerBase, NfcListenerRun */
#include <nfc/protocols/iso14443_3a/iso14443_3a.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a_listener_defs.h> /* nfc_listener_iso14443_3a */
#include <nfc/protocols/iso14443_3a/iso14443_3a_listener_i.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight_listener_defs.h> /* mf_ultralight_listener */

#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"

static const char *TAG = "flipper_emu";

/* How often the caller task wakes to check the stop flag. The listener itself
 * runs on Flipper's own worker thread, so this only paces the shutdown latency. */
#define EMU_POLL_MS 20

/* Dispatch context for the nfc_start callback: the chain head and the Nfc
 * instance it decodes events for, plus the caller's "reader engaging" flag. */
typedef struct {
    Nfc *nfc;
    NfcListenerRun head_run; /* iso14443_3a_listener_run, via its NfcListenerBase */
    void *head_instance; /* the iso14443_3a listener instance */
    volatile uint8_t *active; /* mirrors reader activation for the UI (may be NULL) */
} EmuDispatch;

/* Runs on Flipper's worker thread. Mirror nfc_listener_start_callback(): wrap the
 * raw Nfc event as a generic event addressed to the chain head and run it. We
 * also surface reader activation to the caller for the "a reader is reading you"
 * state. */
static NfcCommand emu_start_callback(NfcEvent event, void *context)
{
    EmuDispatch *d = context;

    if (d->active != NULL) {
        if (event.type == NfcEventTypeListenerActivated) {
            *d->active = 1;
        } else if (event.type == NfcEventTypeFieldOff) {
            *d->active = 0;
        }
    }

    NfcGenericEvent generic_event = {
        .protocol = NfcProtocolInvalid,
        .instance = d->nfc,
        .event_data = &event,
    };
    return d->head_run(generic_event, d->head_instance);
}

/* Tail-listener callback. The protocol listeners answer reader commands
 * themselves; this only fields the events they escalate (an Ultralight PWD_AUTH,
 * a raw ISO14443-3A frame in UID mode). We have nothing to add, so keep going. */
static NfcCommand emu_tail_callback(NfcGenericEvent event, void *context)
{
    (void)event;
    (void)context;
    return NfcCommandContinue;
}

typedef struct {
    FlipperDesfireTarget *desfire;
    FlipperNdefTarget ndef;
    uint8_t *message;
    BitBuffer *tx;
} IsoDepListener;

static void desfire_random(void *context, uint8_t *bytes, size_t size)
{
    (void)context;
    furi_hal_random_fill_buf(bytes, size);
}

static NfcCommand isodep_event(NfcGenericEvent event, void *context)
{
    IsoDepListener *listener = context;
    const Iso14443_3aListenerEvent *frame = event.event_data;
    if (frame->type == Iso14443_3aListenerEventTypeFieldOff ||
        frame->type == Iso14443_3aListenerEventTypeHalted) {
        if (listener->desfire) {
            flipper_desfire_target_reset(listener->desfire);
        } else {
            flipper_ndef_target_reset(&listener->ndef);
        }
    }
    if (frame->type == Iso14443_3aListenerEventTypeReceivedStandardFrame) {
        const BitBuffer *input = frame->data->buffer;
        const uint8_t *bytes = bit_buffer_get_data(input);
        size_t length = bit_buffer_get_size_bytes(input);
        uint8_t response[64];
        size_t size = listener->desfire
                          ? flipper_desfire_target_frame(listener->desfire, bytes, length, response)
                          : flipper_ndef_target_frame(&listener->ndef, bytes, length, response);
        if (size) {
            bit_buffer_copy_bytes(listener->tx, response, size);
            iso14443_3a_listener_send_standard_frame(event.instance, listener->tx);
        }
    }
    return NfcCommandContinue;
}

typedef struct {
    const flipper_emu_request_t *request;
    Iso14443_3aListener *listener;
    BitBuffer *tx;
    bool found;
} PasswordCapture;

static NfcCommand capture_password(NfcGenericEvent event, void *context)
{
    PasswordCapture *capture = context;
    const flipper_emu_request_t *req = capture->request;
    const Iso14443_3aListenerEvent *rx = event.event_data;
    if (*req->stop || __atomic_load_n(&capture->found, __ATOMIC_ACQUIRE)) {
        return NfcCommandReset;
    }
    if (rx->type != Iso14443_3aListenerEventTypeReceivedStandardFrame) {
        return NfcCommandReset;
    }
    const BitBuffer *frame = rx->data->buffer;
    if (bit_buffer_get_size(frame) % 8) {
        return NfcCommandReset;
    }
    /* The ISO14443-3A listener's 256-byte buffer also holds CRC-A. */
    uint8_t reply[254];
    size_t size;
    nfc_ul_capture_action_t action = flipper_ul_capture_command(req->tag, req->dump, req->dump_len,
        bit_buffer_get_data(frame), bit_buffer_get_size_bytes(frame), reply, sizeof reply, &size);
    if (action == NFC_UL_CAPTURE_REPLY) {
        bit_buffer_copy_bytes(capture->tx, reply, size);
        iso14443_3a_listener_send_standard_frame(capture->listener, capture->tx);
    } else {
        if (action == NFC_UL_CAPTURE_PASSWORD) {
            memcpy(req->captured_pwd, reply, 4);
            mbedtls_platform_zeroize(reply, 4);
            __atomic_store_n(&capture->found, true, __ATOMIC_RELEASE);
        }
        /* The target has no verified PACK. Reply with a four-bit NAK. */
        bit_buffer_set_size(capture->tx, 4);
        bit_buffer_set_byte(capture->tx, 0, 0);
        iso14443_3a_listener_tx(capture->listener, capture->tx);
    }
    return NfcCommandContinue;
}

/* Build a fully-initialised MfUltralightData from the saved dump. mf_ultralight_alloc
 * uses malloc (not calloc), so zero everything but keep the freshly-allocated
 * iso14443_3a_data pointer it set up. */
static MfUltralightData *emu_build_ultralight(const flipper_emu_request_t *req)
{
    MfUltralightData *data = mf_ultralight_alloc();
    Iso14443_3aData *iso = data->iso14443_3a_data;

    memset(data, 0, sizeof(*data));
    memset(iso, 0, sizeof(*iso));
    data->iso14443_3a_data = iso;

    memcpy(iso->uid, req->uid, req->uid_len);
    iso->uid_len = req->uid_len;
    iso->atqa[0] = req->atqa[0];
    iso->atqa[1] = req->atqa[1];
    iso->sak = req->sak;

    size_t pages = req->dump_len / MF_ULTRALIGHT_PAGE_SIZE;
    if (pages > MF_ULTRALIGHT_MAX_PAGE_NUM) {
        pages = MF_ULTRALIGHT_MAX_PAGE_NUM;
    }
    for (size_t i = 0; i < pages; i++) {
        memcpy(data->page[i].data, req->dump + i * MF_ULTRALIGHT_PAGE_SIZE, MF_ULTRALIGHT_PAGE_SIZE);
    }
    data->pages_read = (uint16_t)pages;
    data->pages_total = (uint16_t)pages;
    uint8_t type = 0;
    nfc_ul_model(req->ultralight_identified, req->ultralight_type, req->version, &type);
    data->type = (MfUltralightType)type;
    memcpy(&data->version, req->version, 8);
    memcpy(data->signature.data, req->signature, sizeof req->signature);
    for (unsigned i = 0; i < 3; i++) {
        data->counter[i].counter = req->counters[i];
        data->tearing_flag[i].data = req->tearing[i];
    }
    data->auth_attempts = req->auth_attempts;

    return data;
}

static MfClassicData *emu_build_classic(const flipper_emu_request_t *req)
{
    MfClassicData *data = mf_classic_alloc();
    Iso14443_3aData *saved_iso = data->iso14443_3a_data;
    memset(data, 0, sizeof *data);
    data->iso14443_3a_data = saved_iso;
    if (req->blocks == 20) {
        data->type = MfClassicTypeMini;
    } else if (req->blocks == 64) {
        data->type = MfClassicType1k;
    } else {
        data->type = MfClassicType4k;
    }
    Iso14443_3aData *iso = data->iso14443_3a_data;
    memset(iso, 0, sizeof *iso);
    memcpy(iso->uid, req->uid, req->uid_len);
    iso->uid_len = req->uid_len;
    memcpy(iso->atqa, req->atqa, 2);
    iso->sak = req->sak;
    for (unsigned b = 0; b < req->blocks; b++) {
        MfClassicBlock block;
        memcpy(block.data, req->dump + b * 16, 16);
        mf_classic_set_block_read(data, (uint8_t)b, &block);
    }
    data->key_a_mask = req->key_a_mask;
    data->key_b_mask = req->key_b_mask;
    return data;
}

/* Guard ranges before upstream helpers index the block arrays. Reader frames
 * are untrusted, including CRC-valid requests. Unknown passwords stay unknown. */
typedef struct {
    void *listener;
    const board_nfc_tag_t *tag;
} VChild;
static NfcCommand v_child(NfcGenericEvent event, void *context)
{
    VChild *child = context;
    Iso15693_3ListenerEvent *e = event.event_data;
    if (e->type == Iso15693_3ListenerEventTypeCustomCommand) {
        const uint8_t *p = bit_buffer_get_data(e->data->buffer);
        size_t n = bit_buffer_get_size_bytes(e->data->buffer);
        size_t at = 3 + ((p[0] & 0x20) ? 8 : 0);
        if (n < at || p[2] != 4) {
            return NfcCommandContinue;
        }
        if (p[1] == 0xb3 && n > at) {
            const uint8_t id = p[at];
            if (!id || (id & (id - 1))) {
                return NfcCommandContinue;
            }
            if (!child->tag->slix_accept_all && !(id & child->tag->slix_password_mask)) {
                return NfcCommandContinue;
            }
        }
    }
    return nfc_listener_slix.run(event, child->listener);
}
static NfcCommand v_head(NfcGenericEvent event, void *context)
{
    EmuDispatch *dispatch = context;
    NfcEvent *e = event.event_data;
    if (e->type == NfcEventTypeRxEnd) {
        BitBuffer *buffer = e->data.buffer;
        size_t n = bit_buffer_get_size_bytes(buffer);
        Iso15693_3Listener *listener = dispatch->head_instance;
        if (!n && listener->session_state.wait_for_eof) {
            // Keep the pending response intact when the reader sends EOF alone.
            iso15693_3_listener_process_single_eof(listener);
            return NfcCommandContinue;
        }
        if (n && iso13239_crc_check(Iso13239CrcTypeDefault, buffer)) {
            const uint8_t *p = bit_buffer_get_data(buffer);
            size_t at = 2 + ((p[0] & 0x20) ? 8 : 0);
            const Iso15693_3Data *data = nfc_listener_iso15693_3.get_data(dispatch->head_instance);
            if (n < 4 || (p[0] & 1)) {
                return NfcCommandContinue; /* single subcarrier */
            }
            if (!p[1]) {
                return NfcCommandContinue;
            }
            if (p[1] >= 0x20 && p[1] <= 0x24 && (n <= at + 2 || p[at] >= data->system_info.block_count)) {
                return NfcCommandContinue;
            }
            if ((p[1] == 0x23 || p[1] == 0x24 || p[1] == 0x2c) &&
                (n <= at + 3 || (unsigned)p[at] + p[at + 1] >= data->system_info.block_count)) {
                return NfcCommandContinue;
            }
            /* Upstream indexes multi-write data by absolute block number.
             * Only a zero-based range fits the received data buffer. */
            if (p[1] == 0x24 && p[at] != 0) {
                return NfcCommandContinue;
            }
            if (p[1] == 0x2c && p[at + 1] + 1u > ISO15693_3_LISTENER_BUFFER_SIZE - 3u) {
                return NfcCommandContinue;
            }
        }
    }
    return emu_start_callback(*e, dispatch);
}
static NfcCommand v_callback(NfcEvent event, void *context)
{
    NfcGenericEvent generic = {.protocol = NfcProtocolInvalid, .event_data = &event};
    return v_head(generic, context);
}
static flipper_emu_result_t emu_v(const flipper_emu_request_t *req)
{
    if (!req->stop || !req->dump || !flipper_nfc_v_emulatable(req->tag, req->dump_len) ||
        !flipper_nfc_signal_supported() || !flipper_nfc_v_signal_init()) {
        return FLIPPER_EMU_ERROR;
    }
    if (furi_hal_nfc_init() != FuriHalNfcErrorNone) {
        flipper_nfc_hal_deinit();
        flipper_nfc_v_signal_deinit();
        return FLIPPER_EMU_ERROR;
    }
    const board_nfc_tag_t *tag = req->tag;
    SlixData *slix = tag->slix_identified ? slix_alloc() : NULL;
    Iso15693_3Data *iso = slix ? slix->iso15693_3_data : iso15693_3_alloc();
    flipper_nfc_v_to_iso(iso, tag, req->dump, req->dump_len);
    if (slix) {
        flipper_nfc_v_to_slix(slix, tag);
    }
    Nfc *nfc = nfc_alloc();
    void *base = nfc_listener_iso15693_3.alloc(nfc, iso);
    /* The transparent seam schedules RMT against the captured EOF timestamp;
     * the STM32-specific software delay compensation does not apply. */
    nfc_set_fdt_listen_fc(nfc, 14);
    VChild child = {.tag = tag};
    if (slix) {
        child.listener = nfc_listener_slix.alloc(base, slix);
        nfc_listener_iso15693_3.set_callback(base, v_child, &child);
    }
    EmuDispatch dispatch = {
        .nfc = nfc, .head_run = nfc_listener_iso15693_3.run, .head_instance = base, .active = req->active};
    if (req->active) {
        *req->active = 0;
    }
    nfc_start(nfc, v_callback, &dispatch);
    while (!*req->stop) {
        vTaskDelay(pdMS_TO_TICKS(EMU_POLL_MS));
    }
    nfc_stop(nfc);
    if (child.listener) {
        nfc_listener_slix.free(child.listener);
    }
    nfc_listener_iso15693_3.free(base);
    nfc_free(nfc);
    if (slix) {
        slix_free(slix);
    } else {
        iso15693_3_free(iso);
    }
    flipper_nfc_hal_deinit();
    flipper_nfc_v_signal_deinit();
    if (req->active) {
        *req->active = 0;
    }
    return FLIPPER_EMU_DONE;
}

typedef struct {
    flipper_felica_card_t card;
    Nfc *nfc;
    BitBuffer *tx;
    volatile uint8_t *active;
} FelicaEmulation;

static NfcCommand felica_event(NfcEvent event, void *context)
{
    FelicaEmulation *session = context;
    if (event.type == NfcEventTypeFieldOff || event.type == NfcEventTypeUserAbort) {
        flipper_felica_reset_session(&session->card);
        if (session->active) {
            *session->active = 0;
        }
    } else if (event.type == NfcEventTypeListenerActivated) {
        if (session->active) {
            *session->active = 1;
        }
    } else if (event.type == NfcEventTypeRxEnd) {
        BitBuffer *rx = event.data.buffer;
        size_t received = bit_buffer_get_size_bytes(rx);
        if (received < 4 || !felica_crc_check(rx)) {
            return NfcCommandReset;
        }
        const uint8_t *frame = bit_buffer_get_data(rx);
        /* The wildcard response is generated by passive target hardware. */
        if (received == 8 && frame[1] == 0 && frame[2] == 0xff && frame[3] == 0xff) {
            return NfcCommandReset;
        }
        uint8_t reply[80];
        size_t count = flipper_felica_respond(&session->card, frame, received - 2, reply, sizeof reply);
        if (!count) {
            return NfcCommandReset;
        }
        if (frame[1] == 0) {
            nfc_felica_listener_timer_anticol_start(session->nfc, 0);
        }
        bit_buffer_copy_bytes(session->tx, reply, count);
        felica_crc_append(session->tx);
        nfc_listener_tx(session->nfc, session->tx);
        if (session->active) {
            *session->active = 1;
        }
    }
    return NfcCommandContinue;
}

static flipper_emu_result_t emu_felica(const flipper_emu_request_t *req)
{
    if (!req->stop || !flipper_felica_emulatable(req->tag, req->dump, req->dump_len)) {
        return FLIPPER_EMU_ERROR;
    }
    if (furi_hal_nfc_init() != FuriHalNfcErrorNone) {
        flipper_nfc_hal_deinit();
        return FLIPPER_EMU_ERROR;
    }
    FelicaEmulation session = {
        .card = {.tag = req->tag}, .nfc = nfc_alloc(), .tx = bit_buffer_alloc(82), .active = req->active};
    memcpy(session.card.memory, req->dump, NFC_F_DUMP_BYTES);
    const uint8_t *sys = req->dump + 20 * NFC_F_RECORD_BYTES + 2;
    nfc_set_fdt_listen_fc(session.nfc, 0);
    nfc_config(session.nfc, NfcModeListener, NfcTechFelica);
    nfc_felica_listener_set_sensf_res_data(
        session.nfc, req->tag->uid, 8, req->tag->protocol_data, 8, sys[0] | ((uint16_t)sys[1] << 8));
    if (req->active) {
        *req->active = 0;
    }
    nfc_start(session.nfc, felica_event, &session);
    do {
        vTaskDelay(pdMS_TO_TICKS(EMU_POLL_MS));
    } while (!*req->stop);
    nfc_stop(session.nfc);
    bit_buffer_free(session.tx);
    nfc_free(session.nfc);
    mbedtls_platform_zeroize(&session.card, sizeof session.card);
    flipper_nfc_hal_deinit();
    return FLIPPER_EMU_DONE;
}

/* The ISO-DEP layer behind a DESFire or Type 4 NDEF emulation. */
static bool isodep_setup(const flipper_emu_request_t *req, IsoDepListener *isodep, bool ndef)
{
    if (req->mode == FLIPPER_EMU_MODE_DESFIRE) {
        isodep->desfire = flipper_desfire_target_alloc(req->dump, req->dump_len, req->uid, req->uid_len);
        if (!isodep->desfire) {
            return false;
        }
        if (req->desfire_key_count && !flipper_desfire_target_set_keys(isodep->desfire, req->desfire_keys,
                                          req->desfire_key_count, desfire_random, NULL)) {
            flipper_desfire_target_free(isodep->desfire);
            return false;
        }
    } else if (ndef) {
        isodep->message = flipper_nfc_file_ndef(req->dump, req->dump_len, &isodep->ndef.size);
        if (!isodep->message) {
            return false;
        }
        isodep->ndef.message = isodep->message;
    }
    return true;
}

/* The tail escalates protocol events to the user callback. */
static void tail_callback_set(void *tail, bool classic, bool ultralight, bool capturing,
    PasswordCapture *capture, IsoDepListener *isodep, bool ndef)
{
    if (classic) {
        mf_classic_listener.set_callback(tail, emu_tail_callback, NULL);
    } else if (ultralight) {
        mf_ultralight_listener.set_callback(tail, emu_tail_callback, NULL);
    } else if (capturing) {
        nfc_listener_iso14443_3a.set_callback(tail, capture_password, capture);
    } else if (isodep->desfire || ndef) {
        isodep->tx = bit_buffer_alloc(64);
        nfc_listener_iso14443_3a.set_callback(tail, isodep_event, isodep);
    } else {
        nfc_listener_iso14443_3a.set_callback(tail, emu_tail_callback, NULL);
    }
}

static void emu_log(
    const flipper_emu_request_t *req, bool capturing, bool classic, bool ultralight, bool desfire, bool ndef)
{
    ESP_LOGI(TAG, "emulating %s, UID %u bytes, SAK %02X%s",
        capturing    ? "Ultralight/NTAG reader unlock"
        : classic    ? "MIFARE Classic"
        : ultralight ? "MIFARE Ultralight/NTAG"
        : desfire    ? (req->desfire_key_count ? "DESFire authenticated" : "DESFire public files")
        : ndef       ? "Type 4 NDEF"
                     : "NFC-A",
        req->uid_len, req->sak,
        classic || ultralight || capturing || desfire || ndef ? "" : " (anticollision only)");
}

/* Listener data is stable after nfc_stop joins the NFC worker. Publish data blocks only, retaining the baseline's manufacturer and trailers. */
static void classic_publish(const flipper_emu_request_t *req, const MfClassicData *mfc_data)
{
    if (!req->classic_snapshot || !req->classic_changed) {
        return;
    }
    for (unsigned i = 1; i < req->blocks; i++) {
        uint8_t *before = req->classic_snapshot + i * 16u;
        if (nfc_classic_data_block(i) && memcmp(before, mfc_data->block[i].data, 16) != 0) {
            memcpy(before, mfc_data->block[i].data, 16);
            *req->classic_changed = true;
        }
    }
}

/* UID mode: the anticollision answer alone, from the request. */
static Iso14443_3aData *uid_only(const flipper_emu_request_t *req, Iso14443_3aData *uid_data)
{
    memset(uid_data, 0, sizeof *uid_data);
    memcpy(uid_data->uid, req->uid, req->uid_len);
    uid_data->uid_len = req->uid_len;
    uid_data->atqa[0] = req->atqa[0];
    uid_data->atqa[1] = req->atqa[1];
    uid_data->sak = req->sak;
    return uid_data;
}

static void children_free(void *mfc_listener, void *ul_listener)
{
    if (mfc_listener != NULL) {
        mf_classic_listener.free(mfc_listener);
    }
    if (ul_listener != NULL) {
        mf_ultralight_listener.free(ul_listener);
    }
}

/* An NFC-A request carries what its listener needs: a capture an Ultralight to
 * unlock, a memory emulation a complete dump of the right size. */
static bool emu_request_valid(const flipper_emu_request_t *req)
{
    if (req == NULL || req->stop == NULL || !nfc_a_uid_valid(req->uid_len)) {
        return false;
    }
    if (req->captured_pwd != NULL && (req->mode != FLIPPER_EMU_MODE_UID ||
                                         !flipper_ul_capture_ready(req->tag, req->dump, req->dump_len))) {
        return false;
    }
    uint8_t type;
    if (req->mode == FLIPPER_EMU_MODE_ULTRALIGHT &&
        (!req->dump || !nfc_ul_model(req->ultralight_identified, req->ultralight_type, req->version, &type) ||
            req->dump_len != nfc_ul_pages(type) * 4u)) {
        return false;
    }
    return req->mode != FLIPPER_EMU_MODE_CLASSIC ||
           (flipper_nfc_signal_supported() && req->dump && req->dump_len == (size_t)req->blocks * 16 &&
               nfc_classic_complete(req->valid_blocks, req->blocks, req->key_a_mask, req->key_b_mask));
}

flipper_emu_result_t flipper_emu_run(const flipper_emu_request_t *req)
{
    if (req && req->mode == FLIPPER_EMU_MODE_FELICA) {
        return emu_felica(req);
    }
    if (req && req->mode == FLIPPER_EMU_MODE_ISO15693) {
        return emu_v(req);
    }
    if (!emu_request_valid(req)) {
        return FLIPPER_EMU_ERROR;
    }
    const bool capturing = req->captured_pwd != NULL;
    const bool classic = req->mode == FLIPPER_EMU_MODE_CLASSIC;
    if (classic && !flipper_nfc_signal_init()) {
        return FLIPPER_EMU_ERROR;
    }
    IsoDepListener isodep = {0};
    const bool ndef = req->mode == FLIPPER_EMU_MODE_NDEF;
    if (!isodep_setup(req, &isodep, ndef)) {
        return FLIPPER_EMU_ERROR;
    }
    if (req->active != NULL) {
        *req->active = 0;
    }

    /* Full HAL bring-up: reset/configure the chip, verify its ID over the board bus, arm
     * the per-board IRQ ISR + timers. Torn down by flipper_nfc_hal_deinit() below. */
    FuriHalNfcError he = furi_hal_nfc_init();
    if (he != FuriHalNfcErrorNone) {
        ESP_LOGE(TAG, "furi_hal_nfc_init failed: %d", (int)he);
        flipper_nfc_hal_deinit();
        if (classic) {
            flipper_nfc_signal_deinit();
        }
        flipper_desfire_target_free(isodep.desfire);
        free(isodep.message);
        return FLIPPER_EMU_ERROR;
    }

    Nfc *nfc = nfc_alloc();

    const bool ultralight = (req->mode == FLIPPER_EMU_MODE_ULTRALIGHT) && req->dump != NULL &&
                            req->dump_len >= MF_ULTRALIGHT_PAGE_SIZE;

    /* The base (iso14443_3a) listener needs its Iso14443_3aData to outlive it:
     * in UID mode it is this stack struct; in Ultralight mode it is the one
     * mf_ultralight_alloc() owns, freed with the MfUltralightData at the end. */
    Iso14443_3aData uid_data;
    MfUltralightData *ul_data = NULL;
    MfClassicData *mfc_data = NULL;
    Iso14443_3aData *iso_data;

    if (classic) {
        mfc_data = emu_build_classic(req);
        iso_data = mfc_data->iso14443_3a_data;
    } else if (ultralight) {
        ul_data = emu_build_ultralight(req);
        iso_data = ul_data->iso14443_3a_data;
    } else {
        iso_data = uid_only(req, &uid_data);
    }

    /* Chain head: the iso14443_3a listener, allocated on the Nfc instance. Its
     * alloc configures listener mode + hardware anticollision from iso_data. */
    void *iso_listener = nfc_listener_iso14443_3a.alloc(nfc, iso_data);
    void *ul_listener = NULL;
    void *mfc_listener = NULL;
    void *tail = iso_listener;
    PasswordCapture capture = {.request = req, .listener = iso_listener};
    if (capturing) {
        capture.tx = bit_buffer_alloc(254);
    }

    if (ultralight) {
        /* Child listener runs off the base's per-frame callback. */
        ul_listener = mf_ultralight_listener.alloc(iso_listener, ul_data);
        nfc_listener_iso14443_3a.set_callback(iso_listener, mf_ultralight_listener.run, ul_listener);
        tail = ul_listener;
    }

    if (classic) {
        mfc_listener = mf_classic_listener.alloc(iso_listener, mfc_data);
        nfc_listener_iso14443_3a.set_callback(iso_listener, mf_classic_listener.run, mfc_listener);
        tail = mfc_listener;
    }

    /* The tail escalates protocol events to the user callback. */
    tail_callback_set(tail, classic, ultralight, capturing, &capture, &isodep, ndef);

    EmuDispatch dispatch = {
        .nfc = nfc,
        .head_run = nfc_listener_iso14443_3a.run,
        .head_instance = iso_listener,
        .active = req->active,
    };

    emu_log(req, capturing, classic, ultralight, isodep.desfire != NULL, ndef);

    nfc_start(nfc, emu_start_callback, &dispatch);

    const TickType_t started = xTaskGetTickCount();
    while (!*req->stop && (!capturing || (!__atomic_load_n(&capture.found, __ATOMIC_ACQUIRE) &&
                                             xTaskGetTickCount() - started < pdMS_TO_TICKS(45000)))) {
        vTaskDelay(pdMS_TO_TICKS(EMU_POLL_MS));
    }

    nfc_stop(nfc);
    if (isodep.tx) {
        bit_buffer_free(isodep.tx);
    }
    flipper_desfire_target_free(isodep.desfire);
    free(isodep.message);
    if (classic) {
        classic_publish(req, mfc_data);
    }
    const bool captured = __atomic_load_n(&capture.found, __ATOMIC_ACQUIRE);
    if (capture.tx) {
        bit_buffer_free(capture.tx);
    }

    /* Free the chain child-first, then the base, mirroring the alloc order in
     * reverse; then release the data the listeners only borrowed. */
    children_free(mfc_listener, ul_listener);
    nfc_listener_iso14443_3a.free(iso_listener);
    if (ul_data != NULL) {
        mf_ultralight_free(ul_data);
    }
    if (mfc_data != NULL) {
        mf_classic_free(mfc_data);
    }

    nfc_free(nfc);
    flipper_nfc_hal_deinit();
    if (classic) {
        flipper_nfc_signal_deinit();
    }

    if (req->active != NULL) {
        *req->active = 0;
    }
    return capturing && (!captured || *req->stop) ? FLIPPER_EMU_ERROR : FLIPPER_EMU_DONE;
}
