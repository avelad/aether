/* NXP memory maps and an OpenSSL 3DES known-answer transcript; see fixtures.
 * Exercise the native RF poller/listener and the real bounded adapter. */
#include "../../components/flipper_nfc/flipper_nfc_ultralight.c"
#include "nfc_file.h"
#include <nfc/protocols/mf_ultralight/mf_ultralight_listener_i.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight_listener_defs.h>
#include <assert.h>
#include <stdio.h>
#include <stdarg.h>
/* Embed the verbatim asset just as the firmware linker does. Assembly keeps
 * start/end contiguous, without compiler/ASan padding between C globals. */
#ifdef __APPLE__
#define DICT_SECTION ".section __TEXT,__const\n"
#else
#define DICT_SECTION ".section .rodata\n"
#endif
__asm__(DICT_SECTION
    ".globl _binary_mf_ultralight_c_dict_nfc_start\n"
    "_binary_mf_ultralight_c_dict_nfc_start:\n"
    ".incbin \"libraries/flipper-nfc/assets/mf_ultralight_c_dict.nfc\"\n"
    ".globl _binary_mf_ultralight_c_dict_nfc_end\n"
    "_binary_mf_ultralight_c_dict_nfc_end:\n");
const uint8_t test_mfc_start[] asm("_binary_mf_classic_dict_nfc_start") = {0};
const uint8_t test_mfc_end[] asm("_binary_mf_classic_dict_nfc_end") = {0};
static const uint16_t page_count[] = {16, 42, 48, 20, 41, 45, 135, 231, 231, 485, 236, 492};
static const uint16_t user_end[] = {16, 40, 40, 16, 36, 40, 130, 226, 226, 480, 226, 226};
static const uint8_t versions[12][8] = {{0}, {0}, {0}, {0, 4, 3, 1, 1, 0, 0x0b, 3},
    {0, 4, 3, 2, 1, 0, 0x0e, 3}, {0, 4, 4, 2, 1, 0, 15, 3}, {0, 4, 4, 2, 1, 0, 17, 3},
    {0, 4, 4, 2, 1, 0, 19, 3}, {0, 4, 4, 5, 2, 1, 19, 3}, {0, 4, 4, 5, 2, 1, 21, 3},
    {0, 4, 4, 5, 2, 2, 19, 3}, {0, 4, 4, 5, 2, 2, 21, 3}};
static unsigned model, sector, writes, auth_calls, fail_page;
static bool select_pending, done, sector_nack;
static bool protected_c, card_authenticated, reject_auth, swap_card;
static volatile bool *cancel_auth;
static uint8_t memory[510][4], captured[128];
static size_t captured_bits;
static Iso14443_3aData identity = {
    .uid_len = 7, .uid = {4, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66}, .atqa = {0x44, 0}};
void furi_log_print_format(int level, const char *tag, const char *format, ...)
{
    (void)level;
    (void)tag;
    (void)format;
}
uint32_t furi_thread_flags_set(FuriThreadId id, uint32_t flags)
{
    (void)id;
    done = true;
    return flags;
}
void furi_hal_random_fill_buf(uint8_t *buf, uint32_t size)
{
    for (unsigned i = 0; i < size; i++) {
        buf[i] = (uint8_t)i;
    }
}
Iso14443_3aError iso14443_3a_poller_halt(Iso14443_3aPoller *p)
{
    (void)p;
    sector = 0;
    card_authenticated = false;
    return Iso14443_3aErrorNone;
}
const Iso14443_3aData *iso14443_3a_poller_get_data(Iso14443_3aPoller *p)
{
    (void)p;
    return &identity;
}
static unsigned address(unsigned s, unsigned p)
{
    if (model == 8) {
        if (s == 0 && p >= 0xe8 && p <= 0xe9) {
            return 227 + p - 0xe8;
        }
        if (s == 3 && p >= 0xf8 && p <= 0xf9) {
            return 229 + p - 0xf8;
        }
    }
    if (model == 9) {
        if (s == 1) {
            if (p >= 0xe8 && p <= 0xe9) {
                return 481 + p - 0xe8;
            }
            return 256 + p;
        }
        if (s == 3 && p >= 0xf8 && p <= 0xf9) {
            return 483 + p - 0xf8;
        }
    }
    if (model >= 10) {
        if (s == 0 && p >= 0xec && p <= 0xed) {
            return 234 + p - 0xec;
        }
        if (s == 3 && p >= 0xf8 && p <= 0xf9) {
            return 234 + p - 0xf8;
        }
        if (s == 1 && model == 11) {
            return 236 + p;
        }
    }
    return p;
}
static void reply(BitBuffer *rx, const uint8_t *bytes, size_t n)
{
    bit_buffer_copy_bytes(rx, bytes, n);
}
Iso14443_3aError iso14443_3a_poller_send_standard_frame(
    Iso14443_3aPoller *p, const BitBuffer *tx, BitBuffer *rx, uint32_t timeout)
{
    (void)p;
    (void)timeout;
    const uint8_t *b = bit_buffer_get_data(tx);
    size_t n = bit_buffer_get_size_bytes(tx);
    uint8_t out[32] = {0};
    bit_buffer_reset(rx);
    if (select_pending) {
        assert(n == 4);
        sector = b[0];
        select_pending = false;
        return Iso14443_3aErrorTimeout;
    }
    if (b[0] == 0xc2) {
        assert(n == 2 && b[1] == 255);
        select_pending = !sector_nack;
        out[0] = sector_nack ? 0 : 10;
        reply(rx, out, 1);
        bit_buffer_set_size(rx, 4);
        return Iso14443_3aErrorWrongCrc;
    }
    if (b[0] == 0x60) {
        if (model < 3) {
            return Iso14443_3aErrorTimeout;
        }
        reply(rx, versions[model], 8);
        return Iso14443_3aErrorNone;
    }
    if (b[0] == 0x1a) {
        if (model != 2) {
            return Iso14443_3aErrorTimeout;
        }
        const uint8_t v[] = {0xaf, 0x97, 0x0b, 0xb3, 0xc1, 0xa7, 0xb1, 0x0a, 0xe6};
        reply(rx, v, 9);
        auth_calls++;
        if (cancel_auth && auth_calls > 1) {
            *cancel_auth = true;
        }
        return Iso14443_3aErrorNone;
    }
    if (b[0] == 0xaf) {
        const uint8_t expected[] = {0xaf, 0x82, 0xea, 0x82, 0xcb, 0xac, 0x23, 0xd6, 0xab, 0xf2, 0x49, 0x40,
            0xfa, 0xd5, 0xba, 0xec, 0xbc};
        assert(n == 17);
        if (reject_auth || memcmp(b, expected, 17)) {
            if (swap_card) {
                identity.uid[6] ^= 1;
            }
            out[0] = 0;
            reply(rx, out, 1);
            bit_buffer_set_size(rx, 4);
            return Iso14443_3aErrorWrongCrc;
        }
        const uint8_t v[] = {0, 0x41, 0x9c, 0x0b, 0xea, 0x9d, 0xee, 0x32, 0xf4};
        reply(rx, v, 9);
        card_authenticated = true;
        return Iso14443_3aErrorNone;
    }
    if (b[0] == 0x1b) {
        assert(n == 5);
        const uint8_t key[] = {1, 2, 3, 4};
        auth_calls++;
        if (memcmp(b + 1, key, 4)) {
            return Iso14443_3aErrorTimeout;
        }
        out[0] = 0xca;
        out[1] = 0xfe;
        reply(rx, out, 2);
        return Iso14443_3aErrorNone;
    }
    if (b[0] == 0x3c) {
        reply(rx, out, 32);
        return Iso14443_3aErrorNone;
    }
    if (b[0] == 0x39) {
        reply(rx, out, 3);
        return Iso14443_3aErrorNone;
    }
    if (b[0] == 0x3e) {
        out[0] = 0xbd;
        reply(rx, out, 1);
        return Iso14443_3aErrorNone;
    }
    if (b[0] == 0x30) {
        unsigned a = address(sector, b[1]);
        if (a >= page_count[model] || (model == 2 && a >= 44)) {
            return Iso14443_3aErrorTimeout;
        }
        if (model == 2 && protected_c && a >= 4 && !card_authenticated) {
            reply(rx, out, 1);
            bit_buffer_set_size(rx, 4);
            return Iso14443_3aErrorWrongCrc;
        }
        if (a == fail_page) {
            return Iso14443_3aErrorTimeout;
        }
        for (unsigned i = 0; i < 4; i++) {
            memcpy(out + i * 4, memory[(a + i) % page_count[model]], 4);
        }
        reply(rx, out, 16);
        return Iso14443_3aErrorNone;
    }
    assert(b[0] == 0xa2 && n == 6);
    unsigned a = address(sector, b[1]);
    assert((a >= 4 && a < user_end[model]) || (model == 11 && a >= 236 && a < 492));
    writes++;
    memcpy(memory[a], b + 2, 4);
    out[0] = 10;
    reply(rx, out, 1);
    bit_buffer_set_size(rx, 4);
    return Iso14443_3aErrorWrongCrc;
}
static Iso14443_3aError capture(const BitBuffer *buffer)
{
    captured_bits = bit_buffer_get_size(buffer);
    memcpy(captured, bit_buffer_get_data(buffer), (captured_bits + 7) / 8);
    return Iso14443_3aErrorNone;
}
Iso14443_3aError iso14443_3a_listener_tx(Iso14443_3aListener *p, const BitBuffer *b)
{
    (void)p;
    return capture(b);
}
Iso14443_3aError iso14443_3a_listener_send_standard_frame(Iso14443_3aListener *p, BitBuffer *b)
{
    (void)p;
    return capture(b);
}
static NfcCommand receive(
    MfUltralightListener *listener, BitBuffer *buffer, const uint8_t *bytes, size_t size)
{
    bit_buffer_copy_bytes(buffer, bytes, size);
    Iso14443_3aListenerEventData data = {.buffer = buffer};
    Iso14443_3aListenerEvent e = {.type = Iso14443_3aListenerEventTypeReceivedStandardFrame, .data = &data};
    NfcGenericEvent event = {.protocol = NfcProtocolIso14443_3a, .event_data = &e};
    return mf_ultralight_listener.run(event, listener);
}
static void listener_mapping(MfUltralightData *data)
{
    MfUltralightListener *p = mf_ultralight_listener.alloc((Iso14443_3aListener *)1, data);
    BitBuffer *b = bit_buffer_alloc(32);
    for (unsigned s = 0; s < 4; s++) {
        for (unsigned page = 0; page < 256; page++) {
            p->sector = s;
            if (model >= 8 && mf_ultralight_i2c_validate_pages(page, page, p)) {
                assert(mf_ultralight_i2c_provide_page_by_requested(page, p) == address(s, page));
            }
        }
    }
    p->sector = model == 11 ? 1 : 0;
    unsigned page = model == 11 ? 0xe5 : 4;
    uint8_t cmd[] = {0x30, page};
    receive(p, b, cmd, 2);
    assert(captured_bits == 128);
    unsigned a = address(p->sector, page);
    assert(!memcmp(captured, data->page[a].data, 4));
    if (model == 8 || model == 9) {
        p->sector = model == 8 ? 0 : 1;
        cmd[1] = 0xe8;
        receive(p, b, cmd, 2);
        assert(captured_bits == 128 && !memcmp(captured, data->page[model == 8 ? 227 : 481].data, 4));
        p->sector = 3;
        cmd[1] = 0xf8;
        receive(p, b, cmd, 2);
        assert(captured_bits == 128 && !memcmp(captured, data->page[model == 8 ? 229 : 483].data, 4));
    }
    bit_buffer_free(b);
    mf_ultralight_listener.free(p);
}
static void dictionary_vectors(const char *folder)
{
    char path[256];
    snprintf(path, sizeof path, "%s/ultralight-keys.nfc", folder);
    const char *contents =
        "# user keys, comments and "
        "CRLF\r\ninvalid\nFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFjunk\nFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF\r\n000102030"
        "405060708090a0b0c0d0e0f # known OpenSSL key\n";
    FILE *f = fopen(path, "w");
    assert(f);
    fputs(contents, f);
    fclose(f);
    KeysDict *d = keys_dict_alloc(path, KeysDictModeOpenExisting, 16);
    assert(d && keys_dict_get_total_keys(d) == 2);
    uint8_t key[16];
    assert(keys_dict_get_next_key(d, key, 16) && key[15] == 255);
    assert(keys_dict_get_next_key(d, key, 16) && key[0] == 0 && key[15] == 15);
    assert(!keys_dict_get_next_key(d, key, 16));
    keys_dict_free(d);
    for (unsigned scenario = 0; scenario < 7; scenario++) {
        model = scenario == 6 ? 5 : 2;
        protected_c = true;
        card_authenticated = false;
        reject_auth = scenario == 2;
        swap_card = scenario == 4;
        sector = auth_calls = 0;
        fail_page = scenario == 3 ? 10 : 999;
        done = false;
        volatile bool stop = false;
        cancel_auth = scenario == 5 ? &stop : NULL;
        board_nfc_tag_t expected = {.kind = BOARD_NFC_A, .type = BOARD_NFC_T_ULTRALIGHT, .uid_len = 7};
        memcpy(expected.uid, identity.uid, 7);
        MfUltralightPoller *p = mf_ultralight_poller_alloc((Iso14443_3aPoller *)1);
        uint8_t dump[1968];
        memset(dump, 0x55, sizeof dump);
        size_t size = 0;
        volatile unsigned percent = 0;
        volatile board_nfc_ultralight_progress_t progress = {0};
        Session s = {.expected = &expected,
            .stop = &stop,
            .percent = &percent,
            .tag = &expected,
            .dump = dump,
            .capacity = sizeof dump,
            .size = &size,
            .ul = p,
            .progress = &progress};
        assert(dictionary_open(&s, scenario == 0 ? path : NULL));
        assert(progress.keys_total == (scenario == 0 ? 50u : 48u));
        mf_ultralight_poller.set_callback(p, callback, &s);
        Iso14443_3aPollerEvent e = {.type = Iso14443_3aPollerEventTypeReady};
        NfcGenericEvent event = {.protocol = NfcProtocolIso14443_3a, .instance = (void *)1, .event_data = &e};
        unsigned resets = 0;
        for (unsigned step = 0; step < 2000 && !done; step++) {
            unsigned before = percent;
            if (parent_callback(event, &s) == NfcCommandReset) {
                resets++;
            }
            assert(percent >= before && percent <= 100);
        }
        assert(done && !writes);
        if (scenario <= 3) {
            assert(s.ok);
            if (scenario == 2) {
                /* Forty-eight failed keys, plus the native post-read metadata reset. */
                assert(progress.exhausted && !progress.key_found && progress.keys_tried == 48 && size == 16 &&
                       resets == 49);
            } else {
                assert(progress.key_found && !progress.exhausted &&
                       progress.keys_tried == (scenario == 0 ? 2u : 7u));
                assert(size == (scenario == 3 ? 40u : 192u));
                if (scenario != 3) {
                    const uint8_t known[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
                    assert(!memcmp(dump + 44 * 4, known, 16));
                }
            }
        } else {
            assert(!s.ok && !size && !progress.key_found && progress.keys_tried == (scenario == 6 ? 0u : 1u));
        }
        dictionary_close(&s);
        assert(!progress.searching);
        for (unsigned i = 0; i < 16; i++) {
            assert(!s.candidate[i]);
        }
        mf_ultralight_poller_free(p);
        identity.uid[6] = 0x66;
    }
    protected_c = reject_auth = swap_card = false;
    cancel_auth = NULL;
    fail_page = 999;
    f = fopen(path, "w");
    assert(f);
    for (unsigned i = 0; i < 513; i++) {
        fputs("000102030405060708090A0B0C0D0E0F\n", f);
    }
    fclose(f);
    Session too_many = {0};
    assert(!dictionary_open(&too_many, path));
    dictionary_close(&too_many);
    f = fopen(path, "w");
    assert(f);
    for (unsigned i = 0; i < 65537; i++) {
        fputc('#', f);
    }
    fclose(f);
    Session too_large = {0};
    assert(!dictionary_open(&too_large, path));
    dictionary_close(&too_large);
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    volatile bool stop = false;
    uint8_t key[16];
    for (unsigned i = 0; i < 16; i++) {
        key[i] = i;
    }
    uint8_t unverified[] = {0, 4, 3, 1, 1, 0, 0, 3}, unknown;
    assert(!nfc_ul_version_type(unverified, &unknown));
    MfUltralightPoller *unknown_poller = mf_ultralight_poller_alloc((Iso14443_3aPoller *)1);
    unknown_poller->state = MfUltralightPollerStateGetFeatureSet;
    unknown_poller->data->type = MfUltralightTypeUL11;
    Session unclassified = {.ul = unknown_poller, .stop = &stop};
    done = false;
    Iso14443_3aPollerEvent unknown_ready = {.type = Iso14443_3aPollerEventTypeReady};
    NfcGenericEvent unknown_event = {
        .protocol = NfcProtocolIso14443_3a, .instance = (void *)1, .event_data = &unknown_ready};
    assert(parent_callback(unknown_event, &unclassified) == NfcCommandStop && done && !unclassified.ok);
    mf_ultralight_poller_free(unknown_poller);
    for (model = 0; model < 12; model++) {
        assert(nfc_ul_pages(model) == page_count[model]);
        for (unsigned page = 0; page < 510; page++) {
            assert(nfc_ul_user_page(model, page) ==
                   ((page >= 4 && page < user_end[model]) || (model == 11 && page >= 236 && page < 492)));
        }
        if (model >= 3) {
            uint8_t t = 255;
            assert(nfc_ul_version_type(versions[model], &t) && t == model);
        }
        for (unsigned i = 0; i < 510; i++) {
            for (unsigned j = 0; j < 4; j++) {
                memory[i][j] = (uint8_t)(i + j);
            }
        }
        memset(memory[2], 0, 4); /* no static locks */
        MfUltralightPoller *p = mf_ultralight_poller_alloc((Iso14443_3aPoller *)1);
        size_t size = 0;
        uint8_t dump[2040];
        board_nfc_tag_t tag;
        volatile unsigned percent = 0;
        Session s = {.stop = &stop,
            .percent = &percent,
            .tag = &tag,
            .dump = dump,
            .capacity = sizeof dump,
            .size = &size,
            .ul = p};
        mf_ultralight_poller.set_callback(p, callback, &s);
        Iso14443_3aPollerEvent e = {.type = Iso14443_3aPollerEventTypeReady};
        NfcGenericEvent event = {.protocol = NfcProtocolIso14443_3a, .instance = (void *)1, .event_data = &e};
        done = false;
        sector = auth_calls = 0;
        fail_page = 999;
        for (unsigned step = 0; step < 1500 && !done; step++) {
            parent_callback(event, &s);
        }
        assert(done && s.ok && tag.ultralight_type == model && tag.blocks == page_count[model]);
        assert(!auth_calls || model == 2); /* C detection challenge only */
        bool secret = model == 2 || model == 3 || model == 4 || (model >= 5 && model <= 7) || model >= 10;
        assert((size == page_count[model] * 4u) == !secret);
        assert(nfc_card_memory_emulatable(&tag, size) == !secret);
        assert(nfc_card_writable(&tag, size) == (model != 11));
        mf_ultralight_poller_free(p);
        if (secret) {
            p = mf_ultralight_poller_alloc((Iso14443_3aPoller *)1);
            const uint8_t pwd[] = {1, 2, 3, 4};
            s = (Session){.stop = &stop,
                .tag = &tag,
                .dump = dump,
                .capacity = sizeof dump,
                .size = &size,
                .ul = p,
                .key = model == 2 ? key : pwd,
                .key_size = model == 2 ? 16 : 4};
            mf_ultralight_poller.set_callback(p, callback, &s);
            done = false;
            sector = 0;
            for (unsigned step = 0; step < 1500 && !done; step++) {
                parent_callback(event, &s);
            }
            assert(done && s.ok && size == page_count[model] * 4u);
            if (model == 2) {
                assert(!memcmp(dump + 44 * 4, key, 16));
            }
            mf_ultralight_poller_free(p);
            if (model != 2) {
                const uint8_t bad[] = {9, 9, 9, 9};
                p = mf_ultralight_poller_alloc((Iso14443_3aPoller *)1);
                s = (Session){.stop = &stop,
                    .tag = &tag,
                    .dump = dump,
                    .capacity = sizeof dump,
                    .size = &size,
                    .ul = p,
                    .key = bad,
                    .key_size = 4};
                mf_ultralight_poller.set_callback(p, callback, &s);
                done = false;
                sector = auth_calls = 0;
                for (unsigned step = 0; step < 1500 && !done; step++) {
                    parent_callback(event, &s);
                }
                assert(done && !s.ok && auth_calls == 1);
                mf_ultralight_poller_free(p);
            } else {
                p = mf_ultralight_poller_alloc((Iso14443_3aPoller *)1);
                fail_page = 10;
                s = (Session){.stop = &stop,
                    .tag = &tag,
                    .dump = dump,
                    .capacity = sizeof dump,
                    .size = &size,
                    .ul = p,
                    .key = key,
                    .key_size = 16};
                mf_ultralight_poller.set_callback(p, callback, &s);
                done = false;
                sector = 0;
                for (unsigned step = 0; step < 1500 && !done; step++) {
                    parent_callback(event, &s);
                }
                assert(done && s.ok && size == 40);
                mf_ultralight_poller_free(p);
                fail_page = 999;
            }
        }
        p = mf_ultralight_poller_alloc((Iso14443_3aPoller *)1);
        p->data->type = model;
        p->data->pages_total = page_count[model];
        p->data->pages_read = page_count[model];
        p->feature_set = mf_ultralight_get_feature_support_set(model);
        memcpy(&p->data->version, versions[model], 8);
        memcpy(p->data->page, memory, sizeof memory);
        /* Disable password protection for listener read vectors. */
        MfUltralightConfigPages *cfg = NULL;
        if (mf_ultralight_get_config_page(p->data, &cfg)) {
            memset(cfg, 0, sizeof *cfg);
            cfg->auth0 = 255;
        }
        listener_mapping(p->data);
        s = (Session){.ul = p, .stop = &stop, .key = key, .key_size = 16};
        if (model == 2) {
            auth_calls = 0;
            assert(authenticate(&s) && auth_calls == 1);
        }
        tag.ultralight_type = model;
        tag.ultralight_identified = true;
        tag.blocks = page_count[model];
        memcpy(tag.version, versions[model], 8);
        s = (Session){.ul = p,
            .stop = &stop,
            .source = &tag,
            .source_dump = (const uint8_t *)memory,
            .source_size = page_count[model] * 4u,
            .percent = &percent};
        writes = 0;
        sector = 0;
        assert(restore(&s) == BOARD_NFC_WR_DONE);
        assert(writes == user_end[model] - 4u + (model == 11 ? 256u : 0u));
        fail_page = model >= 8 ? 5 : 999; /* I2C pre-read failure after page 4 */
        if (model >= 8) {
            writes = 0;
            assert(restore(&s) == BOARD_NFC_WR_PARTIAL && writes == 1);
        }
        if (model >= 8) {
            sector = 0;
            sector_nack = true;
            writes = 0;
            MfUltralightPageReadCommandData data;
            assert(mf_ultralight_poller_read_page_from_sector(p, 1, 0, &data) == MfUltralightErrorProtocol &&
                   !select_pending && sector == 0);
            assert(restore(&s) == BOARD_NFC_WR_LOCKED && !writes);
            sector_nack = false;
        }
        fail_page = 999;
        writes = 0;
        tag.ultralight_type = (model + 1) % 12;
        assert(restore(&s) == BOARD_NFC_WR_MISMATCH && !writes);
        tag.ultralight_type = model;
        s.pinned = true;
        s.identity = identity;
        s.identity.uid[6] ^= 1;
        done = false;
        assert(parent_callback(event, &s) == NfcCommandStop && done && !writes);
        s.pinned = false;
        fail_page = 999;
        stop = true;
        writes = 0;
        assert(restore(&s) == BOARD_NFC_WR_ERROR && !writes);
        stop = false;
        mf_ultralight_poller_free(p);
    }
    writes = 0;
    dictionary_vectors(argv[1]);
    puts(
        "Ultralight: twelve native models, NXP memory maps, OpenSSL 3DES, official/user dictionaries, "
        "exhaustion, partial reads, UID pinning and cancellation passed");
}
