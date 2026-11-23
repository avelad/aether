/* Flipper-backed Magic sessions. The board owns the chip and holds the source
 * and prepared target across detect/confirm/clone; a worker never touches LVGL. */
#include "flipper_nfc_magic.h"
#include "flipper_nfc_port.h"
#include <furi.h>
#include <furi_hal_nfc.h>
#include <nfc/nfc.h>
#include <nfc/nfc_poller.h>
#include <nfc/helpers/iso14443_crc.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a_poller.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_i.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

typedef enum {
    Probe1A,
    Probe1B,
    Probe4,
    Identify4,
    Probe2,
    CloneRaw,
    ClassicJob,
    VerifyIdentity
} Mode;
typedef struct {
    Nfc *nfc;
    Mode mode;
    FuriThreadId caller;
    BitBuffer *tx, *rx;
    Iso14443_3aPoller *iso;
    MfClassicPoller *classic;
    const volatile bool *stop;
    bool ok, attempted, observed;
    board_nfc_magic_target_t *target;
    const board_nfc_magic_target_t *prepared;
    const board_nfc_tag_t *source, *expected;
    const uint8_t *data;
    size_t length;
    uint8_t password[4];
    volatile uint16_t *verified, *total;
    flipper_magic_classic_action_t action;
    unsigned block;
    bool key_b;
    uint8_t key[6], bytes[16];
} Session;
static bool same(const board_nfc_tag_t *a, const Iso14443_3aData *b)
{
    return a && a->uid_len == b->uid_len && !memcmp(a->uid, b->uid, b->uid_len);
}
static void tag_from(board_nfc_tag_t *tag, const Iso14443_3aData *iso)
{
    memset(tag, 0, sizeof *tag);
    tag->kind = BOARD_NFC_A;
    tag->uid_len = iso->uid_len;
    memcpy(tag->uid, iso->uid, iso->uid_len);
    tag->atqa = iso->atqa[0] | ((uint16_t)iso->atqa[1] << 8);
    tag->sak = iso->sak;
    tag->type = (iso->sak & 8) ? BOARD_NFC_T_CLASSIC : BOARD_NFC_T_ULTRALIGHT;
    if (tag->type == BOARD_NFC_T_CLASSIC) {
        if (iso->sak == 9) {
            tag->blocks = 20;
        } else if (iso->sak == 0x18) {
            tag->blocks = 256;
        } else {
            tag->blocks = 64;
        }
        tag->block_size = 16;
    }
}
static bool exchange(
    void *context, const uint8_t *tx, size_t bits, bool standard, uint8_t *rx, size_t cap, size_t *got)
{
    Session *s = context;
    if (s->stop && *s->stop) {
        return false;
    }
    if (s->mode == CloneRaw && standard &&
        ((s->iso && bits >= 48 && tx[0] == 0xcf && (tx[5] == 0xcd || tx[5] == 0xf0)) ||
            (!s->iso && bits == 128))) {
        s->attempted = true;
    }
    bit_buffer_reset(s->tx);
    bit_buffer_reset(s->rx);
    if (bits > 240 * 8) {
        return false;
    }
    bit_buffer_copy_bytes(s->tx, tx, (bits + 7) / 8);
    bit_buffer_set_size(s->tx, bits);
    if (s->iso) {
        if (!standard || bits % 8 ||
            iso14443_3a_poller_send_standard_frame(s->iso, s->tx, s->rx, 60000) != Iso14443_3aErrorNone) {
            return false;
        }
    } else {
        if (standard) {
            iso14443_crc_append(Iso14443CrcTypeA, s->tx);
        }
        if (nfc_poller_trx(s->nfc, s->tx, s->rx, 60000) != NfcErrorNone) {
            return false;
        }
        if (standard && bit_buffer_get_size(s->rx) != 4) {
            if (!iso14443_crc_check(Iso14443CrcTypeA, s->rx)) {
                return false;
            }
            iso14443_crc_trim(s->rx);
        }
    }
    *got = bit_buffer_get_size(s->rx);
    if (*got > cap * 8) {
        return false;
    }
    memcpy(rx, bit_buffer_get_data(s->rx), (*got + 7) / 8);
    return true;
}
static void finish(Session *s)
{
    furi_thread_flags_set(s->caller, 1);
}
static bool clone_raw(Session *s)
{
    flipper_magic_io_t io = {
        .context = s, .exchange = exchange, .stop = s->stop, .verified = s->verified, .total = s->total};
    return flipper_magic_clone_raw(&io, s->prepared, s->password, s->source, s->data, s->length);
}
static NfcCommand raw_callback(NfcEvent event, void *context)
{
    Session *s = context;
    if (event.type != NfcEventTypePollerReady) {
        return NfcCommandContinue;
    }
    flipper_magic_io_t io = {.context = s, .exchange = exchange, .stop = s->stop};
    if (s->mode == CloneRaw) {
        s->ok = clone_raw(s);
    } else {
        s->ok = flipper_magic_gen1_open(&io, s->mode == Probe1B, &s->target->tag);
        if (s->ok && s->expected) {
            s->ok = s->target->tag.uid_len == s->expected->uid_len &&
                    !memcmp(s->target->tag.uid, s->expected->uid, s->expected->uid_len);
        }
        if (s->ok) {
            s->observed = true;
            s->target->kind = s->mode == Probe1B ? BOARD_NFC_MAGIC_GEN1B : BOARD_NFC_MAGIC_GEN1A;
        }
    }
    finish(s);
    return NfcCommandStop;
}
static bool identify_gen4(Session *s)
{
    /* Revision is enough for discovery; configuration is only requested
     * when preparing a destination for cloning. */
    const uint8_t command[] = {0xcf, 0, 0, 0, 0, 0xcc};
    uint8_t reply[5];
    size_t bits;
    bool ok = exchange(s, command, sizeof command * 8, true, reply, sizeof reply, &bits) && bits == 40;
    if (ok) {
        s->target->kind = BOARD_NFC_MAGIC_GEN4;
    }
    return ok;
}
static bool probe_gen2(Session *s, const Iso14443_3aData *iso)
{
    if (!(iso->sak & 8) || (iso->uid_len != 4 && iso->uid_len != 7)) {
        return s->ok;
    }
    tag_from(&s->target->tag, iso);
    s->target->kind = BOARD_NFC_MAGIC_POSSIBLE_GEN2;
    const uint8_t rats[] = {0xe0, 0x80};
    bit_buffer_copy_bytes(s->tx, rats, 2);
    Iso14443_3aError error = iso14443_3a_poller_send_standard_frame(s->iso, s->tx, s->rx, 60000);
    size_t n = bit_buffer_get_size_bytes(s->rx);
    if (error == Iso14443_3aErrorWrongCrc && (n == 11 || n == 15)) {
        n -= 2;
    }
    if ((error == Iso14443_3aErrorNone || error == Iso14443_3aErrorWrongCrc) &&
        flipper_magic_gen2_ats(bit_buffer_get_data(s->rx), n)) {
        s->target->kind = BOARD_NFC_MAGIC_GEN2;
    }
    return true;
}
static bool classic_job(Session *s, const Iso14443_3aData *iso)
{
    s->classic = mf_classic_poller_alloc(s->iso);
    iso14443_3a_copy(s->classic->data->iso14443_3a_data, iso);
    MfClassicKey key;
    memcpy(key.data, s->key, 6);
    if (mf_classic_poller_auth(s->classic, s->block, &key, s->key_b ? MfClassicKeyTypeB : MfClassicKeyTypeA,
            NULL, false) != MfClassicErrorNone) {
        return false;
    }
    if (s->action == FLIPPER_MAGIC_AUTH) {
        return true;
    }
    if (s->action == FLIPPER_MAGIC_WRITE) {
        s->attempted = true;
    }
    MfClassicBlock block;
    memcpy(block.data, s->bytes, 16);
    MfClassicError error = s->action == FLIPPER_MAGIC_WRITE
                               ? mf_classic_poller_write_block(s->classic, s->block, &block)
                               : mf_classic_poller_read_block(s->classic, s->block, &block);
    if (error != MfClassicErrorNone) {
        return false;
    }
    memcpy(s->bytes, block.data, 16);
    return true;
}
static void run_mode(Session *s, const Iso14443_3aData *iso)
{
    switch (s->mode) {
    case Identify4:
        s->ok = identify_gen4(s);
        break;
    case Probe4: {
        tag_from(&s->target->tag, iso);
        flipper_magic_io_t io = {.context = s, .exchange = exchange, .stop = s->stop};
        s->ok = flipper_magic_gen4_probe(&io, s->password, s->target);
        break;
    }
    case Probe2:
        s->ok = probe_gen2(s, iso);
        break;
    case CloneRaw:
        s->ok = clone_raw(s);
        break;
    case VerifyIdentity:
        s->ok = same(s->source, iso) && s->source->sak == iso->sak &&
                s->source->atqa == (uint16_t)(iso->atqa[0] | ((uint16_t)iso->atqa[1] << 8));
        break;
    case ClassicJob:
        s->ok = classic_job(s, iso);
        break;
    default:
        break;
    }
}
static NfcCommand iso_callback(NfcGenericEvent event, void *context)
{
    Session *s = context;
    Iso14443_3aPollerEvent *e = event.event_data;
    if (s->stop && *s->stop) {
        finish(s);
        return NfcCommandStop;
    }
    if (e->type != Iso14443_3aPollerEventTypeReady) {
        return NfcCommandContinue;
    }
    s->iso = event.instance;
    const Iso14443_3aData *iso = iso14443_3a_poller_get_data(s->iso);
    if (s->expected && !same(s->expected, iso)) {
        s->ok = false;
        finish(s);
        return NfcCommandStop;
    }
    s->observed = true;
    run_mode(s, iso);
    finish(s);
    return NfcCommandStop;
}
static bool run(Session *s, bool raw, unsigned maximum)
{
    s->ok = false;
    s->iso = NULL;
    s->classic = NULL;
    s->caller = furi_thread_get_current_id();
    furi_thread_flags_clear(1);
    NfcPoller *poller = NULL;
    if (raw) {
        nfc_config(s->nfc, NfcModePoller, NfcTechIso14443a);
        nfc_set_guard_time_us(s->nfc, ISO14443_3A_GUARD_TIME_US);
        nfc_set_fdt_poll_fc(s->nfc, ISO14443_3A_FDT_POLL_FC);
        nfc_set_fdt_poll_poll_us(s->nfc, ISO14443_3A_POLL_POLL_MIN_US);
        nfc_start(s->nfc, raw_callback, s);
    } else {
        poller = nfc_poller_alloc(s->nfc, NfcProtocolIso14443_3a);
        nfc_poller_start(poller, iso_callback, s);
    }
    bool done = false;
    for (unsigned waited = 0; waited < maximum; waited += 100) {
        if (furi_thread_flags_wait(1, FuriFlagWaitAny, 100) == 1) {
            done = true;
            break;
        }
        if (s->stop && *s->stop) {
            break;
        }
    }
    if (raw) {
        nfc_stop(s->nfc);
    } else {
        nfc_poller_stop(poller);
    }
    if (s->classic) {
        mf_classic_poller_free(s->classic);
    }
    if (poller) {
        nfc_poller_free(poller);
    }
    return done && s->ok && !(s->stop && *s->stop);
}
static bool init(Session *s, const volatile bool *stop)
{
    memset(s, 0, sizeof *s);
    s->stop = stop;
    if (furi_hal_nfc_init() != FuriHalNfcErrorNone) {
        flipper_nfc_hal_deinit();
        return false;
    }
    s->nfc = nfc_alloc();
    s->tx = bit_buffer_alloc(260);
    s->rx = bit_buffer_alloc(260);
    return true;
}
static void close_session(Session *s)
{
    bit_buffer_free(s->tx);
    bit_buffer_free(s->rx);
    nfc_free(s->nfc);
    flipper_nfc_hal_deinit();
}
bool flipper_magic_detect(
    const uint8_t password[4], const volatile bool *stop, board_nfc_magic_target_t *target)
{
    Session s;
    if (!target || !password || (stop && *stop) || !init(&s, stop)) {
        return false;
    }
    memset(target, 0, sizeof *target);
    s.target = target;
    memcpy(s.password, password, 4);
    bool ok = false;
    for (unsigned attempt = 0; attempt < 25 && !(stop && *stop); attempt++) {
        s.mode = Probe1A;
        if (run(&s, true, 500)) {
            ok = true;
            break;
        }
        s.mode = Probe1B;
        if (run(&s, true, 500)) {
            ok = true;
            break;
        }
        s.mode = Probe4;
        if (run(&s, false, 500)) {
            ok = true;
            break;
        }
        s.mode = Probe2;
        if (run(&s, false, 500)) {
            ok = true;
            break;
        }
    }
    close_session(&s);
    return ok;
}
bool flipper_magic_identify(
    const board_nfc_tag_t *expected, const volatile bool *stop, board_nfc_magic_kind_t *kind)
{
    if (!expected || !kind || expected->kind != BOARD_NFC_A ||
        (expected->type != BOARD_NFC_T_CLASSIC && expected->type != BOARD_NFC_T_ULTRALIGHT) ||
        (expected->uid_len != 4 && expected->uid_len != 7) || (stop && *stop)) {
        return false;
    }
    Session s;
    if (!init(&s, stop)) {
        return false;
    }
    board_nfc_magic_target_t target = {0};
    s.target = &target;
    s.expected = expected;
    bool classic = expected->type == BOARD_NFC_T_CLASSIC, found = false;
    *kind = classic ? BOARD_NFC_MAGIC_POSSIBLE_GEN2 : BOARD_NFC_MAGIC_NONE;
    if (classic && expected->uid_len == 4) {
        s.mode = Probe1A;
        found = run(&s, true, 500);
        if (!found && !(stop && *stop)) {
            s.mode = Probe1B;
            found = run(&s, true, 500);
        }
    }
    if (!found && !(stop && *stop)) {
        s.mode = Identify4;
        found = run(&s, false, 500);
    }
    if (!found && classic && !(stop && *stop)) {
        s.mode = Probe2;
        found = run(&s, false, 500);
    }
    if (found) {
        *kind = target.kind;
    }
    bool checked = s.observed && !(stop && *stop);
    close_session(&s);
    return checked;
}
static bool transaction(void *context, flipper_magic_classic_action_t action, unsigned block, bool key_b,
    const uint8_t key[6], uint8_t bytes[16], const board_nfc_tag_t *expected)
{
    Session *s = context;
    s->mode = ClassicJob;
    s->action = action;
    s->block = block;
    s->key_b = key_b;
    s->expected = expected;
    memcpy(s->key, key, 6);
    memcpy(s->bytes, bytes, 16);
    if (!run(s, false, 3000)) {
        return false;
    }
    memcpy(bytes, s->bytes, 16);
    return true;
}
bool flipper_magic_clone(const board_nfc_magic_target_t *target, const uint8_t password[4],
    const board_nfc_tag_t *source, const uint8_t *data, size_t length, const uint8_t *target_data,
    const volatile bool *stop, volatile uint16_t *verified, volatile uint16_t *total, bool *attempted)
{
    if (attempted) {
        *attempted = false;
    }
    if (!target || !password || (stop && *stop) || !flipper_magic_source_valid(source, data, length)) {
        return false;
    }
    Session s;
    if (!init(&s, stop)) {
        return false;
    }
    s.prepared = target;
    s.expected = &target->tag;
    s.source = source;
    s.data = data;
    s.length = length;
    s.verified = verified;
    s.total = total;
    memcpy(s.password, password, 4);
    bool ok = false;
    if (target->kind == BOARD_NFC_MAGIC_GEN2 || target->kind == BOARD_NFC_MAGIC_POSSIBLE_GEN2) {
        flipper_magic_classic_io_t io = {
            .context = &s, .transaction = transaction, .stop = stop, .verified = verified, .total = total};
        ok = flipper_magic_clone_gen2(&io, source, data, length, &target->tag, target_data);
    } else {
        s.mode = CloneRaw;
        ok = run(&s, target->kind != BOARD_NFC_MAGIC_GEN4, 300000);
    }
    if (ok) {
        s.mode = VerifyIdentity;
        s.expected = source;
        ok = run(&s, false, 3000);
    }
    if (attempted) {
        *attempted = s.attempted;
    }
    close_session(&s);
    return ok;
}
