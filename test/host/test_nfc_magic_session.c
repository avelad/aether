/* Exercise destination identity checks before the real session adapter enters
 * Crypto1 auth/write. The protocol engine's wire vectors live in test_nfc_magic. */
#include "../../components/flipper_nfc/flipper_nfc_magic.c"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
static Iso14443_3aData identity = {.uid_len = 4, .uid = {1, 2, 3, 4}, .atqa = {4, 0}, .sak = 8};
static unsigned authentications, writes, revision_queries;
static bool revision_reply, gen1_reply, ats_reply;
static bool fail_write, finished;
void furi_log_print_format(int level, const char *tag, const char *format, ...)
{
    (void)level;
    (void)tag;
    (void)format;
}
uint32_t furi_thread_flags_set(FuriThreadId id, uint32_t flags)
{
    (void)id;
    finished = true;
    return flags;
}
const Iso14443_3aData *iso14443_3a_poller_get_data(Iso14443_3aPoller *p)
{
    (void)p;
    return &identity;
}
MfClassicPoller *mf_classic_poller_alloc(Iso14443_3aPoller *p)
{
    (void)p;
    MfClassicPoller *m = calloc(1, sizeof *m);
    m->data = mf_classic_alloc();
    return m;
}
MfClassicError mf_classic_poller_auth(MfClassicPoller *p, uint8_t block, MfClassicKey *key,
    MfClassicKeyType type, MfClassicAuthContext *ctx, bool backdoor)
{
    (void)ctx;
    (void)backdoor;
    assert(block == 1 && type == MfClassicKeyTypeA && key->data[0] == 255);
    assert(
        p->data->iso14443_3a_data->uid_len == 4 && !memcmp(p->data->iso14443_3a_data->uid, identity.uid, 4));
    authentications++;
    return MfClassicErrorNone;
}
MfClassicError mf_classic_poller_write_block(MfClassicPoller *p, uint8_t block, MfClassicBlock *data)
{
    (void)p;
    assert(block == 1 && data->data[0] == 0xa5);
    writes++;
    return fail_write ? MfClassicErrorProtocol : MfClassicErrorNone;
}
MfClassicError mf_classic_poller_read_block(MfClassicPoller *p, uint8_t block, MfClassicBlock *data)
{
    (void)p;
    (void)block;
    memset(data->data, 0xa5, 16);
    return MfClassicErrorNone;
}
Iso14443_3aError iso14443_3a_poller_send_standard_frame(
    Iso14443_3aPoller *p, const BitBuffer *tx, BitBuffer *rx, uint32_t fwt)
{
    (void)p;
    (void)fwt;
    const uint8_t *bytes = bit_buffer_get_data(tx);
    size_t n = bit_buffer_get_size_bytes(tx);
    if (n == 6 && bytes[0] == 0xcf) {
        const uint8_t command[] = {0xcf, 0, 0, 0, 0, 0xcc};
        assert(!memcmp(bytes, command, 6));
        revision_queries++;
        if (revision_reply) {
            const uint8_t revision[] = {0, 0, 0, 6, 0xa0};
            bit_buffer_copy_bytes(rx, revision, 5);
            return Iso14443_3aErrorNone;
        }
    }
    if (n == 2 && bytes[0] == 0xe0 && ats_reply) {
        const uint8_t ats[] = {9, 0x78, 0, 0x91, 2, 0xda, 0xbc, 0x19, 0x10};
        bit_buffer_copy_bytes(rx, ats, sizeof ats);
        return Iso14443_3aErrorNone;
    }
    return Iso14443_3aErrorTimeout;
}
NfcError nfc_poller_trx(Nfc *n, const BitBuffer *tx, BitBuffer *rx, uint32_t fwt)
{
    (void)n;
    (void)fwt;
    if (!gen1_reply) {
        return NfcErrorTimeout;
    }
    const uint8_t *bytes = bit_buffer_get_data(tx);
    size_t bits = bit_buffer_get_size(tx);
    if ((bits == 7 && bytes[0] == 0x40) || (bits == 8 && bytes[0] == 0x43)) {
        const uint8_t ack = 10;
        bit_buffer_copy_bytes(rx, &ack, 1);
        bit_buffer_set_size(rx, 4);
        return NfcErrorNone;
    }
    assert(bits == 32 && bytes[0] == 0x30 && !bytes[1]);
    const uint8_t block[] = {1, 2, 3, 4, 4, 8, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    bit_buffer_copy_bytes(rx, block, sizeof block);
    iso14443_crc_append(Iso14443CrcTypeA, rx);
    return NfcErrorNone;
}
static void release(Session *s)
{
    if (s->classic) {
        mf_classic_free(s->classic->data);
        free(s->classic);
        s->classic = NULL;
    }
}
int main(void)
{
    board_nfc_tag_t expected = {.kind = BOARD_NFC_A,
        .type = BOARD_NFC_T_CLASSIC,
        .uid_len = 4,
        .uid = {1, 2, 3, 4},
        .atqa = 4,
        .sak = 8};
    volatile bool stop = false;
    Session s = {.mode = ClassicJob,
        .expected = &expected,
        .source = &expected,
        .stop = &stop,
        .action = FLIPPER_MAGIC_WRITE,
        .block = 1};
    memset(s.key, 255, 6);
    memset(s.bytes, 0xa5, 16);
    Iso14443_3aPollerEvent ready = {.type = Iso14443_3aPollerEventTypeReady};
    NfcGenericEvent event = {.event_data = &ready, .instance = (void *)1};
    identity.uid[3] ^= 1;
    assert(iso_callback(event, &s) == NfcCommandStop && finished && !s.ok && !s.attempted &&
           !authentications && !writes);
    identity.uid[3] ^= 1;
    finished = false;
    fail_write = true;
    assert(iso_callback(event, &s) == NfcCommandStop && finished && !s.ok && s.attempted &&
           authentications == 1 && writes == 1);
    release(&s);
    s.attempted = false;
    fail_write = false;
    finished = false;
    assert(iso_callback(event, &s) == NfcCommandStop && finished && s.ok && s.attempted && writes == 2);
    release(&s);
    s.mode = VerifyIdentity;
    s.expected = &expected;
    s.source = &expected;
    finished = false;
    assert(iso_callback(event, &s) == NfcCommandStop && finished && s.ok);
    identity.atqa[0] ^= 1;
    assert(iso_callback(event, &s) == NfcCommandStop && !s.ok);
    identity.atqa[0] ^= 1;
    stop = true;
    s.mode = ClassicJob;
    s.attempted = false;
    unsigned before = writes;
    assert(iso_callback(event, &s) == NfcCommandStop && !s.attempted && writes == before);
    stop = false;
    board_nfc_magic_target_t target = {0};
    Session probe = {.mode = Identify4,
        .expected = &expected,
        .stop = &stop,
        .target = &target,
        .tx = bit_buffer_alloc(64),
        .rx = bit_buffer_alloc(64)};
    revision_reply = true;
    assert(iso_callback(event, &probe) == NfcCommandStop && probe.ok && probe.observed &&
           target.kind == BOARD_NFC_MAGIC_GEN4 && revision_queries == 1 && writes == before);
    identity.uid[3] ^= 1;
    probe.ok = probe.observed = false;
    assert(iso_callback(event, &probe) == NfcCommandStop && !probe.ok && !probe.observed &&
           revision_queries == 1);
    identity.uid[3] ^= 1;
    probe.mode = Probe2;
    probe.ok = probe.observed = false;
    revision_reply = false;
    assert(iso_callback(event, &probe) == NfcCommandStop && probe.ok && probe.observed &&
           target.kind == BOARD_NFC_MAGIC_POSSIBLE_GEN2 && writes == before);
    ats_reply = true;
    probe.ok = probe.observed = false;
    assert(iso_callback(event, &probe) == NfcCommandStop && probe.ok && probe.observed &&
           target.kind == BOARD_NFC_MAGIC_GEN2 && writes == before);
    probe.mode = Probe1A;
    probe.iso = NULL;
    gen1_reply = true;
    probe.ok = probe.observed = false;
    NfcEvent raw = {.type = NfcEventTypePollerReady};
    assert(raw_callback(raw, &probe) == NfcCommandStop && probe.ok && probe.observed &&
           target.kind == BOARD_NFC_MAGIC_GEN1A);
    expected.uid[3] ^= 1;
    probe.ok = probe.observed = false;
    assert(raw_callback(raw, &probe) == NfcCommandStop && !probe.ok && !probe.observed && writes == before);
    expected.uid[3] ^= 1;
    bit_buffer_free(probe.tx);
    bit_buffer_free(probe.rx);
    puts(
        "Magic sessions: swapped destination rejected before auth/write, first attempted write tracked, "
        "fresh identity verified and cancellation respected");
}
