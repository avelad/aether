#include "mesh_access.h"
#include <string.h>

static bool terminal(mesh_access_state_t state)
{
    return state >= MESH_ACCESS_SENT;
}
static unsigned exponent(float utilization)
{
    if (!(utilization > 0)) {
        return 3;
    }
    if (utilization >= 100) {
        return 8;
    }
    return 3u + (unsigned)(utilization * 5.0f / 100.0f);
}
/* Meshtastic 2.8 RadioInterface: CW exponents 3..8, uniformly sampled slots. */
uint32_t mesh_access_backoff_ms(float utilization, uint32_t slot_ms, uint32_t random)
{
    return (random & ((1u << exponent(utilization)) - 1u)) * slot_ms;
}
uint32_t mesh_access_slot_ms(uint8_t sf, uint32_t bandwidth_hz, bool wide)
{
    if (sf < 5 || sf > 12 || !bandwidth_hz) {
        return 1;
    }
    const double symbol_ms = (double)(1u << sf) * 1000.0 / bandwidth_hz;
    const double symbols = wide ? 8.0 + (2.0 * sf + 3.0) / 32.0 : 4.5;
    return (uint32_t)(symbols * symbol_ms + 7.6);
}
uint32_t mesh_access_ack_ms(uint32_t air_ms, uint32_t slot_ms, float utilization, uint8_t hops)
{
    /* Two packet airtimes, a utilization-dependent contention window, the
     * peer's maximum backoff and processing allowance (milliseconds). */
    const uint32_t one_link = 2u * air_ms + ((1u << exponent(utilization)) + 16u + 32u) * slot_ms + 2000u;
    /* Aether waits for the recipient, not an implicit relay echo. Budget a
     * request/response exchange for every link allowed by the frozen header. */
    return one_link * ((hops > 7 ? 7u : hops) + 1u);
}
void mesh_access_init(mesh_access_t *s)
{
    memset(s, 0, sizeof *s);
    s->active = -1;
}
bool mesh_access_submit(mesh_access_t *s, uint32_t token, const uint8_t *frame, size_t len, uint8_t priority,
    uint32_t air_ms, uint64_t now_ms)
{
    if (!token || !frame || !len || len > MESH_ACCESS_BYTES) {
        return false;
    }
    for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
        if (s->jobs[i].state != MESH_ACCESS_FREE && s->jobs[i].token == token) {
            return false;
        }
    }
    for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
        mesh_access_job_t *j = &s->jobs[i];
        if (j->state != MESH_ACCESS_FREE) {
            continue;
        }
        *j = (mesh_access_job_t){.token = token,
            .len = (uint16_t)len,
            .air_ms = air_ms,
            .priority = priority,
            .expires_ms = now_ms + MESH_ACCESS_WAIT_MS,
            .state = MESH_ACCESS_QUEUED};
        memcpy(j->frame, frame, len);
        return true;
    }
    return false;
}
void mesh_access_tick(mesh_access_t *s, const mesh_access_ops_t *ops, uint64_t now, float utilization,
    uint32_t slot, uint32_t random)
{
    if (s->active >= 0 && s->jobs[s->active].state == MESH_ACCESS_TX) {
        return;
    }
    for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
        mesh_access_job_t *j = &s->jobs[i];
        if (j->state == MESH_ACCESS_FREE || terminal(j->state) || now < j->expires_ms) {
            continue;
        }
        if (s->active == (int)i) {
            ops->cancel_cad(ops->ctx);
            s->active = -1;
        }
        j->state = MESH_ACCESS_EXPIRED;
    }
    /* A scan already in progress finishes before another job uses the radio.
     * Backoffs do not reserve the radio: a new ACK can overtake routine data. */
    int chosen = s->active;
    if (chosen < 0) {
        for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
            mesh_access_job_t *j = &s->jobs[i];
            if (j->state == MESH_ACCESS_FREE || terminal(j->state)) {
                continue;
            }
            if (chosen < 0 || j->priority < s->jobs[chosen].priority ||
                (j->priority == s->jobs[chosen].priority && j->expires_ms < s->jobs[chosen].expires_ms)) {
                chosen = (int)i;
            }
        }
    }
    if (chosen < 0) {
        return;
    }
    mesh_access_job_t *j = &s->jobs[chosen];
    if (j->state == MESH_ACCESS_QUEUED) {
        j->ready_ms = now + mesh_access_backoff_ms(utilization, slot, random);
        j->state = MESH_ACCESS_BACKOFF;
    }
    if (now < j->ready_ms) {
        return;
    }
    if (j->priority == 3 && ops->routine_allowed && !ops->routine_allowed(ops->ctx)) {
        if (s->active >= 0) {
            ops->cancel_cad(ops->ctx);
        }
        s->active = -1;
        j->state = MESH_ACCESS_BACKOFF;
        j->ready_ms = now + 10000u;
        return;
    }
    if (!ops->budget(ops->ctx, j->air_ms)) {
        if (s->active >= 0) {
            ops->cancel_cad(ops->ctx);
        }
        s->active = -1;
        j->state = MESH_ACCESS_DUTY;
        return;
    }
    const mesh_cad_result_t result = ops->access(ops->ctx, j->frame, j->len, j->air_ms + 1000u);
    if (result == MESH_CAD_WAIT) {
        j->state = MESH_ACCESS_CAD;
        s->active = chosen;
    } else if (result == MESH_CAD_STARTED) {
        j->state = MESH_ACCESS_TX;
        j->transmitted = true;
        s->active = chosen;
        ops->charge(ops->ctx, j->air_ms);
    } else {
        s->active = -1;
        j->state = MESH_ACCESS_BACKOFF;
        /* Faults are never a clear channel. Avoid a tight retry loop even
         * when the uniformly sampled contention window chooses zero. */
        j->ready_ms = now + slot + mesh_access_backoff_ms(utilization, slot, random);
    }
}
uint32_t mesh_access_wait_ms(const mesh_access_t *s, uint64_t now, uint32_t idle, bool irq)
{
    if (s->active >= 0) {
        const mesh_access_state_t state = s->jobs[s->active].state;
        if (state == MESH_ACCESS_CAD || (state == MESH_ACCESS_TX && !irq)) {
            return 5;
        }
        if (state == MESH_ACCESS_TX) {
            return idle;
        }
    }
    int chosen = -1;
    uint64_t next = now + idle;
    for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
        const mesh_access_job_t *j = &s->jobs[i];
        if (j->state == MESH_ACCESS_FREE || terminal(j->state)) {
            continue;
        }
        if (j->expires_ms < next) {
            next = j->expires_ms;
        }
        if (chosen < 0 || j->priority < s->jobs[chosen].priority ||
            (j->priority == s->jobs[chosen].priority && j->expires_ms < s->jobs[chosen].expires_ms)) {
            chosen = (int)i;
        }
    }
    if (chosen >= 0) {
        const mesh_access_job_t *j = &s->jobs[chosen];
        const uint64_t ready = j->state == MESH_ACCESS_QUEUED ? now : j->ready_ms;
        if (ready < next) {
            next = ready;
        }
    }
    return next > now ? (uint32_t)(next - now) : 1;
}
void mesh_access_complete(mesh_access_t *s, bool sent)
{
    if (s->active < 0 || s->jobs[s->active].state != MESH_ACCESS_TX) {
        return;
    }
    s->jobs[s->active].state = sent ? MESH_ACCESS_SENT : MESH_ACCESS_FAILED;
    s->active = -1;
}
bool mesh_access_withdraw(mesh_access_t *s, const mesh_access_ops_t *ops, uint32_t token)
{
    for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
        mesh_access_job_t *j = &s->jobs[i];
        if (j->state == MESH_ACCESS_FREE || j->token != token || j->state == MESH_ACCESS_TX) {
            continue;
        }
        if (terminal(j->state)) {
            return false;
        }
        if (s->active == (int)i) {
            ops->cancel_cad(ops->ctx);
            s->active = -1;
        }
        j->state = MESH_ACCESS_CANCELED;
        return true;
    }
    return false;
}
void mesh_access_cancel(mesh_access_t *s, const mesh_access_ops_t *ops)
{
    ops->cancel_cad(ops->ctx);
    for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
        if (s->jobs[i].state != MESH_ACCESS_FREE && !terminal(s->jobs[i].state)) {
            s->jobs[i].state = MESH_ACCESS_CANCELED;
        }
    }
    s->active = -1;
}
bool mesh_access_result(mesh_access_t *s, uint32_t token, mesh_access_job_t *out, bool consume)
{
    for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
        mesh_access_job_t *j = &s->jobs[i];
        if (j->state == MESH_ACCESS_FREE || j->token != token) {
            continue;
        }
        if (out) {
            *out = *j;
        }
        if (consume && terminal(j->state)) {
            memset(j, 0, sizeof *j);
        }
        return true;
    }
    return false;
}
