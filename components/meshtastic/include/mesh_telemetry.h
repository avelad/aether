/* Receive-only telemetry descriptors, pinned to firmware v2.8.2.d5f1619. */
#pragma once
#include "mesh_proto.h"
#include "mesh_packet.h"
#define MESH_TELEMETRY_FIELDS  41
#define MESH_TELEMETRY_REPORTS 64

typedef struct {
    uint8_t variant, field, wire;
    bool signed_value;
    const char *name, *unit;
} mesh_telemetry_field_t;
typedef struct {
    uint8_t field;
    uint64_t integer;
    float real;
} mesh_telemetry_value_t;
typedef struct {
    uint32_t node, heard_s, revision;
    uint8_t variant, count;
    bool has_fields; /* an empty query selector carries no readings */
    mesh_telemetry_value_t values[MESH_TELEMETRY_FIELDS];
    char text[96];
} mesh_telemetry_report_t;

#ifdef __cplusplus
extern "C" {
#endif

const mesh_telemetry_field_t *mesh_telemetry_field(uint8_t variant, uint8_t field);
bool mesh_telemetry_decode(const uint8_t *buf, size_t len, mesh_telemetry_report_t *out);
/* No allocation. The service owns this bounded per-(node, variant) cache. */
void mesh_telemetry_clear(void);
bool mesh_telemetry_store(uint32_t node, uint32_t now_s, const mesh_telemetry_report_t *report);
bool mesh_telemetry_snapshot(uint32_t node, uint8_t variant, mesh_telemetry_report_t *out);
uint32_t mesh_telemetry_revision(void);

#ifdef __cplusplus
}
#endif
