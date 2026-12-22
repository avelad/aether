/* The decoder base of Flipper's lib/subghz/protocols/base.h, without its
 * functions: the app calls a protocol's table directly (sn_decode.c). */
#pragma once

#include "../types.h"

typedef struct SubGhzProtocolDecoderBase SubGhzProtocolDecoderBase;

typedef void (*SubGhzProtocolDecoderBaseRxCallback)(SubGhzProtocolDecoderBase *instance, void *context);

struct SubGhzProtocolDecoderBase {
    const SubGhzProtocol *protocol;
    SubGhzProtocolDecoderBaseRxCallback callback;
    void *context;
};

typedef struct SubGhzProtocolEncoderBase SubGhzProtocolEncoderBase;

struct SubGhzProtocolEncoderBase {
    const SubGhzProtocol *protocol;
};
