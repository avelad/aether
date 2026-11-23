#include "mesh_proto.h"

#include <string.h>

/* A field of the expected wire type, read; false on a wrong type or a short read. */
static bool pb_fixed(mesh_pb_reader_t *r, uint8_t wire, uint32_t *v)
{
    return wire == MESH_PB_I32 && mesh_pb_fixed32(r, v);
}
static bool pb_var(mesh_pb_reader_t *r, uint8_t wire, uint64_t *v)
{
    return wire == MESH_PB_VARINT && mesh_pb_varint(r, v);
}
static bool pb_len(mesh_pb_reader_t *r, uint8_t wire, const uint8_t **p, size_t *n)
{
    return wire == MESH_PB_BYTES && mesh_pb_bytes(r, p, n);
}
/* One DeviceMetrics field. False stops the message: it no longer parses. */
static bool device_metric(mesh_pb_reader_t *inner, uint32_t field, uint8_t wire, mesh_device_metrics_t *out)
{
    if ((field == 1 || field == 5) && wire == MESH_PB_VARINT) {
        uint64_t level;
        if (!mesh_pb_varint(inner, &level)) {
            return false;
        }
        if (level <= UINT32_MAX && field == 1) {
            out->battery_level = (uint32_t)level;
            out->has_battery = true;
        } else if (level <= UINT32_MAX) {
            out->uptime_seconds = (uint32_t)level;
            out->has_uptime = true;
        }
        return true;
    }
    if ((field < 2 || field > 4) || wire != MESH_PB_I32) {
        return mesh_pb_skip(inner, wire);
    }
    uint32_t bits;
    if (!mesh_pb_fixed32(inner, &bits)) {
        return false;
    }
    float value;
    memcpy(&value, &bits, sizeof value);
    if (field == 2) {
        out->voltage = value;
        out->has_voltage = true;
    } else if (field == 3) {
        out->channel_utilization = value;
        out->has_channel_utilization = true;
    } else {
        out->air_util_tx = value;
        out->has_air_util_tx = true;
    }
    return true;
}
bool mesh_device_metrics_decode(const uint8_t *buf, size_t len, mesh_device_metrics_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    mesh_pb_reader_t outer;
    mesh_pb_reader_init(&outer, buf, len);
    uint32_t field;
    uint8_t wire;
    bool found = false;
    bool ok = true;
    while (ok && mesh_pb_tag(&outer, &field, &wire)) {
        if (field != 2 || wire != MESH_PB_BYTES) {
            ok = mesh_pb_skip(&outer, wire);
            continue;
        }
        const uint8_t *payload;
        size_t n;
        if (!mesh_pb_bytes(&outer, &payload, &n)) {
            break;
        }
        mesh_pb_reader_t inner;
        mesh_pb_reader_init(&inner, payload, n);
        while (mesh_pb_tag(&inner, &field, &wire) && device_metric(&inner, field, wire, out)) {
        }
        ok = mesh_pb_ok(&inner);
        found = found || ok;
    }
    if (!mesh_pb_ok(&outer) || !found) {
        memset(out, 0, sizeof *out);
        return false;
    }
    return true;
}

bool mesh_environment_metrics_decode(const uint8_t *buf, size_t len, mesh_environment_metrics_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    mesh_pb_reader_t outer;
    mesh_pb_reader_init(&outer, buf, len);
    uint32_t field;
    uint8_t wire;
    bool found = false;
    while (mesh_pb_tag(&outer, &field, &wire)) {
        if (field != 3 || wire != MESH_PB_BYTES) {
            if (!mesh_pb_skip(&outer, wire)) {
                break;
            }
            continue;
        }
        const uint8_t *payload;
        size_t n;
        if (!mesh_pb_bytes(&outer, &payload, &n)) {
            break;
        }
        mesh_pb_reader_t inner;
        mesh_pb_reader_init(&inner, payload, n);
        while (mesh_pb_tag(&inner, &field, &wire)) {
            if (field >= 1 && field <= 3 && wire == MESH_PB_I32) {
                uint32_t bits;
                if (!mesh_pb_fixed32(&inner, &bits)) {
                    break;
                }
                float value;
                memcpy(&value, &bits, sizeof value);
                if (field == 1) {
                    out->temperature = value;
                    out->has_temperature = true;
                } else if (field == 2) {
                    out->relative_humidity = value;
                    out->has_relative_humidity = true;
                } else {
                    out->barometric_pressure = value;
                    out->has_barometric_pressure = true;
                }
            } else if (!mesh_pb_skip(&inner, wire)) {
                break;
            }
        }
        if (!mesh_pb_ok(&inner)) {
            break;
        }
        found = true;
    }
    if (!mesh_pb_ok(&outer) || !found) {
        memset(out, 0, sizeof *out);
        return false;
    }
    return true;
}

size_t mesh_device_metrics_encode(
    const mesh_device_metrics_t *metrics, uint32_t time_s, uint8_t *out, size_t cap)
{
    if (!metrics || !out || !cap ||
        (!metrics->has_battery && !metrics->has_voltage && !metrics->has_channel_utilization &&
            !metrics->has_air_util_tx && !metrics->has_uptime)) {
        return 0;
    }
    uint8_t inner[32];
    mesh_pb_writer_t m;
    mesh_pb_writer_init(&m, inner, sizeof inner);
    if (metrics->has_battery) {
        mesh_pb_put_varint(&m, 1, metrics->battery_level);
    }
    if (metrics->has_voltage) {
        uint32_t bits;
        memcpy(&bits, &metrics->voltage, sizeof bits);
        mesh_pb_put_fixed32(&m, 2, bits);
    }
    if (metrics->has_channel_utilization) {
        uint32_t bits;
        memcpy(&bits, &metrics->channel_utilization, sizeof bits);
        mesh_pb_put_fixed32(&m, 3, bits);
    }
    if (metrics->has_air_util_tx) {
        uint32_t bits;
        memcpy(&bits, &metrics->air_util_tx, sizeof bits);
        mesh_pb_put_fixed32(&m, 4, bits);
    }
    if (metrics->has_uptime) {
        mesh_pb_put_varint(&m, 5, metrics->uptime_seconds);
    }
    if (!mesh_pb_writer_ok(&m)) {
        return 0;
    }
    mesh_pb_writer_t w;
    mesh_pb_writer_init(&w, out, cap);
    if (time_s) {
        mesh_pb_put_fixed32(&w, 1, time_s);
    }
    mesh_pb_put_bytes(&w, 2, inner, m.len);
    return mesh_pb_writer_ok(&w) ? w.len : 0;
}

bool mesh_power_metrics_decode(const uint8_t *buf, size_t len, mesh_power_metrics_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    mesh_pb_reader_t outer;
    mesh_pb_reader_init(&outer, buf, len);
    uint32_t field;
    uint8_t wire;
    bool found = false;
    while (mesh_pb_tag(&outer, &field, &wire)) {
        if (field != 5 || wire != MESH_PB_BYTES) {
            if (!mesh_pb_skip(&outer, wire)) {
                break;
            }
            continue;
        }
        const uint8_t *payload;
        size_t n;
        if (!mesh_pb_bytes(&outer, &payload, &n)) {
            break;
        }
        mesh_pb_reader_t inner;
        mesh_pb_reader_init(&inner, payload, n);
        while (mesh_pb_tag(&inner, &field, &wire)) {
            if ((field == 1 || field == 2) && wire == MESH_PB_I32) {
                uint32_t bits;
                if (!mesh_pb_fixed32(&inner, &bits)) {
                    break;
                }
                float value;
                memcpy(&value, &bits, sizeof value);
                if (field == 1) {
                    out->voltage = value;
                    out->has_voltage = true;
                } else {
                    out->current_ma = value;
                    out->has_current = true;
                }
            } else if (!mesh_pb_skip(&inner, wire)) {
                break;
            }
        }
        if (!mesh_pb_ok(&inner)) {
            memset(out, 0, sizeof *out);
            return false;
        }
        found = true;
    }
    if (!mesh_pb_ok(&outer) || !found) {
        memset(out, 0, sizeof *out);
        return false;
    }
    return true;
}

size_t mesh_power_metrics_encode(
    const mesh_power_metrics_t *metrics, uint32_t time_s, uint8_t *out, size_t cap)
{
    if (!metrics || !out || (!metrics->has_voltage && !metrics->has_current)) {
        return 0;
    }
    uint8_t inner[10];
    mesh_pb_writer_t m;
    mesh_pb_writer_t w;
    mesh_pb_writer_init(&m, inner, sizeof inner);
    if (metrics->has_voltage) {
        uint32_t bits;
        memcpy(&bits, &metrics->voltage, sizeof bits);
        mesh_pb_put_fixed32(&m, 1, bits);
    }
    if (metrics->has_current) {
        uint32_t bits;
        memcpy(&bits, &metrics->current_ma, sizeof bits);
        mesh_pb_put_fixed32(&m, 2, bits);
    }
    mesh_pb_writer_init(&w, out, cap);
    if (time_s) {
        mesh_pb_put_fixed32(&w, 1, time_s);
    }
    mesh_pb_put_bytes(&w, 5, inner, m.len);
    return mesh_pb_writer_ok(&m) && mesh_pb_writer_ok(&w) ? w.len : 0;
}

/* A varint is at most ten bytes for a 64-bit value. Anything longer is
 * malformed and must be rejected rather than read forever. */
#define VARINT_MAX_BYTES 10

/* ------------------------------------------------------------------ read -- */

void mesh_pb_reader_init(mesh_pb_reader_t *r, const uint8_t *buf, size_t len)
{
    r->buf = buf;
    r->len = (buf == NULL) ? 0 : len;
    r->pos = 0;
}

bool mesh_pb_ok(const mesh_pb_reader_t *r)
{
    return r->pos <= r->len;
}

/* Marks the reader spent, so one bad field stops everything after it rather
 * than letting the loop wander through the rest of the buffer. */
static bool fail(mesh_pb_reader_t *r)
{
    r->pos = r->len + 1;
    return false;
}

static bool read_varint(mesh_pb_reader_t *r, uint64_t *out)
{
    uint64_t v = 0;
    int shift = 0;
    for (int i = 0; i < VARINT_MAX_BYTES; i++) {
        if (r->pos >= r->len) {
            return fail(r);
        }
        const uint8_t b = r->buf[r->pos++];
        /* The tenth byte may only contribute one bit; anything more has
         * overflowed 64 bits and the sender is not speaking protobuf. */
        if (shift < 64) {
            v |= (uint64_t)(b & 0x7F) << shift;
        } else if ((b & 0x7F) != 0) {
            return fail(r);
        }
        if ((b & 0x80) == 0) {
            *out = v;
            return true;
        }
        shift += 7;
    }
    return fail(r);   /* no terminator inside ten bytes */
}

bool mesh_pb_tag(mesh_pb_reader_t *r, uint32_t *field, uint8_t *wire)
{
    if (r->pos >= r->len) {
        return false;          /* clean end of buffer */
    }
    uint64_t key;
    if (!read_varint(r, &key)) {
        return false;
    }

    const uint32_t f = (uint32_t)(key >> 3);
    const uint8_t w = (uint8_t)(key & 0x07);
    /* Field 0 is illegal, and wire types 3/4 are the deprecated group markers
     * that nothing emits. Both mean the buffer is not what we think. */
    if (f == 0 || w == 3 || w == 4 || w == 6 || w == 7) {
        return fail(r);
    }

    *field = f;
    *wire = w;
    return true;
}

bool mesh_pb_varint(mesh_pb_reader_t *r, uint64_t *out)
{
    return read_varint(r, out);
}

bool mesh_pb_fixed32(mesh_pb_reader_t *r, uint32_t *out)
{
    if (r->pos + 4 > r->len) {
        return fail(r);
    }
    *out = (uint32_t)r->buf[r->pos] | ((uint32_t)r->buf[r->pos + 1] << 8) |
           ((uint32_t)r->buf[r->pos + 2] << 16) | ((uint32_t)r->buf[r->pos + 3] << 24);
    r->pos += 4;
    return true;
}

bool mesh_pb_bytes(mesh_pb_reader_t *r, const uint8_t **out, size_t *out_len)
{
    uint64_t n;
    if (!read_varint(r, &n)) {
        return false;
    }
    /* Checked against the remaining bytes, not against a constant: a length
     * that claims more than the buffer holds is the classic way to walk a
     * parser off the end of a radio packet. */
    if (n > (uint64_t)(r->len - r->pos)) {
        return fail(r);
    }
    *out = r->buf + r->pos;
    *out_len = (size_t)n;
    r->pos += (size_t)n;
    return true;
}

bool mesh_pb_skip(mesh_pb_reader_t *r, uint8_t wire)
{
    switch (wire) {
    case MESH_PB_VARINT: {
        uint64_t v;
        return read_varint(r, &v);
    }
    case MESH_PB_I64:
        if (r->pos + 8 > r->len) {
            return fail(r);
        }
        r->pos += 8;
        return true;
    case MESH_PB_BYTES: {
        const uint8_t *p;
        size_t n;
        return mesh_pb_bytes(r, &p, &n);
    }
    case MESH_PB_I32:
        if (r->pos + 4 > r->len) {
            return fail(r);
        }
        r->pos += 4;
        return true;
    default:
        return fail(r);
    }
}

/* ----------------------------------------------------------------- write -- */

void mesh_pb_writer_init(mesh_pb_writer_t *w, uint8_t *buf, size_t cap)
{
    w->buf = buf;
    w->cap = (buf == NULL) ? 0 : cap;
    w->len = 0;
    w->overflow = (buf == NULL);
}

bool mesh_pb_writer_ok(const mesh_pb_writer_t *w)
{
    return !w->overflow;
}

static void put_byte(mesh_pb_writer_t *w, uint8_t b)
{
    if (w->overflow) {
        return;
    }
    if (w->len >= w->cap) {
        w->overflow = true;
        return;
    }
    w->buf[w->len++] = b;
}

static void put_raw_varint(mesh_pb_writer_t *w, uint64_t v)
{
    while (v >= 0x80) {
        put_byte(w, (uint8_t)(v | 0x80));
        v >>= 7;
    }
    put_byte(w, (uint8_t)v);
}

static void put_tag(mesh_pb_writer_t *w, uint32_t field, uint8_t wire)
{
    put_raw_varint(w, ((uint64_t)field << 3) | wire);
}

void mesh_pb_put_varint(mesh_pb_writer_t *w, uint32_t field, uint64_t v)
{
    put_tag(w, field, MESH_PB_VARINT);
    put_raw_varint(w, v);
}

void mesh_pb_put_fixed32(mesh_pb_writer_t *w, uint32_t field, uint32_t v)
{
    put_tag(w, field, MESH_PB_I32);
    put_byte(w, (uint8_t)(v & 0xFF));
    put_byte(w, (uint8_t)((v >> 8) & 0xFF));
    put_byte(w, (uint8_t)((v >> 16) & 0xFF));
    put_byte(w, (uint8_t)((v >> 24) & 0xFF));
}

void mesh_pb_put_bytes(mesh_pb_writer_t *w, uint32_t field, const uint8_t *b, size_t n)
{
    put_tag(w, field, MESH_PB_BYTES);
    put_raw_varint(w, (uint64_t)n);
    if (w->overflow) {
        return;
    }
    if (w->len + n > w->cap) {
        w->overflow = true;
        return;
    }
    if (n > 0) {
        memcpy(w->buf + w->len, b, n);
    }
    w->len += n;
}

/* ------------------------------------------------------------------ Data -- */

size_t mesh_data_encode(const mesh_data_t *d, uint8_t *out, size_t cap)
{
    if (d == NULL || (d->signature_len && (!d->signature || d->signature_len != 64))) {
        return 0;
    }

    mesh_pb_writer_t w;
    mesh_pb_writer_init(&w, out, cap);

    /* proto3: a field equal to its default is not written at all. This is not
     * an optimisation — a real node omits them, so writing zeros would make our
     * bytes differ from theirs for the same message, and any comparison against
     * a capture would fail for a reason that is not a bug. Field 9 is the one
     * exception: it is `optional`, so "absent" and "zero" are different and the
     * caller says which it means. */
    if (d->portnum != 0) {
        mesh_pb_put_varint(&w, 1, d->portnum);
    }
    if (d->payload_len > 0) {
        mesh_pb_put_bytes(&w, 2, d->payload, d->payload_len);
    }
    if (d->want_response) {
        mesh_pb_put_varint(&w, 3, 1);
    }
    if (d->dest != 0) {
        mesh_pb_put_fixed32(&w, 4, d->dest);
    }
    if (d->source != 0) {
        mesh_pb_put_fixed32(&w, 5, d->source);
    }
    if (d->request_id != 0) {
        mesh_pb_put_fixed32(&w, 6, d->request_id);
    }
    if (d->reply_id != 0) {
        mesh_pb_put_fixed32(&w, 7, d->reply_id);
    }
    if (d->emoji != 0) {
        mesh_pb_put_fixed32(&w, 8, d->emoji);
    }
    if (d->has_bitfield) {
        mesh_pb_put_varint(&w, 9, d->bitfield);
    }
    if (d->signature_len) {
        mesh_pb_put_bytes(&w, 10, d->signature, d->signature_len);
    }

    return mesh_pb_writer_ok(&w) ? w.len : 0;
}

/* Everything below leaves `out` FULLY ZEROED on any failure, which is not
 * tidiness. A decode that stops half way has already written a payload pointer
 * and a length taken from the wire, and if the length was the thing that was
 * wrong then that pair points outside the caller's buffer. Returning false with
 * it still in place hands a loaded gun to anybody who logs the payload before
 * checking the result — and a negative control proved the tests could not see
 * that happening, because nothing in them dereferences it. */
static bool decode_failed(mesh_data_t *out)
{
    memset(out, 0, sizeof *out);
    return false;
}

/* One Data field. False means the message does not parse. */
static bool data_field(mesh_pb_reader_t *r, uint32_t field, uint8_t wire, mesh_data_t *out)
{
    uint64_t v;
    uint32_t f32;
    switch (field) {
    case 1:
        if (!pb_var(r, wire, &v)) {
            return false;
        }
        out->portnum = (uint32_t)v;
        return true;
    case 2:
        return pb_len(r, wire, &out->payload, &out->payload_len);
    case 3:
        if (!pb_var(r, wire, &v)) {
            return false;
        }
        out->want_response = (v != 0);
        return true;
    case 4:
    case 5:
    case 6:
    case 7:
    case 8: {
        if (!pb_fixed(r, wire, &f32)) {
            return false;
        }
        uint32_t *fields[] = {&out->dest, &out->source, &out->request_id, &out->reply_id, &out->emoji};
        *fields[field - 4] = f32;
        return true;
    }
    case 9:
        if (!pb_var(r, wire, &v)) {
            return false;
        }
        out->bitfield = (uint32_t)v;
        out->has_bitfield = true;
        return true;
    case 10:
        return out->signature == NULL && pb_len(r, wire, &out->signature, &out->signature_len) &&
               (out->signature_len == 0 || out->signature_len == 64);
    default:
        /* A field from a newer Meshtastic than we were written against.
         * Skipping it is the whole reason this is safe to hand-write. */
        return mesh_pb_skip(r, wire);
    }
}
bool mesh_data_decode(const uint8_t *buf, size_t len, mesh_data_t *out)
{
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (buf == NULL && len > 0) {
        return false;
    }

    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, buf, len);

    uint32_t field;
    uint8_t wire;
    while (mesh_pb_tag(&r, &field, &wire)) {
        if (!data_field(&r, field, wire, out)) {
            return decode_failed(out);
        }
    }
    if (!mesh_pb_ok(&r)) {
        return decode_failed(out);
    }
    return true;
}

/* --- User and Position ----------------------------------------------------
 *
 * Both are ordinary protobuf messages and both are read with the reader above.
 * Unknown fields are SKIPPED, not treated as errors: a newer firmware adds
 * fields to these constantly, and a node list that went blank every time
 * somebody upgraded would be worse than one that ignores what it does not know.
 */

static void copy_str(char *dst, size_t cap, const uint8_t *src, size_t len)
{
    if (len >= cap) {
        len = cap - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

bool mesh_user_decode(const uint8_t *buf, size_t len, mesh_user_t *out)
{
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (buf == NULL) {
        return false;
    }

    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, buf, len);
    uint32_t field;
    uint8_t wire;
    while (mesh_pb_tag(&r, &field, &wire)) {
        const uint8_t *b;
        size_t n;
        uint64_t v;
        switch (field) {
        case 1:  /* id, "!a1daeddc" */
            if (!mesh_pb_bytes(&r, &b, &n)) {
                return false;
            }
            copy_str(out->id, sizeof out->id, b, n);
            break;
        case 2:
            if (!mesh_pb_bytes(&r, &b, &n)) {
                return false;
            }
            copy_str(out->long_name, sizeof out->long_name, b, n);
            break;
        case 3:
            if (!mesh_pb_bytes(&r, &b, &n)) {
                return false;
            }
            copy_str(out->short_name, sizeof out->short_name, b, n);
            break;
        case 5:
            if (!mesh_pb_varint(&r, &v)) {
                return false;
            }
            out->hw_model = (uint32_t)v;
            break;
        case 6:
            if (!mesh_pb_varint(&r, &v)) {
                return false;
            }
            out->is_licensed = (v != 0);
            break;
        case 7:
            if (!mesh_pb_varint(&r, &v)) {
                return false;
            }
            out->role = (uint32_t)v;
            out->has_role = true;
            break;
        case 8:
            if (wire != MESH_PB_BYTES || !mesh_pb_bytes(&r, &b, &n)) {
                return false;
            }
            if (n > sizeof out->public_key) {
                memset(out, 0, sizeof *out);
                return false;
            }
            memcpy(out->public_key, b, n);
            out->public_key_len = n;
            break;
        case 9:
            if (wire != MESH_PB_VARINT || !mesh_pb_varint(&r, &v)) {
                return false;
            }
            out->has_is_unmessagable = true;
            out->is_unmessagable = v != 0;
            break;
        default:
            if (!mesh_pb_skip(&r, wire)) {
                return false;
            }
            break;
        }
    }
    /* Firmware derives User.id from the packet sender; a valid User may omit
     * field 1 while still carrying names and a public key. */
    return mesh_pb_ok(&r);
}

static bool pos_field(mesh_pb_reader_t *r, uint32_t field, uint8_t wire, mesh_pos_t *out, unsigned *got)
{
    uint32_t f32;
    uint64_t v;
    switch (field) {
    case 1: /* latitude_i, sfixed32 */
    case 2:
        if (!pb_fixed(r, wire, &f32)) {
            return false;
        }
        *(field == 1 ? &out->latitude_i : &out->longitude_i) = (int32_t)f32;
        *got |= field;
        return true;
    case 3:
        if (!pb_var(r, wire, &v)) {
            return false;
        }
        out->altitude_m = (int32_t)(int64_t)v;
        out->has_altitude = true;
        return true;
    case 4:
        return pb_fixed(r, wire, &out->time_s);
    case 5: /* Preserve future source values without authorizing their time. */
        if (!pb_var(r, wire, &v) || v > UINT32_MAX) {
            return false;
        }
        out->location_source = (uint32_t)v;
        return true;
    case 23: /* precision_bits; 11 is PDOP, which this once read instead */
        if (!pb_var(r, wire, &v) || v > 32) {
            return false;
        }
        out->precision_bits = (uint8_t)v;
        return true;
    default:
        return mesh_pb_skip(r, wire);
    }
}
bool mesh_pos_decode(const uint8_t *buf, size_t len, mesh_pos_t *out)
{
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (buf == NULL) {
        return false;
    }

    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, buf, len);
    unsigned got = 0;
    uint32_t field;
    uint8_t wire;
    while (mesh_pb_tag(&r, &field, &wire)) {
        if (!pos_field(&r, field, wire, out, &got)) {
            return false;
        }
    }
    /* BOTH or neither. A packet carrying only a latitude is not a position, and
     * storing it with a zero longitude would put the node in the Gulf of
     * Guinea -- which is a real place and looks exactly like a real fix. */
    out->has_latlon = got == 3;
    return mesh_pb_ok(&r);
}

bool mesh_routing_decode(const uint8_t *buf, size_t len, uint32_t *error)
{
    if (error == NULL) {
        return false;
    }
    *error = 0;                    /* absent means NONE, and NONE is the ack */
    if (len == 0) {
        return true;
    }
    if (buf == NULL) {
        return false;
    }

    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, buf, len);
    uint32_t field;
    uint8_t wire;
    while (mesh_pb_tag(&r, &field, &wire)) {
        if (field == 3 && wire == MESH_PB_VARINT) {
            uint64_t v;
            if (!mesh_pb_varint(&r, &v)) {
                return false;
            }
            *error = (uint32_t)v;
        } else if (!mesh_pb_skip(&r, wire)) {
            return false;
        }
    }
    return mesh_pb_ok(&r);
}

/* One element of a repeated route field: node numbers (1, 3) are fixed32,
 * SNRs (2, 4) varints. */
static bool route_element(mesh_pb_reader_t *src, uint32_t field, mesh_route_t *out, uint8_t *count)
{
    if (*count >= MESH_ROUTE_MAX_HOPS) {
        return false;
    }
    if (field == 1 || field == 3) {
        uint32_t v;
        if (!mesh_pb_fixed32(src, &v)) {
            return false;
        }
        (field == 1 ? out->route : out->route_back)[(*count)++] = v;
        return true;
    }
    uint64_t v;
    if (!mesh_pb_varint(src, &v)) {
        return false;
    }
    (field == 2 ? out->snr_towards : out->snr_back)[(*count)++] = (int32_t)(uint32_t)v;
    return true;
}
/* A repeated field, packed or one element per tag. */
static bool route_field(mesh_pb_reader_t *r, uint32_t field, uint8_t wire, mesh_route_t *out)
{
    uint8_t *counts[] = {
        &out->route_count, &out->snr_towards_count, &out->route_back_count, &out->snr_back_count};
    uint8_t *count = counts[field - 1];
    const bool fixed = (field == 1 || field == 3);
    if (wire != MESH_PB_BYTES) {
        return wire == (fixed ? MESH_PB_I32 : MESH_PB_VARINT) && route_element(r, field, out, count);
    }
    const uint8_t *p;
    size_t n;
    if (!mesh_pb_bytes(r, &p, &n)) {
        return false;
    }
    mesh_pb_reader_t packed;
    mesh_pb_reader_init(&packed, p, n);
    while (packed.pos < packed.len) {
        if (!route_element(&packed, field, out, count)) {
            return false;
        }
    }
    return mesh_pb_ok(&packed);
}
bool mesh_route_decode(const uint8_t *buf, size_t len, mesh_route_t *out)
{
    if (!out || (!buf && len)) {
        return false;
    }
    memset(out, 0, sizeof *out);
    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, buf, len);
    uint32_t field;
    uint8_t wire;
    while (mesh_pb_tag(&r, &field, &wire)) {
        bool ok = field < 1 || field > 4 ? mesh_pb_skip(&r, wire) : route_field(&r, field, wire, out);
        if (!ok) {
            return false;
        }
    }
    return mesh_pb_ok(&r);
}

size_t mesh_route_encode(const mesh_route_t *route, uint8_t *out, size_t cap)
{
    if (!route || !out || route->route_count > MESH_ROUTE_MAX_HOPS ||
        route->route_back_count > MESH_ROUTE_MAX_HOPS || route->snr_towards_count > MESH_ROUTE_MAX_HOPS ||
        route->snr_back_count > MESH_ROUTE_MAX_HOPS) {
        return 0;
    }
    mesh_pb_writer_t w;
    mesh_pb_writer_init(&w, out, cap);
    for (uint8_t i = 0; i < route->route_count; i++) {
        mesh_pb_put_fixed32(&w, 1, route->route[i]);
    }
    for (uint8_t i = 0; i < route->snr_towards_count; i++) {
        mesh_pb_put_varint(&w, 2, (uint64_t)(int64_t)route->snr_towards[i]);
    }
    for (uint8_t i = 0; i < route->route_back_count; i++) {
        mesh_pb_put_fixed32(&w, 3, route->route_back[i]);
    }
    for (uint8_t i = 0; i < route->snr_back_count; i++) {
        mesh_pb_put_varint(&w, 4, (uint64_t)(int64_t)route->snr_back[i]);
    }
    return mesh_pb_writer_ok(&w) ? w.len : 0;
}

/* ------------------------------------------------------------- Waypoint -- */

void mesh_text_sanitize(char *s)
{
    if (!s) {
        return;
    }
    for (; *s; s++) {
        if ((unsigned char)*s < 0x20 || *s == 0x7f) {
            *s = ' ';
        }
    }
}

/* Copy at most cap-1 bytes without ending inside a multi-byte character. */
static void copy_utf8(char *dst, size_t cap, const uint8_t *src, size_t n)
{
    if (n >= cap) {
        n = cap - 1;
        while (n && (src[n] & 0xC0u) == 0x80u) {
            n--;
        }
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
    /* An embedded NUL ends the string early, which is safe; what must not
     * survive is a newline or tab, because the store is one line each. */
    mesh_text_sanitize(dst);
}

/* How a waypoint field went: kept, refused, or refused with the output wiped. */
typedef enum {
    WP_OK,
    WP_BAD,
    WP_BAD_CLEAR
} wp_result_t;
static bool waypoint_box(mesh_pb_reader_t *r, uint8_t wire, mesh_waypoint_t *out)
{
    const uint8_t *b;
    size_t n;
    if (!pb_len(r, wire, &b, &n)) {
        return false;
    }
    mesh_pb_reader_t box;
    mesh_pb_reader_init(&box, b, n);
    uint32_t bf;
    uint8_t bw;
    out->has_box = true;
    memset(&out->box, 0, sizeof out->box);
    int32_t *sides[] = {&out->box.west, &out->box.south, &out->box.east, &out->box.north};
    while (mesh_pb_tag(&box, &bf, &bw)) {
        uint32_t f32;
        if (bf < 1 || bf > 4 || bw != MESH_PB_I32) {
            if (!mesh_pb_skip(&box, bw)) {
                return false;
            }
        } else if (!mesh_pb_fixed32(&box, &f32)) {
            return false;
        } else {
            *sides[bf - 1] = (int32_t)f32;
        }
    }
    return mesh_pb_ok(&box);
}
static wp_result_t waypoint_varint(mesh_pb_reader_t *r, uint32_t field, mesh_waypoint_t *out)
{
    uint64_t v;
    if (!mesh_pb_varint(r, &v) || v > UINT32_MAX) {
        return WP_BAD_CLEAR;
    }
    switch (field) {
    case 1:
        out->id = (uint32_t)v;
        break;
    case 4:
        out->expire = (uint32_t)v;
        break;
    case 5:
        out->locked_to = (uint32_t)v;
        break;
    case 9:
        out->geofence_radius = (uint32_t)v;
        break;
    case 11:
        out->notify_on_enter = v != 0;
        break;
    case 12:
        out->notify_on_exit = v != 0;
        break;
    default:
        out->notify_favorites_only = v != 0;
        break;
    }
    return WP_OK;
}
static wp_result_t waypoint_fixed(mesh_pb_reader_t *r, uint32_t field, mesh_waypoint_t *out)
{
    uint32_t f32;
    if (!mesh_pb_fixed32(r, &f32)) {
        return WP_BAD_CLEAR;
    }
    if (field == 2) {
        out->latitude_i = (int32_t)f32;
        out->has_lat = true;
    } else if (field == 3) {
        out->longitude_i = (int32_t)f32;
        out->has_lon = true;
    } else {
        out->icon = f32;
    }
    return WP_OK;
}
static wp_result_t waypoint_text(mesh_pb_reader_t *r, uint32_t field, mesh_waypoint_t *out)
{
    const uint8_t *b;
    size_t n;
    if (!mesh_pb_bytes(r, &b, &n)) {
        return WP_BAD_CLEAR;
    }
    if (field == 6) {
        copy_utf8(out->name, sizeof out->name, b, n);
    } else {
        copy_utf8(out->description, sizeof out->description, b, n);
    }
    return WP_OK;
}
/* The wire type each known field must have; another type is skipped. */
static int waypoint_wire(uint32_t field)
{
    switch (field) {
    case 1:
    case 4:
    case 5:
    case 9:
    case 11:
    case 12:
    case 13:
        return MESH_PB_VARINT;
    case 2:
    case 3:
    case 8:
        return MESH_PB_I32;
    case 6:
    case 7:
        return MESH_PB_BYTES;
    default:
        return -1;
    }
}
static wp_result_t waypoint_field(mesh_pb_reader_t *r, uint32_t field, uint8_t wire, mesh_waypoint_t *out)
{
    if (field == 10) {
        return waypoint_box(r, wire, out) ? WP_OK : WP_BAD;
    }
    const int expected = waypoint_wire(field);
    if (expected != wire) {
        /* An unknown field that cannot be skipped wipes; a known one of the
         * wrong type that cannot be skipped does not. */
        if (mesh_pb_skip(r, wire)) {
            return WP_OK;
        }
        return expected < 0 ? WP_BAD_CLEAR : WP_BAD;
    }
    if (expected == MESH_PB_VARINT) {
        return waypoint_varint(r, field, out);
    }
    return expected == MESH_PB_I32 ? waypoint_fixed(r, field, out) : waypoint_text(r, field, out);
}
bool mesh_waypoint_decode(const uint8_t *buf, size_t len, mesh_waypoint_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!buf) {
        return false;
    }
    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, buf, len);
    uint32_t field;
    uint8_t wire;
    wp_result_t result = WP_OK;
    while (result == WP_OK && mesh_pb_tag(&r, &field, &wire)) {
        result = waypoint_field(&r, field, wire, out);
    }
    if (result == WP_OK && !mesh_pb_ok(&r)) {
        result = WP_BAD_CLEAR;
    }
    if (result == WP_BAD_CLEAR) {
        memset(out, 0, sizeof *out);
    }
    return result == WP_OK;
}

/* --------------------------------------------------------- StatusMessage -- */

bool mesh_status_decode(const uint8_t *buf, size_t len, char out[MESH_STATUS_MAX])
{
    if (!out) {
        return false;
    }
    out[0] = '\0';
    if (!buf && len) {
        return false;
    }
    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, buf, len);
    uint32_t field;
    uint8_t wire;
    while (mesh_pb_tag(&r, &field, &wire)) {
        if (field == 1 && wire == MESH_PB_BYTES) {
            const uint8_t *b;
            size_t n;
            if (!mesh_pb_bytes(&r, &b, &n)) {
                out[0] = '\0';
                return false;
            }
            copy_utf8(out, MESH_STATUS_MAX, b, n);
        } else if (!mesh_pb_skip(&r, wire)) {
            out[0] = '\0';
            return false;
        }
    }
    if (!mesh_pb_ok(&r)) {
        out[0] = '\0';
        return false;
    }
    return true;
}

bool mesh_status_encode(const char *status, uint8_t *out, size_t cap, size_t *len)
{
    if (!out || !len) {
        return false;
    }
    *len = 0;
    mesh_pb_writer_t w;
    mesh_pb_writer_init(&w, out, cap);
    const size_t n = status ? strnlen(status, MESH_STATUS_MAX - 1) : 0;
    if (n) {
        mesh_pb_put_bytes(&w, 1, (const uint8_t *)status, n);
    }
    if (!mesh_pb_writer_ok(&w)) {
        return false;
    }
    *len = w.len;
    return true;
}

size_t mesh_waypoint_encode(const mesh_waypoint_t *w, uint8_t *out, size_t cap)
{
    if (!w || !out || ((!w->has_lat || !w->has_lon) && !w->has_box)) {
        return 0;
    }
    mesh_pb_writer_t o;
    mesh_pb_writer_init(&o, out, cap);
    if (w->id) {
        mesh_pb_put_varint(&o, 1, w->id);
    }
    if (w->has_lat) {
        mesh_pb_put_fixed32(&o, 2, (uint32_t)w->latitude_i);
    }
    if (w->has_lon) {
        mesh_pb_put_fixed32(&o, 3, (uint32_t)w->longitude_i);
    }
    if (w->expire) {
        mesh_pb_put_varint(&o, 4, w->expire);
    }
    if (w->locked_to) {
        mesh_pb_put_varint(&o, 5, w->locked_to);
    }
    if (w->name[0]) {
        mesh_pb_put_bytes(&o, 6, (const uint8_t *)w->name, strlen(w->name));
    }
    if (w->description[0]) {
        mesh_pb_put_bytes(&o, 7, (const uint8_t *)w->description, strlen(w->description));
    }
    if (w->icon) {
        mesh_pb_put_fixed32(&o, 8, w->icon);
    }
    if (w->geofence_radius) {
        mesh_pb_put_varint(&o, 9, w->geofence_radius);
    }
    if (w->has_box) {
        uint8_t box[20];
        mesh_pb_writer_t b;
        mesh_pb_writer_init(&b, box, sizeof box);
        mesh_pb_put_fixed32(&b, 1, (uint32_t)w->box.west);
        mesh_pb_put_fixed32(&b, 2, (uint32_t)w->box.south);
        mesh_pb_put_fixed32(&b, 3, (uint32_t)w->box.east);
        mesh_pb_put_fixed32(&b, 4, (uint32_t)w->box.north);
        mesh_pb_put_bytes(&o, 10, box, b.len);
    }
    /* These are protocol fields, not authority to arm the receiving device. */
    if (w->notify_on_enter) {
        mesh_pb_put_varint(&o, 11, 1);
    }
    if (w->notify_on_exit) {
        mesh_pb_put_varint(&o, 12, 1);
    }
    if (w->notify_favorites_only) {
        mesh_pb_put_varint(&o, 13, 1);
    }
    return mesh_pb_writer_ok(&o) ? o.len : 0;
}
