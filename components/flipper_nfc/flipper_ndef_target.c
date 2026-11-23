#include "flipper_ndef_target.h"
#include <string.h>

enum {
    CC_FILE = 0xe103,
    NDEF_FILE = 0xe104
};

static void ndef_reset(void *context)
{
    FlipperNdefTarget *target = context;
    target->selected_app = false;
    target->selected_file = 0;
}

void flipper_ndef_target_reset(FlipperNdefTarget *target)
{
    memset(&target->link, 0, sizeof target->link);
    ndef_reset(target);
}

static uint16_t select_file(FlipperNdefTarget *target, const uint8_t *cmd, size_t length)
{
    static const uint8_t ndef_aid[] = {0xd2, 0x76, 0, 0, 0x85, 1, 1};
    if (length < 5 || (length != 5u + cmd[4] && length != 6u + cmd[4])) {
        return 0x6700;
    }
    if (cmd[2] == 4 && (cmd[3] == 0 || cmd[3] == 0x0c)) {
        ndef_reset(target);
        if (cmd[4] != sizeof ndef_aid || memcmp(cmd + 5, ndef_aid, sizeof ndef_aid) != 0) {
            return 0x6a82;
        }
        target->selected_app = true;
        return 0x9000;
    }
    if ((cmd[2] && cmd[2] != 2) || (cmd[3] != 0x0c && cmd[3] != 0)) {
        return 0x6a86;
    }
    if (cmd[4] != 2) {
        return 0x6700;
    }
    if (!target->selected_app) {
        return 0x6985;
    }
    uint16_t file = (uint16_t)cmd[5] << 8 | cmd[6];
    if (file != CC_FILE && file != NDEF_FILE) {
        return 0x6a82;
    }
    target->selected_file = file;
    return 0x9000;
}

static uint16_t read_binary(
    FlipperNdefTarget *target, const uint8_t *cmd, size_t length, uint8_t *reply, size_t *size)
{
    if (length != 5) {
        return 0x6700;
    }
    if (cmd[2] & 0x80) {
        return 0x6a86;
    }
    if (!target->selected_file) {
        return 0x6986;
    }
    size_t offset = (size_t)cmd[2] << 8 | cmd[3];
    size_t take = cmd[4] ? cmd[4] : 256;
    size_t ndef_size = target->size + 2;
    /* NFC Forum Type 4 v2, short APDUs, free read and prohibited write. */
    const uint8_t cc[] = {0, 15, 0x20, 1, 0, 0, 0xff, 4, 6, 0xe1, 4, ndef_size >> 8, ndef_size, 0, 0xff};
    size_t end = target->selected_file == CC_FILE ? sizeof cc : ndef_size;
    if (offset >= end) {
        return 0x6b00;
    }
    if (take > end - offset) {
        take = end - offset;
    }
    if (target->selected_file == CC_FILE) {
        memcpy(reply, cc + offset, take);
    } else {
        const uint8_t nlen[] = {target->size >> 8, target->size};
        size_t at = 0;
        while (offset < 2 && at < take) {
            reply[at++] = nlen[offset++];
        }
        if (at < take) {
            memcpy(reply + at, target->message + offset - 2, take - at);
        }
    }
    *size = take;
    return take == (cmd[4] ? cmd[4] : 256u) ? 0x9000 : 0x6282;
}

static size_t ndef_command(void *context, const uint8_t *cmd, size_t length, uint8_t *reply)
{
    FlipperNdefTarget *target = context;
    size_t size = 0;
    uint16_t status = 0x6700;
    if (length >= 4) {
        if (cmd[0]) {
            status = 0x6e00;
        } else if (cmd[1] == 0xa4) {
            status = select_file(target, cmd, length);
        } else if (cmd[1] == 0xb0) {
            status = read_binary(target, cmd, length, reply, &size);
        } else if (cmd[1] == 0xd6) {
            status = 0x6982;
        } else {
            status = 0x6d00;
        }
    }
    reply[size++] = status >> 8;
    reply[size++] = status;
    return size;
}

size_t flipper_ndef_target_frame(
    FlipperNdefTarget *target, const uint8_t *rx, size_t length, uint8_t response[64])
{
    if (!target || target->size > 8192 || (target->size && !target->message)) {
        return 0;
    }
    return flipper_isodep_target_frame(&target->link, rx, length, response, ndef_command, ndef_reset, target);
}
