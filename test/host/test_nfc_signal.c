#include "flipper_nfc_signal.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv)
{
    assert(argc == 4);
    uint8_t data[64] = {0}, parity[8] = {0};
    for (size_t i = 0; i < strlen(argv[1]) / 2; i++) {
        unsigned x;
        assert(i < 64 && sscanf(argv[1] + 2 * i, "%2x", &x) == 1);
        data[i] = x;
    }
    for (size_t i = 0; i < strlen(argv[2]) / 2; i++) {
        unsigned x;
        assert(i < 8 && sscanf(argv[2] + 2 * i, "%2x", &x) == 1);
        parity[i] = x;
    }
    size_t bits = strtoul(argv[3], NULL, 10);
    uint32_t symbols[FLIPPER_NFC_SIGNAL_MAX_SYMBOLS];
    assert(!flipper_nfc_signal_encode(data, parity, bits, symbols, 0));
    assert(!flipper_nfc_signal_encode(data, parity, 513, symbols, FLIPPER_NFC_SIGNAL_MAX_SYMBOLS));
    assert(!flipper_nfc_signal_encode(data, NULL, 8, symbols, FLIPPER_NFC_SIGNAL_MAX_SYMBOLS));
    size_t n = flipper_nfc_signal_encode(data, parity, bits, symbols, FLIPPER_NFC_SIGNAL_MAX_SYMBOLS);
    assert(n && n <= FLIPPER_NFC_SIGNAL_MAX_SYMBOLS);
    assert(fwrite(symbols, sizeof *symbols, n, stdout) == n);
}
