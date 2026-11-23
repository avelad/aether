/* Cooperative CSMA/CA scheduler. The owner supplies time and hardware events;
 * no sleeping, allocation or SPI ownership crosses a call. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define MESH_ACCESS_SLOTS   4
#define MESH_ACCESS_BYTES   255
#define MESH_ACCESS_WAIT_MS 120000u
typedef enum {
    MESH_ACCESS_FREE,
    MESH_ACCESS_QUEUED,
    MESH_ACCESS_BACKOFF,
    MESH_ACCESS_CAD,
    MESH_ACCESS_TX,
    MESH_ACCESS_SENT,
    MESH_ACCESS_EXPIRED,
    MESH_ACCESS_FAILED,
    MESH_ACCESS_CANCELED,
    MESH_ACCESS_DUTY
} mesh_access_state_t;
typedef enum {
    MESH_CAD_WAIT,
    MESH_CAD_BUSY,
    MESH_CAD_STARTED,
    MESH_CAD_FAULT
} mesh_cad_result_t;
typedef struct {
    uint32_t token, air_ms;
    uint64_t expires_ms, ready_ms;
    uint8_t frame[MESH_ACCESS_BYTES], priority;
    uint16_t len;
    mesh_access_state_t state;
    bool transmitted;
} mesh_access_job_t;
typedef struct {
    mesh_access_job_t jobs[MESH_ACCESS_SLOTS];
    int active;
} mesh_access_t;
typedef struct {
    /* Starts CAD, or polls the existing scan. CLEAR -> TX is atomic in HAL. */
    mesh_cad_result_t (*access)(void *ctx, const uint8_t *, size_t, uint32_t);
    bool (*routine_allowed)(void *ctx);
    bool (*budget)(void *ctx, uint32_t air_ms);
    void (*charge)(void *ctx, uint32_t air_ms);
    void (*cancel_cad)(void *ctx);
    void *ctx;
} mesh_access_ops_t;
void mesh_access_init(mesh_access_t *s);
bool mesh_access_submit(mesh_access_t *s, uint32_t token, const uint8_t *frame, size_t len, uint8_t priority,
    uint32_t air_ms, uint64_t now_ms);
void mesh_access_tick(mesh_access_t *s, const mesh_access_ops_t *ops, uint64_t now_ms, float utilization,
    uint32_t slot_ms, uint32_t random);
uint32_t mesh_access_wait_ms(const mesh_access_t *s, uint64_t now_ms, uint32_t idle_ms, bool irq);
void mesh_access_complete(mesh_access_t *s, bool sent);
bool mesh_access_withdraw(mesh_access_t *s, const mesh_access_ops_t *ops, uint32_t token);
void mesh_access_cancel(mesh_access_t *s, const mesh_access_ops_t *ops);
/* Terminal results remain until consumed, giving exactly one completion. */
bool mesh_access_result(mesh_access_t *s, uint32_t token, mesh_access_job_t *out, bool consume);
uint32_t mesh_access_backoff_ms(float utilization, uint32_t slot_ms, uint32_t random);
uint32_t mesh_access_slot_ms(uint8_t sf, uint32_t bandwidth_hz, bool wide);
uint32_t mesh_access_ack_ms(uint32_t air_ms, uint32_t slot_ms, float utilization, uint8_t hops);
#ifdef __cplusplus
}
#endif
