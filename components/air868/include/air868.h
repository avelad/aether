/*
 * air868 — decoders for the 868 MHz light-aviation beacons the LR2021 hears.
 *
 * FLARM and ADS-L (M-band) share one FSK receiver: 100 kchip/s, ±50 kHz,
 * BT 0.5, matching the 16-chip word 0x5599 (the Manchester of 0xF5, the
 * pre-sync both send). What follows the match is handed here as raw chips:
 *
 *   FLARM : Manchester(31 FA B6) + Manchester(24 payload + 2 CRC-16)   = 58 chip bytes
 *   ADS-L : Manchester(72 4B 18) + Manchester(1 + 20 + 3 CRC-24)       = 54 chip bytes
 *
 * Manchester: a 1 is sent as 01, a 0 as 10 (ADS-L 4 SRD860 C.2.1).
 *
 * FLARM's position is encrypted; only the header is in clear, so a FLARM
 * packet gives an address and a signal, never a position. ADS-L is
 * scrambled with a published key and gives the position and altitude.
 *
 * FANET is LoRa (SF7, 250 kHz, sync 0xF1), a different modem: the chip hands
 * over the payload with its CRC already checked.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AIR_CHIPS  58   /* chip bytes read after the 0x5599 match */
#define AIR_NO_ALT (-9999)

typedef enum {
    AIR_NONE,
    AIR_FLARM,
    AIR_ADSL,
    AIR_FANET
} air_kind_t;

typedef struct {
    air_kind_t kind;
    int crc_ok;
    int man_errs;          /* chip pairs that were 00 or 11 */
    uint32_t addr;         /* 24-bit address */
    uint8_t addr_type;     /* FLARM: addr_type field; ADS-L: address table; FANET: vendor */
    uint8_t msg_type;      /* FLARM: type nibble; ADS-L: payload type; FANET: header type */
    uint8_t aircraft_category; /* ADS-L category or FANET airborne type; 0 when unknown */
    int has_pos;
    double lat, lon;
    int alt_m;             /* AIR_NO_ALT when the packet carries none it can be sure of */
    uint8_t bytes[32];     /* decoded bytes after the sync (payload + CRC) */
    int nbytes;
} air_pkt_t;

/* Manchester-decode n bytes from 2n chip bytes; returns the number of bad pairs. */
int air_man_decode(const uint8_t *chips, int n, uint8_t *out);

uint16_t air_crc16_ccitt(uint16_t crc, const uint8_t *p, size_t n);  /* poly 0x1021, MSB first */
uint32_t air_crc24_syndrome(const uint8_t *p, size_t n);             /* Mode S: 0 for a good block */
void air_xxtea_decrypt(uint32_t *v, int n, const uint32_t key[4], int rounds);
void air_xxtea_encrypt(uint32_t *v, int n, const uint32_t key[4], int rounds);

/* Classify and check the chips after a 0x5599 match. */
void air_decode_fsk(const uint8_t chips[AIR_CHIPS], air_pkt_t *out);
/* A FANET LoRa payload (CRC already checked by the chip). */
void air_decode_fanet(const uint8_t *p, int n, air_pkt_t *out);

#ifdef __cplusplus
}
#endif
