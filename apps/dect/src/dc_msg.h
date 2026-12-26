/*
 * What a base says in an A-field: who it is, and what every handset has to
 * know of it before it may talk to it (EN 300 175-3 §7.2, -5 annex F, -6 §5).
 * The pages for handsets and everything that belongs to a call are not read.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "dc_rx.h"

typedef enum {
    DC_MSG_OTHER,
    DC_MSG_IDENTITY, /* rfpi */
    DC_MSG_SYSTEM,   /* slot, carrier, carriers */
    DC_MSG_ABILITIES,
    DC_MSG_COUNT     /* another part of the 160 ms information */
} dc_kind_t;

/* Of the abilities, the ones that are shown. */
#define DC_CAN_GAP      0x4000u
#define DC_MUST_AUTH    0x0800u
#define DC_CAN_CIPHER   0x0400u
#define DC_CAN_REGISTER 0x0008u /* a handset may be registered now */

typedef struct {
    dc_kind_t kind;
    uint64_t rfpi;      /* 40 bits */
    int slot;           /* 0 to 23 */
    int carrier;
    uint16_t carriers;  /* bit n: carrier n may be used */
    uint16_t abilities; /* DC_CAN_*, DC_MUST_* */
} dc_msg_t;

void dc_parse(const uint8_t a[DC_A_BYTES], dc_msg_t *m);
/* It goes out in one frame of sixteen, the same one always. */
static inline bool dc_is_information(const dc_msg_t *m)
{
    return m->kind >= DC_MSG_SYSTEM;
}

typedef enum {
    DC_HOME,     /* class A: a home or a small office */
    DC_BUSINESS, /* B */
    DC_PUBLIC,   /* C and D */
    DC_UNKNOWN
} dc_class_t;
dc_class_t dc_class(uint64_t rfpi);
/* Which antenna of its system it is; 0 in a home: the only one. */
int dc_antenna(uint64_t rfpi);
