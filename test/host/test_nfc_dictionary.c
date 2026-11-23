#include "flipper_nfc_dictionary.h"
#include "toolbox/keys_dict.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CLASSIC_PATH NFC_DICTIONARY_DIR "/keys.txt"
#define UL_PATH      NFC_DICTIONARY_DIR "/mf_ultralight_c_dict_user.nfc"

static void *store_key(void *arg)
{
    assert(flipper_nfc_dictionary_store_recovered(arg));
    return NULL;
}

int main(void)
{
    uint8_t key[16], loaded[3 * 6], *snapshot = NULL;
    size_t count = 99;
    assert(flipper_nfc_dictionary_snapshot(NFC_DICTIONARY_CLASSIC, false, 0, &snapshot, &count));
    assert(!snapshot && !count);
    assert(!flipper_nfc_dictionary_parse(NFC_DICTIONARY_CLASSIC, "ABCDEF # note", key));
    assert(!flipper_nfc_dictionary_parse(NFC_DICTIONARY_CLASSIC, "00112233445566", key));
    assert(flipper_nfc_dictionary_parse(NFC_DICTIONARY_CLASSIC, "00 11 22 33 44 55", key));
    assert(flipper_nfc_dictionary_update(NFC_DICTIONARY_CLASSIC, key, true) == NFC_DICTIONARY_OK);
    assert(flipper_nfc_dictionary_update(NFC_DICTIONARY_CLASSIC, key, true) == NFC_DICTIONARY_DUPLICATE);

    /* Files imported from a computer may carry comments, mixed case and CRLF. */
    FILE *file = fopen(CLASSIC_PATH, "wb");
    assert(file);
    const char retained[] = "# Comment\r\n1029384756ab external note\r\n";
    assert(fputs(retained, file) >= 0);
    assert(fputc('#', file) != EOF);
    for (unsigned i = 0; i < 160; i++) {
        assert(fputc('x', file) != EOF);
    }
    assert(fputs("\r\n001122334455\n00 11 22 33 44 55 # duplicate", file) >= 0);
    assert(!fclose(file));
    assert(flipper_nfc_dictionary_classic_keys(loaded, 3) == 3);
    assert(!memcmp(loaded + 6, key, 6) && !memcmp(loaded + 12, key, 6));
    assert(flipper_nfc_dictionary_update(NFC_DICTIONARY_CLASSIC, key, false) == NFC_DICTIONARY_OK);
    assert(flipper_nfc_dictionary_classic_keys(loaded, 3) == 1 && loaded[0] == 0x10);
    file = fopen(CLASSIC_PATH, "rb");
    assert(file);
    char output[256];
    size_t n = fread(output, 1, sizeof output, file);
    assert(n == strlen(retained) + 163 && !memcmp(output, retained, strlen(retained)));
    for (unsigned i = 0; i < 160; i++) {
        assert(output[strlen(retained) + 1 + i] == 'x');
    }
    assert(!fclose(file));

    /* A failed rewrite leaves the current dictionary in place. A backup from
     * an interrupted publication remains available to the next reader. */
    assert(!mkdir(CLASSIC_PATH ".tmp", 0700));
    assert(flipper_nfc_dictionary_update(NFC_DICTIONARY_CLASSIC, key, true) == NFC_DICTIONARY_IO);
    assert(flipper_nfc_dictionary_classic_keys(loaded, 3) == 1);
    assert(!rmdir(CLASSIC_PATH ".tmp"));
    assert(!rename(CLASSIC_PATH, CLASSIC_PATH ".bak"));
    assert(flipper_nfc_dictionary_classic_keys(loaded, 3) == 1);
    assert(flipper_nfc_dictionary_update(NFC_DICTIONARY_CLASSIC, key, true) == NFC_DICTIONARY_OK);
    assert(flipper_nfc_dictionary_classic_keys(loaded, 3) == 2);

    assert(
        flipper_nfc_dictionary_parse(NFC_DICTIONARY_ULTRALIGHT_C, "102030405060708090a0b0c0d0e0f000", key));
    assert(flipper_nfc_dictionary_update(NFC_DICTIONARY_ULTRALIGHT_C, key, true) == NFC_DICTIONARY_OK);
    KeysDict *reader = keys_dict_alloc(UL_PATH, KeysDictModeOpenExisting, 16);
    uint8_t password[16];
    assert(reader && keys_dict_get_next_key(reader, password, 16) && !memcmp(password, key, 16));
    keys_dict_free(reader);
    assert(flipper_nfc_dictionary_update(NFC_DICTIONARY_ULTRALIGHT_C, key, false) == NFC_DICTIONARY_OK);
    assert(flipper_nfc_dictionary_snapshot(NFC_DICTIONARY_ULTRALIGHT_C, false, 0, &snapshot, &count));
    assert(!snapshot && !count);
    assert(flipper_nfc_dictionary_snapshot(NFC_DICTIONARY_ULTRALIGHT_C, true, 0, &snapshot, &count));
    assert(snapshot && count == 48);
    free(snapshot);
    assert(flipper_nfc_dictionary_snapshot(NFC_DICTIONARY_CLASSIC, true, 0, &snapshot, &count));
    assert(snapshot && count > 1000 && !memcmp(snapshot, flipper_nfc_dictionary_profile_key(false, 0), 6));
    const uint8_t renfe_key[] = {0xcb, 0x5e, 0xd0, 0xe5, 0x7b, 0x08};
    assert(!memcmp(snapshot + 4 * 6, renfe_key, 6));
    assert(!memcmp(flipper_nfc_dictionary_profile_key(false, 2), renfe_key, 6));
    assert(!memcmp(flipper_nfc_dictionary_profile_key(true, 2), renfe_key, 6));
    assert(flipper_nfc_dictionary_profile_key(false, 11) && !flipper_nfc_dictionary_profile_key(false, 12));
    free(snapshot);

    uint8_t recovered[][6] = {{1, 2, 3, 4, 5, 6}, {6, 5, 4, 3, 2, 1}};
    pthread_t threads[2];
    for (unsigned i = 0; i < 2; i++) {
        assert(!pthread_create(&threads[i], NULL, store_key, recovered[i]));
    }
    for (unsigned i = 0; i < 2; i++) {
        assert(!pthread_join(threads[i], NULL));
    }
    assert(flipper_nfc_dictionary_snapshot(NFC_DICTIONARY_CLASSIC, false, 0, &snapshot, &count));
    assert(count == 4 && memcmp(snapshot + 12, snapshot + 18, 6));
    free(snapshot);

    file = fopen(CLASSIC_PATH, "wb");
    assert(file);
    for (unsigned i = 0; i < NFC_DICTIONARY_CLASSIC_LIMIT; i++) {
        assert(fprintf(file, "%012X\n", i) == 13);
    }
    assert(!fclose(file));
    assert(flipper_nfc_dictionary_update(NFC_DICTIONARY_CLASSIC, recovered[0], true) == NFC_DICTIONARY_LIMIT);
    assert(flipper_nfc_dictionary_store_recovered(recovered[0]));
    assert(flipper_nfc_dictionary_snapshot(NFC_DICTIONARY_CLASSIC, false, 0, NULL, &count));
    assert(count == NFC_DICTIONARY_CLASSIC_LIMIT + 1);
    puts(
        "NFC dictionaries: managed formats, failed writes, interrupted commits and concurrent recovery "
        "passed");
}
