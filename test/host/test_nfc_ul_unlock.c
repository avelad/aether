#include "flipper_nfc_ul_unlock.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    board_nfc_tag_t tag = {.kind = BOARD_NFC_A,
        .type = BOARD_NFC_T_ULTRALIGHT,
        .uid_len = 7,
        .uid = {4, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66},
        .block_size = 4,
        .blocks = 135,
        .version = {0, 4, 4, 2, 1, 0, 0x11, 3}};
    uint8_t pwd[4];
    /* Flipper's XOR profile and an independent SHA-1 of 04112233445566.
     * SHA-1 = a24ceca70f67c698b506d7fba325e5050dc882c8. */
    const uint8_t amiibo[] = {0x88, 0x33, 0xcc, 0x77}, xiaomi[] = {0xec, 0x98, 0x05, 0xc8};
    assert(flipper_ul_derive_password(&tag, NFC_UL_AMIIBO, pwd) && !memcmp(pwd, amiibo, 4));
    assert(!flipper_ul_derive_password(&tag, NFC_UL_XIAOMI, pwd));
    tag.version[6] = 0x0f;
    tag.blocks = 45;
    assert(flipper_ul_derive_password(&tag, NFC_UL_XIAOMI, pwd) && !memcmp(pwd, xiaomi, 4));
    tag.uid_len = 4;
    assert(!flipper_ul_derive_password(&tag, NFC_UL_XIAOMI, pwd));
    tag.uid_len = 7;

    uint8_t dump[180], reply[254], frame[5] = {0x60};
    for (unsigned i = 0; i < sizeof dump; i++) {
        dump[i] = (uint8_t)i;
    }
    size_t length;
    assert(flipper_ul_capture_ready(&tag, dump, 16));
    assert(!flipper_ul_capture_ready(&tag, dump, 15) && !flipper_ul_capture_ready(&tag, dump, 17));
    assert(flipper_ul_capture_command(&tag, dump, 16, frame, 1, reply, sizeof reply, &length) ==
           NFC_UL_CAPTURE_REPLY);
    assert(length == 8 && !memcmp(reply, tag.version, length));

    frame[0] = 0x30;
    frame[1] = 0;
    assert(flipper_ul_capture_command(&tag, dump, 16, frame, 2, reply, sizeof reply, &length) ==
           NFC_UL_CAPTURE_REPLY);
    assert(length == 16 && !memcmp(reply, dump, length));
    frame[1] = 1; /* The last of the four requested pages was never captured. */
    assert(flipper_ul_capture_command(&tag, dump, 16, frame, 2, reply, sizeof reply, &length) ==
           NFC_UL_CAPTURE_NAK);
    frame[0] = 0x3a;
    frame[1] = 40;
    frame[2] = 43; /* Includes PWD even in a complete dump. */
    assert(flipper_ul_capture_command(&tag, dump, sizeof dump, frame, 3, reply, sizeof reply, &length) ==
           NFC_UL_CAPTURE_NAK);
    frame[1] = 3;
    frame[2] = 2;
    assert(flipper_ul_capture_command(&tag, dump, 16, frame, 3, reply, sizeof reply, &length) ==
           NFC_UL_CAPTURE_NAK);
    frame[0] = 0xa2; /* Write commands are never forwarded. */
    assert(flipper_ul_capture_command(&tag, dump, 16, frame, 5, reply, sizeof reply, &length) ==
           NFC_UL_CAPTURE_NAK);

    const uint8_t auth[] = {0x1b, 0x12, 0x34, 0x56, 0x78};
    assert(flipper_ul_capture_command(&tag, dump, 16, auth, sizeof auth, reply, sizeof reply, &length) ==
           NFC_UL_CAPTURE_PASSWORD);
    assert(length == 4 && !memcmp(reply, auth + 1, 4));
    assert(flipper_ul_capture_command(&tag, dump, 16, auth, 4, reply, sizeof reply, &length) ==
           NFC_UL_CAPTURE_NAK);
    assert(flipper_ul_capture_command(&tag, dump, 16, auth, sizeof auth, reply, 3, &length) ==
           NFC_UL_CAPTURE_NAK);
    tag.ultralight_identified = true;
    tag.ultralight_type = 2;
    tag.blocks = 48;
    assert(!flipper_ul_capture_ready(&tag, dump, 16));
    puts("Ultralight unlock: independent UID vectors, bounded Type 2 reads and PWD_AUTH passed");
    return 0;
}
