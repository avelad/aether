/* Force-included only for the upstream listener command dispatcher. A physical
 * page E5 in I2C Plus sector 1 is user data, not sector 0's hidden password. */
#pragma once
#include <nfc/protocols/mf_ultralight/mf_ultralight.h>
bool flipper_ultralight_secret_page(MfUltralightType type, uint16_t page, unsigned sector);
#define mf_ultralight_is_page_pwd_or_pack(type, page) \
    flipper_ultralight_secret_page(type, page, instance->sector)
