/* Crypto1 transcript generated with nfc-tools/mfoc crypto1.c (independent
 * implementation), default key FFFFFFFFFFFF, CUID 11223344, Nt 01020304,
 * reader nonce AABBCCDD. Source/hash and the full framing checks are documented
 * in fixtures/nfc-classic-vectors.md. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <nfc/protocols/mf_classic/mf_classic_listener_i.h>
#include "flipper_mfc_seed.h"
#include <nfc/protocols/mf_classic/mf_classic_listener_defs.h>

static uint8_t captured[64], parity_bits[8];
static size_t captured_bits;
void furi_crash_impl(const char *message)
{
    fprintf(stderr, "%s\n", message);
    abort();
}
void furi_log_print_format(int level, const char *tag, const char *format, ...)
{
    (void)level;
    (void)tag;
    (void)format;
}
void *flipper_core_alloc(size_t size)
{
    return calloc(1, size);
}
void furi_hal_random_fill_buf(uint8_t *buffer, uint32_t len)
{
    const uint8_t nonce[] = {1, 2, 3, 4};
    assert(len == 4);
    memcpy(buffer, nonce, 4);
}
static Iso14443_3aError capture(const BitBuffer *buffer)
{
    captured_bits = bit_buffer_get_size(buffer);
    memcpy(captured, bit_buffer_get_data(buffer), (captured_bits + 7) / 8);
    memcpy(parity_bits, bit_buffer_get_parity(buffer), (captured_bits + 63) / 64);
    return Iso14443_3aErrorNone;
}
Iso14443_3aError iso14443_3a_listener_tx(Iso14443_3aListener *listener, const BitBuffer *buffer)
{
    (void)listener;
    return capture(buffer);
}
Iso14443_3aError iso14443_3a_listener_tx_with_custom_parity(
    Iso14443_3aListener *listener, const BitBuffer *buffer)
{
    (void)listener;
    return capture(buffer);
}
static void hex(const char *text, uint8_t *bytes)
{
    for (size_t i = 0; i < strlen(text) / 2; i++) {
        unsigned n;
        assert(sscanf(text + i * 2, "%2x", &n) == 1);
        bytes[i] = (uint8_t)n;
    }
}
static void expect(const char *data, const char *parity, size_t bits)
{
    uint8_t bytes[64] = {0}, p[8] = {0};
    hex(data, bytes);
    if (parity) {
        hex(parity, p);
    }
    assert(captured_bits == bits);
    if (bits < 8) {
        assert((captured[0] & 15) == bytes[0]);
    } else {
        assert(!memcmp(captured, bytes, bits / 8));
        if (parity) {
            assert(!memcmp(parity_bits, p, (bits + 63) / 64));
        }
    }
}
static NfcCommand receive(MfClassicListener *listener, BitBuffer *buffer, const char *data)
{
    uint8_t bytes[64] = {0};
    hex(data, bytes);
    bit_buffer_copy_bytes(buffer, bytes, strlen(data) / 2);
    Iso14443_3aListenerEventData info = {.buffer = buffer};
    Iso14443_3aListenerEvent event = {.type = Iso14443_3aListenerEventTypeReceivedData, .data = &info};
    NfcGenericEvent generic = {.protocol = NfcProtocolIso14443_3a, .event_data = &event};
    return mf_classic_listener.run(generic, listener);
}
int main(void)
{
    const MfClassicType types[] = {MfClassicTypeMini, MfClassicType1k, MfClassicType4k};
    for (unsigned t = 0; t < 3; t++) {
        MfClassicData *data = mf_classic_alloc();
        assert(data->key_a_mask == 0 && data->key_b_mask == 0);
        for (unsigned i = 0; i < 8; i++) {
            assert(data->block_read_mask[i] == 0);
        }
        MfClassicData *seed = mf_classic_alloc();
        Iso14443_3aData *seed_iso = seed->iso14443_3a_data;
        memset(seed, 0xa5, sizeof *seed);
        seed->iso14443_3a_data = seed_iso;
        Iso14443_3aData *iso = data->iso14443_3a_data;
        memset(data, 0, sizeof *data);
        data->iso14443_3a_data = iso;
        memset(iso, 0, sizeof *iso);
        data->type = types[t];
        iso->uid_len = 4;
        hex("11223344", iso->uid);
        flipper_mfc_seed(seed, data);
        assert(seed->type == types[t] && seed->iso14443_3a_data == seed_iso);
        assert(iso14443_3a_get_cuid(seed_iso) == 0x11223344);
        assert(seed->key_a_mask == 0 && seed->key_b_mask == 0);
        for (unsigned i = 0; i < 8; i++) {
            assert(seed->block_read_mask[i] == 0);
        }
        mf_classic_free(seed);
        unsigned block = t == 2 ? 254 : 1, trailer = t == 2 ? 255 : 3;
        for (unsigned i = 0; i < 16; i++) {
            data->block[block].data[i] = i;
        }
        hex("ffffffffffffff078069ffffffffffff", data->block[trailer].data);
        Iso14443_3aListener base = {0};
        MfClassicListener *listener = mf_classic_listener.alloc(&base, data);
        BitBuffer *buffer = bit_buffer_alloc(64);
        assert(receive(listener, buffer, t == 2 ? "60fe" : "6001") == NfcCommandContinue);
        expect("01020304", NULL, 32); /* clear challenge: parity from hardware */
        assert(receive(listener, buffer, "2d8bed059b142eb2") == NfcCommandContinue);
        expect("9a4261fc", "06", 32);
        assert(receive(listener, buffer, t == 2 ? "fc6e01fd" : "fc9179f2") == NfcCommandContinue);
        expect("a4a8fa1088aabae62de538e8fd0effcb3626", "bc2a02", 144);
        assert(receive(listener, buffer, t == 2 ? "b8738ddb" : "b88cf5d4") == NfcCommandContinue);
        expect("0b", "", 4);
        assert(receive(listener, buffer, "0a60f742b341da83e2e397aa23199c0aee08") == NfcCommandContinue);
        expect("0f", "", 4);
        for (unsigned i = 0; i < 16; i++) {
            assert(data->block[block].data[i] == 0xf0 + i);
        }
        bit_buffer_free(buffer);
        mf_classic_listener.free(listener);
        mf_classic_free(data);
    }
    puts(
        "Classic Mini/1K/4K listener: independent authentication, encrypted read/write and parity vectors "
        "passed");
}
