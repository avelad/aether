#include "flipper_nested_solver.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static bool cancel(void *context, unsigned percent)
{
    (void)percent;
    (*(unsigned *)context)++;
    return false;
}
int main(void)
{
    uint8_t key[6];
    /* Independent nfc-tools/mfoc Crypto1 output: see the fixture provenance. */
    const uint8_t expected[] = {0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5};
    assert(flipper_nested_solve(0x11223344, 0x01020304, 0x7075d0d0, 0x05060708, 0x5059b189, key, NULL, NULL,
               NULL) == FLIPPER_NESTED_FOUND);
    assert(!memcmp(key, expected, 6));
    memset(key, 0, 6);
    assert(flipper_nested_solve(0x11223344, 0x01020304, 0xff1f337f, 0x05060708, 0xff3766f4, key, NULL, NULL,
               NULL) == FLIPPER_NESTED_FOUND);
    const uint8_t ff[] = {255, 255, 255, 255, 255, 255};
    assert(!memcmp(key, ff, 6));
    unsigned calls = 0;
    assert(
        flipper_nested_solve(0x11223344, 1, 2, 3, 4, key, NULL, cancel, &calls) == FLIPPER_NESTED_CANCELLED &&
        calls == 1);
    volatile bool stop = true;
    assert(flipper_nested_solve(0x11223344, 1, 2, 3, 4, key, &stop, NULL, NULL) == FLIPPER_NESTED_CANCELLED);
    assert(flipper_nested_solve(0, 1, 2, 1, 4, key, NULL, NULL, NULL) == FLIPPER_NESTED_NOT_FOUND);
    puts("Classic recovery: two independent Crypto1 key vectors and cancellation passed");
}
