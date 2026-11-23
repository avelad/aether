#include "infrared_engine.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *flipper_core_alloc(size_t n)
{
    void *p = calloc(1, n);
    assert(p);
    return p;
}
void furi_crash_impl(const char *s)
{
    fprintf(stderr, "%s\n", s);
    abort();
}
static void write_text(const char *p, const char *s)
{
    FILE *f = fopen(p, "w");
    assert(f);
    assert(fputs(s, f) >= 0);
    assert(!fclose(f));
}
int main(void)
{
    /* LILYGO's complete NEC HAL: 9 ms / 4.5 ms leader; 560 us mark;
     * 560/1690 us spaces; address 00 FF and command 12 ED, LSB first. */
    uint32_t pulses[67] = {9000, 4500};
    const uint32_t wire = 0xed12ff00u;
    for (unsigned i = 0; i < 32; i++) {
        pulses[2 + i * 2] = 560;
        pulses[3 + i * 2] = (wire & (1u << i)) ? 1690 : 560;
    }
    pulses[66] = 560;
    InfraredMessage message;
    assert(ir_decode_timings(pulses, 67, &message));
    assert(message.protocol == InfraredProtocolNEC && message.address == 0 && message.command == 0x12 &&
           !message.repeat);
    uint32_t quantized[67];
    for (size_t i = 0; i < 67; i++) {
        quantized[i] = (pulses[i] + 4) / 8 * 8;
    }
    assert(ir_decode_timings(quantized, 67, &message));
    assert(message.protocol == InfraredProtocolNEC && message.command == 0x12);
    ir_signal_t signal = {.message = {.protocol = InfraredProtocolNEC, .address = 0, .command = 0x12}};
    uint32_t *encoded;
    size_t count;
    assert(ir_encode_signal(&signal, &encoded, &count));
    assert(count >= 67 && encoded[0] == 9000 && encoded[1] == 4500);
    /* Flipper uses 560 us as well. Compare every bit to the independent wire word. */
    for (size_t i = 2; i < 67; i++) {
        assert(encoded[i] == pulses[i]);
    }
    free(encoded);
    /* Independent literal ESP RMT words: split a 100 ms space into
     * 32767+32767+32767+1699 us without turning the carrier on. */
    const uint32_t long_gap[] = {9000, 4500, 560, 100000, 560};
    uint32_t packed[4];
    assert(ir_rmt_word_count(long_gap, 5) == 4 && ir_rmt_pack(long_gap, 5, packed, 4));
    const uint32_t expected_words[] = {0x1194a328, 0x7fff8230, 0x7fff7fff, 0x823006a3};
    assert(!memcmp(packed, expected_words, sizeof(packed)));
    assert(!ir_rmt_pack(long_gap, 5, packed, 3));

    const char *path = "/tmp/aether_infrared_vector.ir";
    write_text(path,
        "Filetype: IR signals file\nVersion: 1\n#\nname: NEC known answer\ntype: parsed\nprotocol: "
        "NEC\naddress: 00 00 00 00\ncommand: 12 00 00 00\n#\nname: Raw known answer\ntype: raw\nfrequency: "
        "38000\nduty_cycle: 0.330000\ndata: 9000 4500 560 1690 560\n");
    ir_reader_t *r = ir_reader_open(path);
    assert(r);
    ir_signal_t read = {0};
    assert(ir_reader_next(r, &read) == 1 && !read.raw && read.message.command == 0x12);
    assert(ir_reader_next(r, &read) == 1 && read.raw && read.count == 5 && read.timings[3] == 1690);
    assert(ir_reader_next(r, &read) == 0);
    ir_reader_close(r);
    ir_signal_clear(&read);
    /* A missing command must not be borrowed from the NEXT named record. */
    write_text(path,
        "Filetype: IR signals file\nVersion: 1\nname: broken\ntype: parsed\nprotocol: NEC\naddress: 00 00 00 "
        "00\nname: next\ntype: parsed\nprotocol: NEC\naddress: 01 00 00 00\ncommand: 12 00 00 00\n");
    r = ir_reader_open(path);
    assert(r);
    assert(ir_reader_next(r, &read) == -1);
    ir_reader_close(r);
    signal.message.address = 256;
    assert(!ir_signal_valid(&signal));
    signal.message.address = 0;
    write_text(path,
        "Filetype: IR signals file\nVersion: 1\nname: broken\ntype: raw\nfrequency: 38000\nduty_cycle: "
        "nan\ndata: 560 560\n");
    r = ir_reader_open(path);
    assert(r);
    assert(ir_reader_next(r, &read) == -1);
    ir_reader_close(r);
    remove(path);
    assert(ir_file_save(path, &signal, "Encendido"));
    FILE *f = fopen(path, "r");
    assert(f);
    char body[512] = {0};
    assert(fread(body, 1, sizeof(body) - 1, f) > 0);
    fclose(f);
    assert(strstr(body, "protocol: NEC\naddress: 00 00 00 00\ncommand: 12 00 00 00\n"));
    assert(!ir_file_save(path, &signal, "Overwrite"));
    remove(path);

    /* Counts are taken from the pinned upstream files, not from this parser. */
    const char *names[] = {"tv", "audio", "projector", "ac"};
    const size_t expected[] = {771, 727, 187, 289};
    for (int i = 0; i < 4; i++) {
        char asset[192];
        snprintf(asset, sizeof(asset), "libraries/flipper-infrared/assets/%s.ir", names[i]);
        r = ir_reader_open(asset);
        assert(r);
        size_t n = 0;
        int result;
        while ((result = ir_reader_next(r, &read)) == 1) {
            n++;
            assert(ir_encode_signal(&read, &encoded, &count));
            uint64_t duration = 0;
            for (size_t j = 0; j < count; j++) {
                duration += encoded[j];
            }
            assert(duration <= 10000000);
            free(encoded);
        }
        assert(result == 0 && n == expected[i]);
        ir_reader_close(r);
        ir_signal_clear(&read);
    }
    puts(
        "infrared: independent NEC wire vector, strict .ir records and all pinned universal libraries "
        "passed");
    return 0;
}
