/*
 * adsb — Mode S / ADS-B at 1090 MHz: frames, fields and positions.
 *
 * Pure C: no LVGL, no ESP-IDF, no radio, no clock of its own. Host-tested
 * against known-answer vectors from pyModeS's test suite and "The 1090 MHz
 * Riddle" (Junzi Sun), never against this code's own output.
 *
 * WHERE THE BITS COME FROM. The LR2021 has no 2 MS/s I/Q (its raw stream tops
 * out at 250 kS/s over SPI), but its OOK packet engine demodulates the pulses
 * itself: at 2 Mchip/s a Mode S bit is two chips, "10" for a 1 and "01" for a
 * 0, and the receiver's preamble detector is given the Mode S preamble as a
 * chip pattern. What arrives is a packet of chips that starts a few chips
 * after the preamble; adsb_from_chips() finds the frame in it. Measured on the
 * V1 LR2021 in Madrid, 2026-10-26: docs/apps/ADSB.md §2.
 *
 * NOTHING HERE TRUSTS AN UNCHECKED FRAME. DF11/17/18 carry their own parity
 * and must come out of the CRC as zero (DF11 as an interrogator code). DF0,
 * 4, 5, 16, 20 and 21 carry the address XORed into the parity, so the CRC
 * remainder IS the address -- and any 56 random bits have one. Those are
 * accepted only for an address already heard in a self-checking frame.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ADSB_LONG_BITS  112
#define ADSB_SHORT_BITS 56

typedef struct {
    uint8_t b[14];
    uint8_t nbits;          /* 56 or 112 */
} adsb_frame_t;

/* The Mode S CRC-24 (polynomial 0x1FFF409) over a whole message: zero for a
 * clean DF17, the address for an address/parity reply. */
uint32_t adsb_crc(const uint8_t *msg, int nbits);

static inline int adsb_df(const uint8_t *msg) { return msg[0] >> 3; }
/* DF16 and up are 112 bits; the rest are 56. */
static inline int adsb_df_bits(int df) { return df >= 16 ? ADSB_LONG_BITS : ADSB_SHORT_BITS; }

/* Is this address one we have heard in a self-checking frame? */
typedef bool (*adsb_known_fn)(void *ctx, uint32_t icao);

/* Find a frame in a packet of OOK chips (MSB first, two chips a bit).
 *
 * Tries every chip offset, `first_offset` before the rest -- where the frame
 * begins depends on where the receiver's detector fired, and on the V1 it was
 * 13 chips in for nearly every frame. A bit whose two chips agree ("11" or
 * "00") is ambiguous; up to two of those are tried both ways before the
 * offset is given up. `known` may be NULL, which accepts self-checking frames
 * only. Returns true with the frame, the address it identifies and the offset
 * it was found at. */
bool adsb_from_chips(const uint8_t *chips, size_t nbytes, int first_offset,
                     adsb_known_fn known, void *ctx,
                     adsb_frame_t *out, uint32_t *icao, int *offset);

/* What one frame says. Each field has its own flag: absent is not zero. */
typedef struct {
    uint8_t  df;
    uint32_t icao;
    bool     self_checked;      /* DF11/17/18: the address is in the frame itself */
    uint8_t  tc;                /* DF17/18 type code, 0 otherwise */

    bool     has_alt;
    int32_t  alt_ft;            /* barometric */
    bool     has_gnss_alt;      /* TC 20-22: the height came from GNSS */
    int32_t  gnss_alt_ft;

    bool     has_callsign;
    char     callsign[9];       /* trailing spaces trimmed */
    uint8_t  category;          /* (set << 4) | category: 0xA3 is A3, 0 unknown */

    bool     has_cpr;
    bool     cpr_odd;
    bool     cpr_surface;
    uint32_t cpr_lat, cpr_lon;  /* 17-bit fractions */

    bool     has_velocity;
    bool     velocity_is_air;   /* subtype 3/4: airspeed and heading, not ground */
    float    speed_kt;
    bool     has_track;
    float    track_deg;         /* ground track, or heading for an airspeed report */
    bool     has_vrate;
    int32_t  vrate_fpm;

    bool     has_squawk;
    char     squawk[5];
    bool     has_emergency;
    uint8_t  emergency;         /* TC28 emergency state, 0 none */

    bool     has_sel_alt;
    int32_t  sel_alt_ft;        /* TC29 selected altitude */

    bool     on_ground;
} adsb_msg_t;

/* Decode a frame that adsb_from_chips() (or a CRC check) has already
 * accepted. `icao` is the address that check produced. False for a format
 * this decoder does not read; the address is still filled in. */
bool adsb_decode(const adsb_frame_t *f, uint32_t icao, adsb_msg_t *out);

/* Field decoders, public for the tests. */
bool adsb_altcode13(uint16_t ac, int32_t *ft);       /* DF0/4/16/20 AC field */
bool adsb_altcode12(uint16_t ac, int32_t *ft);       /* airborne position ME */
void adsb_squawk(uint16_t id13, char out[5]);        /* DF5/21 ID, TC28 */

/* CPR, the way positions are packed into 17 bits. */
int  adsb_cpr_nl(double lat);
/* Two frames, one of each parity, newest flagged: the global decode. False
 * when the pair straddles a latitude zone or lands off the planet. */
bool adsb_cpr_airborne_pair(uint32_t lat_e, uint32_t lon_e, uint32_t lat_o, uint32_t lon_o,
                            bool odd_is_newer, double *lat, double *lon);
/* One frame against a reference within 180 NM (airborne) or 45 NM (surface). */
void adsb_cpr_airborne_ref(bool odd, uint32_t lat_cpr, uint32_t lon_cpr,
                           double ref_lat, double ref_lon, double *lat, double *lon);
void adsb_cpr_surface_ref(bool odd, uint32_t lat_cpr, uint32_t lon_cpr,
                          double ref_lat, double ref_lon, double *lat, double *lon);

/* The state an address block was issued to, as an ISO 3166 alpha-2 code
 * ("ES"), or NULL. Codes, not names: they read the same in six languages. */
const char *adsb_country(uint32_t icao);

/* Great-circle distance in metres and initial bearing in degrees. */
double adsb_distance_m(double lat1, double lon1, double lat2, double lon2);
double adsb_bearing_deg(double lat1, double lon1, double lat2, double lon2);

#ifdef __cplusplus
}
#endif
