#include "flipper_nfc_isodep.h"
#include <string.h>
#define ISODEP_MAX_WAIT 6780000u
typedef enum {
    STEP_NEXT,
    STEP_FAILED,
    STEP_DONE
} isodep_step_t;
typedef struct {
    flipper_isodep_t *s;
    const uint8_t *payload;
    size_t size;
    uint8_t *out;
    size_t capacity;
    uint8_t original[14];
    uint8_t tx[14];
    size_t tx_size;
    size_t offset;
    size_t take;
    bool chained;
    size_t total;
    unsigned retries;
    uint32_t base_wait;
    uint32_t wait;
    bool tx_accepted;
} isodep_xfer_t;
/* Load the I-block that carries the payload from x->offset. */
static void isodep_block(isodep_xfer_t *x)
{
    x->take = x->size - x->offset;
    if (x->take > 13) {
        x->take = 13;
    }
    x->chained = x->offset + x->take < x->size;
    x->original[0] = 2 | x->s->sequence | (x->chained ? 0x10 : 0);
    memcpy(x->original + 1, x->payload + x->offset, x->take);
    memcpy(x->tx, x->original, x->take + 1);
    x->tx_size = x->take + 1;
}
static void isodep_ack(isodep_xfer_t *x)
{
    x->tx[0] = 0xa2 | x->s->sequence;
    x->tx_size = 1;
}
/* An I-block answer: append it, and acknowledge it when the card chains. */
static isodep_step_t isodep_answer(isodep_xfer_t *x, const uint8_t *rx, size_t n, size_t *got)
{
    uint8_t pcb = rx[0];
    /* I-block, fixed bit 1 set, no CID/NAD and no reserved high bits. */
    if (x->chained || (pcb & 0xee) != 2) {
        return STEP_FAILED;
    }
    if ((pcb & 1) != x->s->sequence) {
        if (!x->tx_accepted || x->retries++ >= 2) {
            return STEP_FAILED;
        }
        isodep_ack(x);
        return STEP_NEXT;
    }
    if (n - 1 > x->capacity - x->total) {
        return STEP_FAILED;
    }
    memcpy(x->out + x->total, rx + 1, n - 1);
    x->total += n - 1;
    x->s->sequence ^= 1;
    x->tx_accepted = true;
    x->retries = 0;
    if (!(pcb & 0x10)) {
        *got = x->total;
        return STEP_DONE;
    }
    isodep_ack(x);
    return STEP_NEXT;
}
static isodep_step_t isodep_step(isodep_xfer_t *x, const uint8_t *rx, size_t n, size_t *got)
{
    uint8_t pcb = rx[0];
    if (pcb == 0xf2) {
        /* S(WTX): echo it and extend this one wait. */
        if (n != 2 || !rx[1] || rx[1] > 59) {
            return STEP_FAILED;
        }
        x->tx[0] = 0xf2;
        x->tx[1] = rx[1];
        x->tx_size = 2;
        uint64_t extended = (uint64_t)x->base_wait * rx[1];
        x->wait = extended > ISODEP_MAX_WAIT ? ISODEP_MAX_WAIT : (uint32_t)extended;
        return STEP_NEXT;
    }
    x->wait = x->base_wait;
    if (x->chained && (pcb & 0xfe) == 0xa2) {
        /* R(ACK) of our chained block: send the next one. */
        if (n != 1 || (pcb & 1) != x->s->sequence) {
            return STEP_FAILED;
        }
        x->s->sequence ^= 1;
        x->offset += x->take;
        isodep_block(x);
        x->retries = 0;
        return STEP_NEXT;
    }
    if ((pcb & 0xfe) == 0xb2 && !x->tx_accepted && x->retries++ < 2) {
        /* R(NAK) before the card took our block: resend it. */
        if (n != 1 || (pcb & 1) != x->s->sequence) {
            return STEP_FAILED;
        }
        memcpy(x->tx, x->original, x->take + 1);
        x->tx_size = x->take + 1;
        return STEP_NEXT;
    }
    return isodep_answer(x, rx, n, got);
}
bool flipper_isodep_exchange(
    void *context, const uint8_t *payload, size_t size, uint8_t *out, size_t capacity, size_t *got)
{
    flipper_isodep_t *s = context;
    if (!s || !s->frame || !payload || !out || !got || size > 4096) {
        return false;
    }
    isodep_xfer_t x = {.s = s, .payload = payload, .size = size, .out = out, .capacity = capacity};
    isodep_block(&x);
    x.base_wait = s->fwt_fc && s->fwt_fc <= ISODEP_MAX_WAIT ? s->fwt_fc : ISODEP_MAX_WAIT;
    x.wait = x.base_wait;
    uint8_t rx[254];
    for (unsigned round = 0; round < 1024; round++) {
        size_t n = 0;
        if ((s->stop && *s->stop) || !s->frame(s->context, x.tx, x.tx_size, rx, sizeof rx, &n, x.wait) ||
            !n || n > sizeof rx) {
            return false;
        }
        isodep_step_t step = isodep_step(&x, rx, n, got);
        if (step != STEP_NEXT) {
            return step == STEP_DONE;
        }
    }
    return false;
}

static size_t response_block(flipper_isodep_target_t *target)
{
    size_t count = target->reply_size - target->reply_at;
    if (count > target->frame_limit) {
        count = target->frame_limit;
    }
    target->last[0] = 2 | target->sequence | (target->reply_at + count < target->reply_size ? 0x10 : 0);
    memcpy(target->last + 1, target->reply + target->reply_at, count);
    target->reply_at += count;
    target->sequence ^= 1;
    return target->last_size = count + 1;
}

size_t flipper_isodep_target_frame(flipper_isodep_target_t *target, const uint8_t *rx, size_t length,
    uint8_t response[64], flipper_isodep_command_t command, void (*reset)(void *), void *context)
{
    if (!target || !rx || !length || !response) {
        return 0;
    }
    uint8_t pcb = rx[0];
    if (pcb == 0xe0 && length == 2) {
        static const uint16_t fsd[] = {16, 24, 32, 40, 48, 64, 96, 128, 256};
        unsigned index = rx[1] >> 4;
        if (index >= sizeof fsd / sizeof *fsd) {
            return 0;
        }
        memset(target, 0, sizeof *target);
        reset(context);
        target->frame_limit = (fsd[index] < 64 ? fsd[index] : 64) - 3;
        response[0] = 2;
        response[1] = 5; /* ATS: FSCI 5, no CID or NAD. */
        return 2;
    }
    if (!target->frame_limit) {
        return 0;
    }
    if (pcb == 0xc2 && length == 1) {
        memset(target, 0, sizeof *target);
        reset(context);
        response[0] = pcb;
        return 1;
    }
    if ((pcb & 0xee) == 2 && length > 1) {
        if ((pcb & 1) == target->sequence) {
            if (target->reply_at < target->reply_size ||
                length - 1 > sizeof target->command - target->command_size) {
                return 0;
            }
            memcpy(target->command + target->command_size, rx + 1, length - 1);
            target->command_size += length - 1;
            if (pcb & 0x10) {
                target->last[0] = 0xa2 | target->sequence;
                target->last_size = 1;
                target->sequence ^= 1;
            } else {
                target->reply_size = command(context, target->command, target->command_size, target->reply);
                target->reply_at = 0;
                target->command_size = 0;
                if (!target->reply_size || target->reply_size > sizeof target->reply) {
                    return 0;
                }
                response_block(target);
            }
        }
    } else if ((pcb & 0xfe) == 0xa2 && length == 1) {
        if ((pcb & 1) == target->sequence && target->reply_at < target->reply_size) {
            response_block(target);
        } else if (target->reply_at == target->reply_size) {
            return 0;
        }
    } else if ((pcb & 0xfe) != 0xb2 || length != 1) {
        return 0;
    }
    if (target->last_size) {
        memcpy(response, target->last, target->last_size);
    }
    return target->last_size;
}
