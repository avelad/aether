/* Independent NXP command examples and ISO15693 coding vectors. The listener
 * under test is the verbatim upstream implementation used by the firmware. */
#include "nfc_file.h"
#include "flipper_nfc_file.h"
#include "flipper_nfc_v.h"
#include "flipper_nfc_v_signal.h"
#include "../../components/flipper_nfc/flipper_nfc_v_i.h"
#include <nfc/protocols/iso15693_3/iso15693_3_listener_i.h>
#include <nfc/protocols/iso15693_3/iso15693_3_listener_defs.h>
#include <nfc/protocols/slix/slix_listener_defs.h>
#include <nfc/helpers/iso13239_crc.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
static uint8_t reply[256];
static size_t reply_size;
static unsigned sent;
void furi_log_print_format(int level, const char *tag, const char *fmt, ...)
{
    (void)level;
    (void)tag;
    (void)fmt;
}
uint32_t furi_hal_random_get(void)
{
    return 0x1234;
}
void nfc_config(Nfc *n, NfcMode mode, NfcTech tech)
{
    (void)n;
    assert(mode == NfcModeListener && tech == NfcTechIso15693);
}
void nfc_set_fdt_listen_fc(Nfc *n, uint32_t fc)
{
    (void)n;
    (void)fc;
}
NfcError nfc_listener_tx(Nfc *n, const BitBuffer *b)
{
    (void)n;
    reply_size = bit_buffer_get_size_bytes(b);
    assert(reply_size <= sizeof reply);
    memcpy(reply, bit_buffer_get_data(b), reply_size);
    sent++;
    return NfcErrorNone;
}
NfcError nfc_iso15693_listener_tx_sof(Nfc *n)
{
    (void)n;
    return NfcErrorNone;
}
static void frame(void *listener, const uint8_t *data, size_t size)
{
    BitBuffer *rx = bit_buffer_alloc(256);
    bit_buffer_copy_bytes(rx, data, size);
    iso13239_crc_append(Iso13239CrcTypeDefault, rx);
    NfcEvent e = {.type = NfcEventTypeRxEnd, .data = {.buffer = rx}};
    NfcGenericEvent event = {.protocol = NfcProtocolInvalid, .event_data = &e};
    reply_size = 0;
    nfc_listener_iso15693_3.run(event, listener);
    bit_buffer_free(rx);
}
static void pulse(flipper_nfc_v_decoder_t *d, unsigned cell)
{
    uint64_t now = 1000 + ((uint64_t)cell * 12800 + 678) / 1356;
    flipper_nfc_v_decoder_edge(d, true, now);
    flipper_nfc_v_decoder_edge(d, false, now + 9);
}
static void coding(void)
{
    /* Reader SOF=21/81, then 02/08/20/80 for pairs 00/01/10/11.
     * ISO15693 inventory 26 01 00 + CRC F6 0A is a fixed wire example. */
    const uint8_t inventory[] = {0x26, 0x01, 0x00, 0xf6, 0x0a};
    BitBuffer *crc = bit_buffer_alloc(8);
    bit_buffer_copy_bytes(crc, inventory, sizeof inventory);
    assert(iso13239_crc_check(Iso13239CrcTypeDefault, crc));
    bit_buffer_free(crc);
    for (unsigned slow = 0; slow < 2; slow++) {
        flipper_nfc_v_decoder_t d;
        flipper_nfc_v_decoder_reset(&d);
        pulse(&d, 0);
        pulse(&d, slow ? 7 : 5);
        unsigned at = 8;
        for (unsigned i = 0; i < sizeof inventory; i++) {
            if (slow) {
                pulse(&d, at + inventory[i] * 2 + 1);
                at += 512;
            } else {
                for (unsigned part = 0; part < 4; part++) {
                    pulse(&d, at + ((inventory[i] >> (part * 2)) & 3) * 2 + 1);
                    at += 8;
                }
            }
        }
        pulse(&d, at + 2);
        assert(d.ready && d.length == sizeof inventory && !memcmp(d.data, inventory, sizeof inventory));
    }
    flipper_nfc_v_decoder_t d;
    flipper_nfc_v_decoder_reset(&d);
    pulse(&d, 0);
    assert(flipper_nfc_v_decoder_idle(&d, 1100) && !d.length); /* single EOF */
    flipper_nfc_v_decoder_reset(&d);
    pulse(&d, 0);
    pulse(&d, 3);
    assert(!d.ready && !d.state);
    uint32_t symbols[NFC_V_TX_SYMBOLS];
    const uint8_t data[] = {1};
    for (unsigned slow = 0; slow < 2; slow++) {
        size_t n = flipper_nfc_v_encode(data, 1, slow, false, symbols, NFC_V_TX_SYMBOLS);
        assert(n);
        unsigned k = slow ? 4 : 1;
        uint64_t ticks = 0;
        /* SOF/EOF each 5 half-bits, eight data bits each 2 half-bits. */
        for (unsigned i = 0; i < n * 2; i++) {
            uint16_t p = (symbols[i / 2] >> ((i % 2) * 16)) & 0xffff;
            ticks += p & 0x7fff;
        }
        uint64_t expected = ((uint64_t)26 * 256 * k * 2000 + 169) / 339;
        assert(ticks == expected || ticks == expected + 1);
        assert((symbols[0] & (1u << 15)) && (symbols[1] & (1u << 15))); /* initial subcarrier */
    }
    assert(!flipper_nfc_v_encode(data, 1, false, false, symbols, 1));
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    coding();
    const uint8_t random[] = {0x34, 0x12}, expected[] = {0x25, 0x30, 0x07, 0x56};
    uint8_t wire[4];
    flipper_nfc_v_password(0x11223344, random, wire);
    assert(!memcmp(wire, expected, 4));
    const char *names[] = {"slix", "slix-s", "slix-l", "slix2"};
    const unsigned blocks[] = {28, 40, 8, 80};
    for (unsigned i = 0; i < 4; i++) {
        char path[512];
        snprintf(path, sizeof path, "%s/test/host/fixtures/%s.nfc", argv[1], names[i]);
        board_nfc_tag_t tag;
        uint8_t raw[8192];
        size_t length = 0;
        assert(nfc_file_load(path, &tag, raw, sizeof raw, &length));
        assert(tag.slix_identified && tag.slix_type == i);
        assert(tag.blocks == blocks[i] && tag.block_size == 4 && length == blocks[i] * 4 && raw[7] == 7);
        assert(tag.v_security_count == blocks[i] && nfc_card_memory_emulatable(&tag, length));
        if (i == 3) {
            assert(tag.slix_signature && tag.slix_system_info && tag.signature[31] == 31);
            assert(tag.slix_passwords[0] == 0x11223344);
        }
        uint8_t *text;
        size_t size;
        assert(flipper_nfc_file_encode(&tag, raw, length, &text, &size));
        board_nfc_tag_t loaded;
        uint8_t bytes[8192];
        size_t count;
        assert(flipper_nfc_file_decode(text, size, &loaded, bytes, sizeof bytes, &count));
        assert(count == length && !memcmp(raw, bytes, count));
        free(text);
        /* Partial captures preserve geometry, keys, metadata and security,
         * but never enable memory emulation or manufacture a zero-filled tail. */
        assert(flipper_nfc_file_encode(&tag, raw, 8, &text, &size));
        assert(flipper_nfc_file_decode(text, size, &loaded, bytes, sizeof bytes, &count));
        assert(count == 8 && loaded.blocks == blocks[i] && loaded.v_security_count == blocks[i] &&
               !nfc_card_memory_emulatable(&loaded, count));
        free(text);
        assert(flipper_nfc_file_encode(&tag, NULL, 0, &text, &size));
        assert(flipper_nfc_file_decode(text, size, &loaded, bytes, sizeof bytes, &count));
        assert(!count && loaded.blocks == blocks[i]);
        free(text);
        SlixData *model = slix_alloc();
        flipper_nfc_v_to_iso(model->iso15693_3_data, &tag, raw, length);
        flipper_nfc_v_to_slix(model, &tag);
        void *base = nfc_listener_iso15693_3.alloc((Nfc *)1, model->iso15693_3_data);
        void *child = nfc_listener_slix.alloc(base, model);
        nfc_listener_iso15693_3.set_callback(base, nfc_listener_slix.run, child);
        const uint8_t inventory[] = {0x26, 1, 0};
        frame(base, inventory, sizeof inventory);
        assert(reply_size == 12 && reply[0] == 0 && reply[2] == tag.uid[7] && reply[9] == 0xe0);
        const uint8_t read[] = {0x02, 0x20, 1};
        frame(base, read, sizeof read);
        assert(reply_size == 7 && reply[1] == 4 && reply[4] == 7);
        const uint8_t random_command[] = {2, 0xb2, 4};
        frame(base, random_command, sizeof random_command);
        assert(reply_size == 5 && reply[1] == 0x34 && reply[2] == 0x12);
        if (i == 3) {
            const uint8_t sys[] = {2, 0xab, 4};
            frame(base, sys, sizeof sys);
            assert(reply_size == 10 && reply[1] == 32);
            const uint8_t sig[] = {2, 0xbd, 4};
            frame(base, sig, sizeof sig);
            assert(reply_size == 35 && reply[32] == 31);
            const uint8_t auth[] = {2, 0xb3, 4, 1, 0x25, 0x30, 0x07, 0x56};
            frame(base, auth, sizeof auth);
            assert(reply_size == 3 && reply[0] == 0);
            const uint8_t locked_read[] = {0x42, 0x20, 1};
            model->iso15693_3_data->system_info.block_count = 80;
            *(uint8_t *)simple_array_get(model->iso15693_3_data->block_security, 1) = 1;
            frame(base, locked_read, sizeof locked_read);
            assert(reply_size == 8 && reply[1] == 1 && reply[2] == 4);
        }
        nfc_listener_slix.free(child);
        nfc_listener_iso15693_3.free(base);
        slix_free(model);
    }
    puts(
        "NFC-V: NXP password transcript, reader coding, RMT envelopes, four native families, partial files "
        "and upstream listeners passed");
}
