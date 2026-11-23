#include "mesh_packet.h"

/* Named for the firmware's own masks (src/mesh/RadioInterface.h), so a diff
 * against upstream is a text comparison rather than an arithmetic one. */
#define FLAG_HOP_LIMIT_MASK  0x07
#define FLAG_WANT_ACK_MASK   0x08
#define FLAG_VIA_MQTT_MASK   0x10
#define FLAG_HOP_START_MASK  0xE0
#define FLAG_HOP_START_SHIFT 5

static void put_u32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static uint32_t get_u32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void mesh_header_pack(const mesh_header_t *h, uint8_t out[MESH_HEADER_LEN])
{
    if (!h || !out) {
        return;
    }

    put_u32le(out + 0, h->to);
    put_u32le(out + 4, h->from);
    put_u32le(out + 8, h->id);

    uint8_t flags = (uint8_t)(h->hop_limit & FLAG_HOP_LIMIT_MASK);
    if (h->want_ack) {
        flags |= FLAG_WANT_ACK_MASK;
    }
    if (h->via_mqtt) {
        flags |= FLAG_VIA_MQTT_MASK;
    }
    flags |= (uint8_t)((h->hop_start << FLAG_HOP_START_SHIFT) & FLAG_HOP_START_MASK);

    out[12] = flags;
    out[13] = h->channel;
    out[14] = h->next_hop;
    out[15] = h->relay_node;
}

bool mesh_header_unpack(const uint8_t *buf, size_t len, mesh_header_t *out)
{
    if (!buf || !out || len < MESH_HEADER_LEN) {
        return false;
    }

    out->to = get_u32le(buf + 0);
    out->from = get_u32le(buf + 4);
    out->id = get_u32le(buf + 8);

    const uint8_t flags = buf[12];
    out->hop_limit = (uint8_t)(flags & FLAG_HOP_LIMIT_MASK);
    out->want_ack = (flags & FLAG_WANT_ACK_MASK) != 0;
    out->via_mqtt = (flags & FLAG_VIA_MQTT_MASK) != 0;
    out->hop_start = (uint8_t)((flags & FLAG_HOP_START_MASK) >> FLAG_HOP_START_SHIFT);

    out->channel = buf[13];
    out->next_hop = buf[14];
    out->relay_node = buf[15];
    return true;
}

int mesh_header_hops_away(const mesh_header_t *h)
{
    if (!h || h->hop_start == 0) {
        return -1;       /* pre-2.3 sender, or unset */
    }
    if (h->hop_limit > h->hop_start) {
        return -1;   /* malformed; do not wrap */
    }
    return (int)(h->hop_start - h->hop_limit);
}
