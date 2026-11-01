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
#include "flipper_nfc_port.h"
#include "nfc_memory.h"
#include "flipper_nfc_signal.h"
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <nfc/protocols/mf_classic/mf_classic_listener_defs.h>

#include <furi_hal_nfc.h> /* furi_hal_nfc_init, FuriHalNfcError */

#include <nfc/nfc.h>
#include <nfc/protocols/nfc_generic_event.h> /* NfcGenericEvent, NfcProtocolInvalid */
#include <nfc/protocols/nfc_listener_base.h> /* NfcListenerBase, NfcListenerRun */
#include <nfc/protocols/iso14443_3a/iso14443_3a.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a_listener_defs.h> /* nfc_listener_iso14443_3a */
#include <nfc/protocols/mf_ultralight/mf_ultralight.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight_listener_defs.h> /* mf_ultralight_listener */

#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"

static const char* TAG = "flipper_emu";

/* How often the caller task wakes to check the stop flag. The listener itself
 * runs on Flipper's own worker thread, so this only paces the shutdown latency. */
#define EMU_POLL_MS 20

/* Dispatch context for the nfc_start callback: the chain head and the Nfc
 * instance it decodes events for, plus the caller's "reader engaging" flag. */
typedef struct {
    Nfc* nfc;
    NfcListenerRun head_run; /* iso14443_3a_listener_run, via its NfcListenerBase */
    void* head_instance; /* the iso14443_3a listener instance */
    volatile uint8_t* active; /* mirrors reader activation for the UI (may be NULL) */
} EmuDispatch;

/* Runs on Flipper's worker thread. Mirror nfc_listener_start_callback(): wrap the
 * raw Nfc event as a generic event addressed to the chain head and run it. We
 * also surface reader activation to the caller for the "a reader is reading you"
 * state. */
static NfcCommand emu_start_callback(NfcEvent event, void* context) {
    EmuDispatch* d = context;

    if(d->active != NULL) {
        if(event.type == NfcEventTypeListenerActivated) {
            *d->active = 1;
        } else if(event.type == NfcEventTypeFieldOff) {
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
static NfcCommand emu_tail_callback(NfcGenericEvent event, void* context) {
    (void)event;
    (void)context;
    return NfcCommandContinue;
}

/* The version is captured from GET_VERSION, never inferred from a partial dump. */
static MfUltralightType emu_ultralight_type(const uint8_t version[8]) {
    switch(version[6]) {
    case 0x0f: return MfUltralightTypeNTAG213;
    case 0x11: return MfUltralightTypeNTAG215;
    default: return MfUltralightTypeNTAG216;
    }
}

/* Build a fully-initialised MfUltralightData from the saved dump. mf_ultralight_alloc
 * uses malloc (not calloc), so zero everything but keep the freshly-allocated
 * iso14443_3a_data pointer it set up. */
static MfUltralightData* emu_build_ultralight(const flipper_emu_request_t* req) {
    MfUltralightData* data = mf_ultralight_alloc();
    Iso14443_3aData* iso = data->iso14443_3a_data;

    memset(data, 0, sizeof(*data));
    memset(iso, 0, sizeof(*iso));
    data->iso14443_3a_data = iso;

    memcpy(iso->uid, req->uid, req->uid_len);
    iso->uid_len = req->uid_len;
    iso->atqa[0] = req->atqa[0];
    iso->atqa[1] = req->atqa[1];
    iso->sak = req->sak;

    size_t pages = req->dump_len / MF_ULTRALIGHT_PAGE_SIZE;
    if(pages > MF_ULTRALIGHT_MAX_PAGE_NUM) pages = MF_ULTRALIGHT_MAX_PAGE_NUM;
    for(size_t i = 0; i < pages; i++) {
        memcpy(data->page[i].data, req->dump + i * MF_ULTRALIGHT_PAGE_SIZE, MF_ULTRALIGHT_PAGE_SIZE);
    }
    data->pages_read = (uint16_t)pages;
    data->pages_total = (uint16_t)pages;
    data->type = emu_ultralight_type(req->version);
    memcpy(&data->version, req->version, 8);
    memcpy(data->signature.data, req->signature, sizeof req->signature);
    for(unsigned i = 0; i < 3; i++) {
        data->counter[i].counter = req->counters[i];
        data->tearing_flag[i].data = req->tearing[i];
    }
    data->auth_attempts = req->auth_attempts;

    return data;
}

static MfClassicData *emu_build_classic(const flipper_emu_request_t *req) {
    MfClassicData *data = mf_classic_alloc();
    Iso14443_3aData *saved_iso = data->iso14443_3a_data;
    memset(data, 0, sizeof *data);
    data->iso14443_3a_data = saved_iso;
    data->type = req->blocks == 20 ? MfClassicTypeMini : req->blocks == 64 ? MfClassicType1k : MfClassicType4k;
    Iso14443_3aData *iso = data->iso14443_3a_data;
    memset(iso, 0, sizeof *iso);
    memcpy(iso->uid, req->uid, req->uid_len); iso->uid_len = req->uid_len;
    memcpy(iso->atqa, req->atqa, 2); iso->sak = req->sak;
    for (unsigned b = 0; b < req->blocks; b++) {
        MfClassicBlock block;
        memcpy(block.data, req->dump + b * 16, 16);
        mf_classic_set_block_read(data, (uint8_t)b, &block);
    }
    data->key_a_mask = req->key_a_mask; data->key_b_mask = req->key_b_mask;
    return data;
}

flipper_emu_result_t flipper_emu_run(const flipper_emu_request_t* req) {
    if(req == NULL || req->stop == NULL || !nfc_a_uid_valid(req->uid_len))
        return FLIPPER_EMU_ERROR;
    nfc_t2t_geometry_t geometry;
    if(req->mode == FLIPPER_EMU_MODE_ULTRALIGHT &&
       (!req->dump || !nfc_t2t_geometry(req->version, &geometry) ||
        req->dump_len != (size_t)geometry.pages * 4)) return FLIPPER_EMU_ERROR;
    const bool classic = req->mode == FLIPPER_EMU_MODE_CLASSIC;
    if (classic && (!flipper_nfc_signal_supported() || !req->dump ||
        req->dump_len != (size_t)req->blocks * 16 ||
        !nfc_classic_complete(req->valid_blocks, req->blocks, req->key_a_mask, req->key_b_mask)))
        return FLIPPER_EMU_ERROR;
    if (classic && !flipper_nfc_signal_init()) return FLIPPER_EMU_ERROR;
    if(req->active != NULL) *req->active = 0;

    /* Full HAL bring-up: reset/configure the chip, verify its ID over the board bus, arm
     * the per-board IRQ ISR + timers. Torn down by flipper_nfc_hal_deinit() below. */
    FuriHalNfcError he = furi_hal_nfc_init();
    if(he != FuriHalNfcErrorNone) {
        ESP_LOGE(TAG, "furi_hal_nfc_init failed: %d", (int)he);
        flipper_nfc_hal_deinit();
        if (classic) flipper_nfc_signal_deinit();
        return FLIPPER_EMU_ERROR;
    }

    Nfc* nfc = nfc_alloc();

    const bool ultralight = (req->mode == FLIPPER_EMU_MODE_ULTRALIGHT) && req->dump != NULL &&
                            req->dump_len >= MF_ULTRALIGHT_PAGE_SIZE;

    /* The base (iso14443_3a) listener needs its Iso14443_3aData to outlive it:
     * in UID mode it is this stack struct; in Ultralight mode it is the one
     * mf_ultralight_alloc() owns, freed with the MfUltralightData at the end. */
    Iso14443_3aData uid_data;
    MfUltralightData* ul_data = NULL;
    MfClassicData* mfc_data = NULL;
    Iso14443_3aData* iso_data;

    if(classic) {
        mfc_data = emu_build_classic(req);
        iso_data = mfc_data->iso14443_3a_data;
    } else if(ultralight) {
        ul_data = emu_build_ultralight(req);
        iso_data = ul_data->iso14443_3a_data;
    } else {
        memset(&uid_data, 0, sizeof(uid_data));
        memcpy(uid_data.uid, req->uid, req->uid_len);
        uid_data.uid_len = req->uid_len;
        uid_data.atqa[0] = req->atqa[0];
        uid_data.atqa[1] = req->atqa[1];
        uid_data.sak = req->sak;
        iso_data = &uid_data;
    }

    /* Chain head: the iso14443_3a listener, allocated on the Nfc instance. Its
     * alloc configures listener mode + hardware anticollision from iso_data. */
    void* iso_listener = nfc_listener_iso14443_3a.alloc(nfc, iso_data);
    void* ul_listener = NULL;
    void* mfc_listener = NULL;
    void* tail = iso_listener;

    if(ultralight) {
        /* Child listener runs off the base's per-frame callback. */
        ul_listener = mf_ultralight_listener.alloc(iso_listener, ul_data);
        nfc_listener_iso14443_3a.set_callback(
            iso_listener, mf_ultralight_listener.run, ul_listener);
        tail = ul_listener;
    }

    if (classic) {
        mfc_listener = mf_classic_listener.alloc(iso_listener, mfc_data);
        nfc_listener_iso14443_3a.set_callback(iso_listener, mf_classic_listener.run, mfc_listener);
        tail = mfc_listener;
    }

    /* The tail escalates protocol events to the user callback. */
    if(classic) {
        mf_classic_listener.set_callback(tail, emu_tail_callback, NULL);
    } else if(ultralight) {
        mf_ultralight_listener.set_callback(tail, emu_tail_callback, NULL);
    } else {
        nfc_listener_iso14443_3a.set_callback(tail, emu_tail_callback, NULL);
    }

    EmuDispatch dispatch = {
        .nfc = nfc,
        .head_run = nfc_listener_iso14443_3a.run,
        .head_instance = iso_listener,
        .active = req->active,
    };

    ESP_LOGI(
        TAG,
        "emulating %s, UID %u bytes, SAK %02X%s",
        classic ? "MIFARE Classic" : ultralight ? "MIFARE Ultralight/NTAG" : "NFC-A (UID only)",
        req->uid_len,
        req->sak,
        classic || ultralight ? "" : " (anticollision only)");

    nfc_start(nfc, emu_start_callback, &dispatch);

    while(!*req->stop) {
        vTaskDelay(pdMS_TO_TICKS(EMU_POLL_MS));
    }

    nfc_stop(nfc);

    /* Free the chain child-first, then the base, mirroring the alloc order in
     * reverse; then release the data the listeners only borrowed. */
    if(mfc_listener != NULL) mf_classic_listener.free(mfc_listener);
    if(ul_listener != NULL) mf_ultralight_listener.free(ul_listener);
    nfc_listener_iso14443_3a.free(iso_listener);
    if(ul_data != NULL) mf_ultralight_free(ul_data);
    if(mfc_data != NULL) mf_classic_free(mfc_data);

    nfc_free(nfc);
    flipper_nfc_hal_deinit();
    if(classic) flipper_nfc_signal_deinit();

    if(req->active != NULL) *req->active = 0;
    return FLIPPER_EMU_DONE;
}
