/* <mbedtls/include/mbedtls/des.h>: Flipper vendors mbedtls under lib/mbedtls and
 * includes it by that in-tree path. On ESP-IDF, mbedtls is a component whose
 * public header is <mbedtls/des.h>. Redirect there. The Ultralight/NTAG listener
 * uses 3DES only for MIFARE Ultralight-C AUTHENTICATE; the symbols require
 * CONFIG_MBEDTLS_DES_C=y (set in sdkconfig.defaults). See docs/FLIPPER-NFC-PORT.md. */
#pragma once

#include <mbedtls/des.h>
