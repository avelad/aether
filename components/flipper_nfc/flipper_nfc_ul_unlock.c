#include "flipper_nfc_ul_unlock.h"
#include "nfc_memory.h"
#include <mbedtls/platform_util.h>
#include <mbedtls/sha1.h>

bool flipper_ul_pwd_model(const board_nfc_tag_t *tag, uint8_t *type)
{
    uint8_t model;
    if (!tag || tag->kind != BOARD_NFC_A || tag->type != BOARD_NFC_T_ULTRALIGHT || tag->sak ||
        tag->uid_len != 7 ||
        !nfc_ul_model(tag->ultralight_identified, tag->ultralight_type, tag->version, &model) ||
        !((model >= 3 && model <= 7) || model == 10 || model == 11)) {
        return false;
    }
    if (type) {
        *type = model;
    }
    return true;
}

/* Flipper's Amiibo and Xiaomi UID profiles, applied only to the matching
 * NTAG geometry. An explicit selection is required even on that geometry. */
bool flipper_ul_derive_password(const board_nfc_tag_t *tag, nfc_ul_profile_t profile, uint8_t pwd[4])
{
    uint8_t type;
    if (!pwd || !flipper_ul_pwd_model(tag, &type)) {
        return false;
    }
    const uint8_t *uid = tag->uid;
    if (profile == NFC_UL_AMIIBO && type == 6) {
        for (unsigned i = 0; i < 4; i++) {
            pwd[i] = uid[i + 1] ^ uid[i + 3] ^ (i % 2 ? 0x55 : 0xaa);
        }
        return true;
    }
    if (profile == NFC_UL_XIAOMI && type == 5) {
        uint8_t digest[20];
        const unsigned offsets[] = {0, 5, 13, 17};
        bool ok = mbedtls_sha1(uid, 7, digest) == 0;
        if (ok) {
            for (unsigned i = 0; i < 4; i++) {
                pwd[i] = digest[(digest[0] + offsets[i]) % sizeof digest];
            }
        }
        mbedtls_platform_zeroize(digest, sizeof digest);
        return ok;
    }
    return false;
}

bool flipper_ul_capture_ready(const board_nfc_tag_t *tag, const uint8_t *dump, size_t size)
{
    uint8_t type;
    return dump && flipper_ul_pwd_model(tag, &type) && tag->block_size == 4 &&
           tag->blocks == nfc_ul_pages(type) && size >= 16 && !(size % 4) && size <= tag->blocks * 4u;
}

nfc_ul_capture_action_t flipper_ul_capture_command(const board_nfc_tag_t *tag, const uint8_t *dump,
    size_t size, const uint8_t *frame, size_t length, uint8_t *reply, size_t capacity, size_t *reply_size)
{
    *reply_size = 0;
    if (!length) {
        return NFC_UL_CAPTURE_NAK;
    }
    const uint8_t cmd = frame[0];
    if (cmd == 0x1b && length == 5 && capacity >= 4) {
        memcpy(reply, frame + 1, 4);
        *reply_size = 4;
        return NFC_UL_CAPTURE_PASSWORD;
    }
    if (cmd == 0x60 && length == 1 && capacity >= sizeof tag->version) {
        static const uint8_t unknown[8] = {0};
        if (!memcmp(tag->version, unknown, sizeof unknown)) {
            return NFC_UL_CAPTURE_NAK;
        }
        memcpy(reply, tag->version, sizeof tag->version);
        *reply_size = sizeof tag->version;
        return NFC_UL_CAPTURE_REPLY;
    }
    if (cmd == 0x3c && length == 2 && !frame[1] && capacity >= sizeof tag->signature) {
        static const uint8_t unknown[32] = {0};
        if (!memcmp(tag->signature, unknown, sizeof unknown)) {
            return NFC_UL_CAPTURE_NAK;
        }
        memcpy(reply, tag->signature, sizeof tag->signature);
        *reply_size = sizeof tag->signature;
        return NFC_UL_CAPTURE_REPLY;
    }
    if ((cmd == 0x30 && length == 2) || (cmd == 0x3a && length == 3)) {
        const unsigned first = frame[1];
        const unsigned last = cmd == 0x30 ? first + 3 : frame[2];
        uint8_t type;
        if (!flipper_ul_pwd_model(tag, &type)) {
            return NFC_UL_CAPTURE_NAK;
        }
        /* Never publish PWD/PACK or session registers. I2C Plus sector 0
         * addresses from E2h onward include reserved/configuration registers. */
        unsigned limit = type >= 10 ? 226u : tag->blocks - 2u;
        if (last < first || last >= limit || (last + 1) * 4u > size || (last - first + 1) * 4u > capacity) {
            return NFC_UL_CAPTURE_NAK;
        }
        *reply_size = (last - first + 1) * 4u;
        memcpy(reply, dump + first * 4u, *reply_size);
        return NFC_UL_CAPTURE_REPLY;
    }
    return NFC_UL_CAPTURE_NAK;
}
