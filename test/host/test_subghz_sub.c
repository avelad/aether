/* `.sub` round-trip: Flipper's file format over OUR Storage shim.
 *
 * This is the only honest test available for phase 4 without a Flipper on the
 * desk. The format code is upstream's and is not what is being tested -- what
 * IS being tested is the layer underneath it, which is ours: the Storage shim
 * over stdio (components/flipper_core/flipper_storage.c) and the FuriString
 * operations the format needed and NFC never did (size, cat, cmp, cmpi,
 * alloc_printf, set_char, replace_at).
 *
 * If those are wrong, a saved signal is silently unreadable -- on this device
 * and on a Flipper. Hence: write a file, read it back, and check the bytes on
 * disk are the ones the format specifies, not merely the ones we can re-read. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "furi.h"
#include "storage/storage.h"

#include <lib/flipper_format/flipper_format.h>
#include <lib/flipper_format/flipper_format_i.h>
#include <lib/toolbox/stream/stream.h>

/* The zeroing allocator the vendored sources are compiled against; on the
 * device it lives in flipper_core's furi shim, which needs FreeRTOS. */
void* flipper_core_alloc(size_t size) {
    return calloc(1, size);
}

void furi_crash_impl(const char* message) {
    fprintf(stderr, "furi_crash: %s\n", message);
    abort();
}

#define CHECK(cond, what)                                 \
    do {                                                  \
        if(!(cond)) {                                     \
            fprintf(stderr, "sub: FAILED — %s\n", what);  \
            return 1;                                     \
        }                                                 \
        printf("sub: %s\n", what);                        \
    } while(0)

static const char* PATH = "/tmp/aether_test.sub";

static int raw_round_trip(void) {
    static const int32_t pulses[] = {
        400, -390, 1200, -410, 395, -1190, 405, -405, 1205, -395, 398, -12000};
    const size_t count = sizeof(pulses) / sizeof(pulses[0]);
    uint32_t frequency = 433920000;

    remove(PATH);

    FlipperFormat* ff = flipper_format_file_alloc(flipper_storage_record());
    bool ok = flipper_format_file_open_always(ff, PATH);
    ok = ok && flipper_format_write_header_cstr(ff, "Flipper SubGhz RAW File", 1);
    ok = ok && flipper_format_write_uint32(ff, "Frequency", &frequency, 1);
    ok = ok && flipper_format_write_string_cstr(ff, "Preset", "FuriHalSubGhzPresetOok650Async");
    ok = ok && flipper_format_write_string_cstr(ff, "Protocol", "RAW");
    ok = ok && flipper_format_write_int32(ff, "RAW_Data", pulses, (uint16_t)count);
    flipper_format_free(ff);
    CHECK(ok, "a RAW file writes through the Storage shim");

    /* The bytes on disk, not merely what we can read back: a Flipper parses
     * these exact keys and this exact header. */
    FILE* f = fopen(PATH, "r");
    CHECK(f != NULL, "the file exists after writing");
    char buf[2048] = {0};
    const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    CHECK(
        strncmp(buf, "Filetype: Flipper SubGhz RAW File\nVersion: 1\n", 44) == 0,
        "the header is the one Flipper writes, byte for byte");
    CHECK(strstr(buf, "\nFrequency: 433920000\n") != NULL, "Frequency is a plain decimal");
    CHECK(strstr(buf, "\nProtocol: RAW\n") != NULL, "Protocol says RAW");
    CHECK(strstr(buf, "\nRAW_Data: 400 -390 1200") != NULL, "RAW_Data is space-separated signed us");

    /* And back in. */
    ff = flipper_format_file_alloc(flipper_storage_record());
    uint32_t read_freq = 0, values = 0;
    int32_t read_back[32] = {0};
    FuriString* tmp = furi_string_alloc();
    uint32_t version = 0;

    ok = flipper_format_file_open_existing(ff, PATH);
    ok = ok && flipper_format_read_header(ff, tmp, &version);
    CHECK(ok && version == 1, "the header reads back with its version");
    CHECK(
        furi_string_cmp_str(tmp, "Flipper SubGhz RAW File") == 0,
        "the filetype string compares equal (furi_string_cmp_str)");

    ok = flipper_format_read_uint32(ff, "Frequency", &read_freq, 1);
    CHECK(ok && read_freq == frequency, "Frequency survives the round trip");

    ok = flipper_format_get_value_count(ff, "RAW_Data", &values);
    CHECK(ok && values == count, "RAW_Data reports every value it was given");

    ok = flipper_format_read_int32(ff, "RAW_Data", read_back, (uint16_t)count);
    CHECK(ok, "RAW_Data reads back");
    CHECK(
        memcmp(read_back, pulses, sizeof(pulses)) == 0,
        "every timing is identical, sign and all");

    furi_string_free(tmp);
    flipper_format_free(ff);
    remove(PATH);
    return 0;
}

/* A key file is what a protocol's serialize() produces. Parsing one is how a
 * file from a Flipper becomes a transmission here, so the read path matters as
 * much as the write path. */
static int key_file_parses(void) {
    static const char KEY_FILE[] = "Filetype: Flipper SubGhz Key File\n"
                                   "Version: 1\n"
                                   "Frequency: 433920000\n"
                                   "Preset: FuriHalSubGhzPresetOok650Async\n"
                                   "Protocol: Princeton\n"
                                   "Bit: 24\n"
                                   "Key: 00 00 00 00 00 4C 5A 31\n"
                                   "TE: 402\n";
    remove(PATH);
    FILE* f = fopen(PATH, "w");
    if(!f) return 1;
    fwrite(KEY_FILE, 1, sizeof(KEY_FILE) - 1, f);
    fclose(f);

    FlipperFormat* ff = flipper_format_file_alloc(flipper_storage_record());
    FuriString* tmp = furi_string_alloc();
    uint32_t version = 0, frequency = 0, bit = 0, te = 0;
    uint8_t key[8] = {0};

    bool ok = flipper_format_file_open_existing(ff, PATH);
    ok = ok && flipper_format_read_header(ff, tmp, &version);
    CHECK(ok, "a key file from elsewhere opens");
    CHECK(
        furi_string_cmp_str(tmp, "Flipper SubGhz Key File") == 0 && version == 1,
        "its filetype and version are understood");

    ok = flipper_format_read_uint32(ff, "Frequency", &frequency, 1);
    CHECK(ok && frequency == 433920000, "Frequency parses");

    ok = flipper_format_read_string(ff, "Preset", tmp);
    CHECK(
        ok && furi_string_cmp_str(tmp, "FuriHalSubGhzPresetOok650Async") == 0,
        "Preset parses as the string the format defines");

    ok = flipper_format_read_string(ff, "Protocol", tmp);
    CHECK(ok && furi_string_cmp_str(tmp, "Princeton") == 0, "Protocol names the encoder to use");

    ok = flipper_format_read_uint32(ff, "Bit", &bit, 1);
    CHECK(ok && bit == 24, "Bit parses");

    ok = flipper_format_read_hex(ff, "Key", key, sizeof(key));
    CHECK(ok, "Key parses as hex");
    CHECK(
        key[5] == 0x4C && key[6] == 0x5A && key[7] == 0x31,
        "the key bytes are the ones written");

    ok = flipper_format_read_uint32(ff, "TE", &te, 1);
    CHECK(ok && te == 402, "TE parses");

    furi_string_free(tmp);
    flipper_format_free(ff);
    remove(PATH);
    return 0;
}

/* The shim's own corner: truncate has no ftruncate under it. */
static int truncate_works(void) {
    remove(PATH);
    File* file = storage_file_alloc(flipper_storage_record());
    CHECK(file != NULL, "storage_file_alloc gives a handle");
    CHECK(
        storage_file_open(file, PATH, FSAM_READ_WRITE, FSOM_CREATE_ALWAYS),
        "a file opens for read/write");
    CHECK(storage_file_write(file, "0123456789", 10) == 10, "ten bytes write");
    CHECK(storage_file_seek(file, 4, true), "seek to the fourth byte");
    CHECK(storage_file_truncate(file), "truncate cuts the file there");
    CHECK(storage_file_size(file) == 4, "the file is now four bytes");
    CHECK(storage_file_tell(file) == 4, "the cursor stayed where it was");
    storage_file_close(file);
    storage_file_free(file);
    remove(PATH);
    return 0;
}

int main(void) {
    if(raw_round_trip()) return 1;
    if(key_file_parses()) return 1;
    if(truncate_works()) return 1;
    printf("subghz_sub: all checks passed\n");
    return 0;
}
