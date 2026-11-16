/*
 * Protobuf, the small part of it this project needs.
 *
 * WHY NOT NANOPB, WHICH IS WHAT MESHTASTIC USES
 *
 * It is not in the Espressif component registry (checked), so it would arrive
 * as a sixth vendored dependency plus a Python code generator in the build.
 * ESP-IDF does ship protobuf-c, but that needs `protoc-c` installed to generate
 * anything and allocates freely on the heap.
 *
 * Against that, the surface actually required is small and flat. `Data` — the
 * payload of every channel message — is nine scalar fields with no nesting, and
 * the rest of v1 (User, Position, NodeInfo, Routing, Telemetry) is the same
 * shape. Protobuf's wire format is deliberately simple and, crucially,
 * self-describing enough to skip what it does not recognise: a field it has
 * never seen is skipped by wire type, which is the property this file relies on
 * and the reason a targeted reader is safe rather than brittle.
 *
 * Three things follow that are worth having on their own terms:
 *
 *  - the host suite stays dependency-free, which is how every bug in this stack
 *    has been caught so far;
 *  - packets from strangers go through a parser we own, can bound and can fuzz,
 *    with no allocation anywhere;
 *  - no code generator in the build.
 *
 * The risk being accepted is interoperability: a generated codec cannot get a
 * field number wrong and this can. Mitigated by pinning every field against
 * meshtastic/protobufs pinned by firmware **v2.8.2.d5f1619**, and by tests built from hand-computed
 * wire bytes rather than from our own round trip.
 *
 * NOTHING HERE ALLOCATES. Decoded bytes fields point INTO the caller's buffer
 * and are valid only as long as it is.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Wire types, from the protobuf encoding spec. */
#define MESH_PB_VARINT  0
#define MESH_PB_I64     1
#define MESH_PB_BYTES   2
#define MESH_PB_I32     5

/* ------------------------------------------------------------------ read -- */

typedef struct {
    const uint8_t *buf;
    size_t         len;
    size_t         pos;
} mesh_pb_reader_t;

void mesh_pb_reader_init(mesh_pb_reader_t *r, const uint8_t *buf, size_t len);

/* True while a tag was read. `field` is the field number, `wire` the wire type.
 * Returns false at the end of the buffer AND on a malformed tag — callers that
 * need to tell those apart check mesh_pb_ok(). */
bool mesh_pb_tag(mesh_pb_reader_t *r, uint32_t *field, uint8_t *wire);

bool mesh_pb_varint(mesh_pb_reader_t *r, uint64_t *out);
bool mesh_pb_fixed32(mesh_pb_reader_t *r, uint32_t *out);

/* Points into the reader's buffer; nothing is copied. */
bool mesh_pb_bytes(mesh_pb_reader_t *r, const uint8_t **out, size_t *out_len);

/* Step over a field of `wire` type without interpreting it. This is what makes
 * a hand-written reader forward-compatible: a newer Meshtastic adding a field
 * we have never heard of is skipped, not fatal. */
bool mesh_pb_skip(mesh_pb_reader_t *r, uint8_t wire);

/* False once anything has run off the end or been malformed. */
bool mesh_pb_ok(const mesh_pb_reader_t *r);

/* ----------------------------------------------------------------- write -- */

typedef struct {
    uint8_t *buf;
    size_t   cap;
    size_t   len;
    bool     overflow;   /* sticky: once set, every later write is a no-op */
} mesh_pb_writer_t;

void mesh_pb_writer_init(mesh_pb_writer_t *w, uint8_t *buf, size_t cap);

void mesh_pb_put_varint(mesh_pb_writer_t *w, uint32_t field, uint64_t v);
void mesh_pb_put_fixed32(mesh_pb_writer_t *w, uint32_t field, uint32_t v);
void mesh_pb_put_bytes(mesh_pb_writer_t *w, uint32_t field,
                       const uint8_t *b, size_t n);

/* True if everything fit. ALWAYS check this: the writer never errors mid-way,
 * it marks itself and keeps going, so a truncated packet is silent otherwise. */
bool mesh_pb_writer_ok(const mesh_pb_writer_t *w);

/* ------------------------------------------------------------------ Data -- */

/* PortNum, from meshtastic/portnums.proto v2.7.26 (NODE_STATUS from firmware
 * 2.7.20 onwards). Only the ones this project has a use for; the field is an
 * enum on the wire, so an unknown value decodes fine and is simply not one of
 * these. */
typedef enum {
    MESH_PORT_UNKNOWN       = 0,
    MESH_PORT_TEXT_MESSAGE  = 1,
    MESH_PORT_POSITION      = 3,
    MESH_PORT_NODEINFO      = 4,
    MESH_PORT_ROUTING       = 5,
    MESH_PORT_WAYPOINT      = 8,
    MESH_PORT_DETECTION_SENSOR = 10,
    MESH_PORT_ALERT         = 11,
    MESH_PORT_KEY_VERIFICATION = 12, /* signature-policy bootstrap exception */
    MESH_PORT_NODE_STATUS   = 36,
    MESH_PORT_MESH_BEACON   = 37,
    MESH_PORT_TELEMETRY     = 67,
    MESH_PORT_TRACEROUTE    = 70,
} mesh_port_t;

/* meshtastic.Data, including v2.8.2 xeddsa_signature. This is what sits
 * encrypted inside a packet's payload.
 *
 * `payload` points into the buffer that was decoded and does not outlive it.
 * On encode it is copied. */
typedef struct {
    uint32_t       portnum;        /* mesh_port_t, but any value can arrive */
    const uint8_t *payload;
    size_t         payload_len;
    bool           want_response;
    uint32_t       dest;
    uint32_t       source;
    uint32_t       request_id;
    uint32_t       reply_id;
    uint32_t       emoji;          /* non-zero marks a reaction — v2 */
    uint32_t       bitfield;
    bool           has_bitfield;   /* field 9 is `optional`; absent != 0 */
    const uint8_t *signature;      /* Data.xeddsa_signature, field 10 */
    size_t         signature_len;
} mesh_data_t;

/* Returns the number of bytes written, or 0 if it did not fit. Fields equal to
 * their default are omitted, which is what proto3 requires and what makes our
 * output byte-identical to a real node's for the same message. */
size_t mesh_data_encode(const mesh_data_t *d, uint8_t *out, size_t cap);

/* Zeroes `out` first, so an absent field reads as its proto3 default. Returns
 * false only on malformed input; unknown fields are skipped. */
bool mesh_data_decode(const uint8_t *buf, size_t len, mesh_data_t *out);

/* Routing (portnum 5) — the acknowledgement path.
 *
 * The message is a oneof: a route request, a route reply, or an error code.
 * Only the error code matters to us, and the subtlety is that an ACK carries
 * error_reason = NONE, which is zero, which proto3 DOES NOT SERIALIZE. So the
 * commonest acknowledgement on the mesh is a Routing payload of zero bytes,
 * and reading "empty" as "malformed" would throw away every one of them.
 *
 * `*error` is 0 when the field is absent — that is the ack. Non-zero is a
 * delivery failure the sender is entitled to see. */
bool mesh_routing_decode(const uint8_t *buf, size_t len, uint32_t *error);

/* RouteDiscovery (TRACEROUTE_APP, port 70). Both packed and unpacked repeated
 * fields occur on the mesh. A bounded result keeps malformed packets from
 * filling memory; SNR values are quarter dB, with -128 meaning unknown. */
#define MESH_ROUTE_MAX_HOPS 16
typedef struct {
    uint32_t route[MESH_ROUTE_MAX_HOPS];
    uint32_t route_back[MESH_ROUTE_MAX_HOPS];
    int32_t snr_towards[MESH_ROUTE_MAX_HOPS];
    int32_t snr_back[MESH_ROUTE_MAX_HOPS];
    uint8_t route_count, route_back_count;
    uint8_t snr_towards_count, snr_back_count;
} mesh_route_t;
bool mesh_route_decode(const uint8_t *buf, size_t len, mesh_route_t *out);
size_t mesh_route_encode(const mesh_route_t *route, uint8_t *out, size_t cap);

/* DeviceMetrics inside Telemetry (port 67). Other telemetry variants are
 * ignored; absent optional fields never overwrite values already known. */
typedef struct {
    bool has_battery, has_voltage, has_channel_utilization, has_air_util_tx, has_uptime;
    uint32_t battery_level;  /* >100 means external power */
    uint32_t uptime_seconds;
    float voltage, channel_utilization, air_util_tx;
} mesh_device_metrics_t;
bool mesh_device_metrics_decode(const uint8_t *buf, size_t len,
                                mesh_device_metrics_t *out);
size_t mesh_device_metrics_encode(const mesh_device_metrics_t *metrics,
                                  uint32_t time_s, uint8_t *out, size_t cap);

/* Telemetry.power_metrics, channel 1: voltage in V, current in mA.
 * Aether uses it for the magnitude of the pack current, not a USB input ADC. */
typedef struct {
    bool has_voltage, has_current;
    float voltage, current_ma;
} mesh_power_metrics_t;
bool mesh_power_metrics_decode(const uint8_t *buf, size_t len, mesh_power_metrics_t *out);
size_t mesh_power_metrics_encode(const mesh_power_metrics_t *metrics,
                                 uint32_t time_s, uint8_t *out, size_t cap);

/* EnvironmentMetrics inside Telemetry (port 67, variant field 3), from
 * meshtastic/telemetry.proto v2.7.26 — receive only; we have no sensor:
 *
 *   optional float temperature = 1;          degrees Celsius
 *   optional float relative_humidity = 2;    percent
 *   optional float barometric_pressure = 3;  hPa, as measured (not sea level)
 *
 * The weather-station subset (BME280/BMP280/SHT*). Every field is `optional`,
 * so a BMP280 sends no humidity and an SHT no pressure: absent stays absent,
 * never 0. The other twenty fields (gas, lux, wind, rain, ...) are skipped.
 * False when the packet carries no environment variant or is malformed —
 * a DeviceMetrics packet is not an error, just not this. */
typedef struct {
    bool has_temperature, has_relative_humidity, has_barometric_pressure;
    float temperature, relative_humidity, barometric_pressure;
} mesh_environment_metrics_t;
bool mesh_environment_metrics_decode(const uint8_t *buf, size_t len,
                                     mesh_environment_metrics_t *out);

/* --- what rides inside a Data, for the two ports that populate a node list ---
 *
 * These were the missing half of the receive path: the stack could decrypt a
 * packet and tell you its port number, and then had nowhere to put what was
 * inside. Written against real traffic captured off the air rather than against
 * the .proto alone -- the byte layouts below were confirmed against NodeInfo
 * and Position packets from the Extremadura mesh. */

/* NODEINFO_APP (port 4). Meshtastic's User message. */
typedef struct {
    char    id[16];          /* "!a1daeddc" — their own rendering, kept as sent */
    char    long_name[40];
    char    short_name[8];
    uint32_t hw_model;       /* their HardwareModel enum; we do not interpret it */
    bool    is_licensed;
    bool    has_is_unmessagable, is_unmessagable;
    uint32_t role;
    bool has_role;
    uint8_t public_key[32];  /* PKC, when they publish one */
    size_t  public_key_len;
} mesh_user_t;

bool mesh_user_decode(const uint8_t *buf, size_t len, mesh_user_t *out);

/* POSITION_APP (port 3). Only the fields a map and a node list need; the rest
 * (satellites, DOP, ground speed) are skipped rather than half-stored. */
typedef struct {
    bool    has_latlon;      /* NOT the same as (0,0): null island is a place */
    int32_t latitude_i;      /* 1e-7 degrees, signed */
    int32_t longitude_i;
    bool    has_altitude;
    int32_t altitude_m;
    uint32_t time_s;         /* their clock, Unix seconds; 0 when absent */
    uint32_t location_source; /* Position field 5: unknown values are retained, not trusted */
    uint8_t precision_bits;  /* 0 when they did not say */
} mesh_pos_t;

bool mesh_pos_decode(const uint8_t *buf, size_t len, mesh_pos_t *out);

/* WAYPOINT_APP (port 8). meshtastic.Waypoint, mesh.proto v2.8.2:
 *
 *   uint32 id = 1;  optional sfixed32 latitude_i = 2;  optional sfixed32
 *   longitude_i = 3;  uint32 expire = 4;  uint32 locked_to = 5;  string name = 6;
 *   string description = 7; fixed32 icon = 8; uint32 geofence_radius = 9;
 *   optional BoundingBox bounding_box = 10; local notification flags = 11..13;
 *
 * NOT Position's numbering: there latitude is 1 and longitude 2. mesh.options
 * caps name at 30 and description at 100 BYTES (nanopb max_size), so the arrays
 * below hold that plus the terminator, and a name with an emoji in it has fewer
 * than 30 characters, not 30 plus a surprise.
 *
 * `latitude_i`/`longitude_i` are `optional`: absent is not (0,0), and a
 * a circle needs both, while a box may omit them. `expire` is Unix seconds, 0
 * "never set"; Android sends INT32_MAX for "never" so stock firmware screens,
 * which draw only `expire > now`, keep showing it -- both are read as never.
 * `icon` is a Unicode codepoint, 0 meaning the pushpin. */
#define MESH_WP_NAME_MAX   31
#define MESH_WP_DESC_MAX   101
#define MESH_WP_EXPIRE_NEVER 0x7FFFFFFFu

typedef struct {
    int32_t west, south, east, north; /* 1e-7 degrees; no antimeridian wrapping */
} mesh_box_t;

typedef struct {
    uint32_t id;
    bool     has_lat, has_lon;
    int32_t  latitude_i, longitude_i;    /* 1e-7 degrees */
    uint32_t expire;                     /* as on the wire */
    uint32_t locked_to;                  /* 0 = anybody may edit it */
    uint32_t icon;
    char     name[MESH_WP_NAME_MAX];
    char     description[MESH_WP_DESC_MAX];
    uint32_t geofence_radius;       /* metres; circle and box form a union */
    bool has_box;
    mesh_box_t box;
    bool notify_on_enter, notify_on_exit, notify_favorites_only;
} mesh_waypoint_t;

/* Strings arrive from strangers: control characters become spaces (the store is
 * one line per waypoint) and a cut is never made inside a UTF-8 sequence. */
bool   mesh_waypoint_decode(const uint8_t *buf, size_t len, mesh_waypoint_t *out);
/* Proto3 rules: defaults are omitted, except the two `optional` coordinates,
 * which are written whenever they are set -- (0,0) included. 0 when it did not
 * fit or the coordinates are missing. */
size_t mesh_waypoint_encode(const mesh_waypoint_t *w, uint8_t *out, size_t cap);

/* Control characters -> spaces, in place. Shared with the store so what is
 * written back is what would have been decoded. */
void   mesh_text_sanitize(char *s);

/* NODE_STATUS_APP (port 36). meshtastic.StatusMessage, mesh.proto:
 *
 *   string status = 1;
 *
 * mesh.options caps it at 80 BYTES (nanopb max_size), the same budget as
 * ModuleConfig.StatusMessageConfig.node_status, so the buffer is that plus the
 * terminator. One short sentence a node publishes about itself ("En refugio
 * Góriz"), broadcast on the primary channel and repeated every 12 hours by the
 * firmware's StatusMessageModule.
 *
 * AN EMPTY STATUS IS A STATUS. Proto3 omits an empty string, so "I have cleared
 * mine" is a payload of zero bytes -- and decoding it as anything but "" would
 * leave a stale sentence on every screen that heard the last one. The text is a
 * stranger's: control characters become spaces and a cut is never made inside
 * a UTF-8 sequence, as for a waypoint's name. */
#define MESH_STATUS_MAX 81

bool mesh_status_decode(const uint8_t *buf, size_t len, char out[MESH_STATUS_MAX]);
/* `*len` is 0 for an empty status, which is a valid encoding, so success is
 * the return value and not the length. False only when it did not fit. */
bool mesh_status_encode(const char *status, uint8_t *out, size_t cap, size_t *len);

#ifdef __cplusplus
}
#endif
