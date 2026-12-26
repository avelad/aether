#include "dc_msg.h"

/* Bits of the tail, which is the A-field's bits 8 to 47. */
static uint32_t field(uint64_t tail, int from, int n)
{
    return (uint32_t)(tail >> (40 - from - n)) & ((1u << n) - 1);
}

void dc_parse(const uint8_t a[DC_A_BYTES], dc_msg_t *m)
{
    *m = (dc_msg_t){.kind = DC_MSG_OTHER};
    uint64_t tail = 0;
    for (int i = 1; i < 6; i++) {
        tail = tail << 8 | a[i];
    }
    const int kind = a[0] >> 5;
    if (kind == 2 || kind == 3) {
        if (tail) {
            m->kind = DC_MSG_IDENTITY;
            m->rfpi = tail;
        }
        return;
    }
    if (kind != 4) {
        return;
    }
    m->kind = DC_MSG_COUNT;
    switch (field(tail, 0, 4)) {
    case 0:
    case 1:
        if (field(tail, 4, 4) < 12 && field(tail, 26, 6) < DC_CARRIERS) {
            m->kind = DC_MSG_SYSTEM;
            m->slot = (int)(field(tail, 4, 4) + 12 * field(tail, 3, 1));
            m->carrier = (int)field(tail, 26, 6);
            for (int i = 0; i < DC_CARRIERS; i++) {
                m->carriers |= (uint16_t)(field(tail, 14 + i, 1) << i);
            }
        }
        break;
    case 3:
        m->kind = DC_MSG_ABILITIES;
        m->abilities = (uint16_t)field(tail, 24, 16);
        break;
    default:
        break;
    }
}

dc_class_t dc_class(uint64_t rfpi)
{
    switch (rfpi >> 36 & 7) {
    case 0:
        return DC_HOME;
    case 1:
        return DC_BUSINESS;
    case 2:
    case 3:
        return DC_PUBLIC;
    default:
        return DC_UNKNOWN;
    }
}
int dc_antenna(uint64_t rfpi)
{
    return (int)(rfpi & (dc_class(rfpi) == DC_HOME ? 7 : 0xff));
}
