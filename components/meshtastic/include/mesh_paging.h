/* Aether paging v1, PRIVATE_APP (256). PAGING_APP (38) is reserved upstream,
 * but protobufs#1052 explicitly reserves only the number, not a wire schema.
 * Never send this private envelope on 38. See docs/apps/MESHTASTIC.md §4.7.
 * Payload: "AEPG", version=1, kind=1|2, two zero bytes, LE32 page id, UTF-8.
 * A confirmation has no text. Both kinds are PKC direct messages. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MESH_PAGING_PORT     256u
#define MESH_PAGING_HEADER   12u
#define MESH_PAGING_TEXT_MAX 160
typedef enum {
    MESH_PAGING_PAGE = 1,
    MESH_PAGING_CONFIRM = 2
} mesh_paging_kind_t;
typedef struct {
    mesh_paging_kind_t kind;
    uint32_t id;
    char text[MESH_PAGING_TEXT_MAX];
} mesh_paging_packet_t;

size_t mesh_paging_encode(const mesh_paging_packet_t *p, uint8_t *out, size_t cap);
bool mesh_paging_decode(const uint8_t *buf, size_t len, mesh_paging_packet_t *out);
