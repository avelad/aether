/*
 * board_radio -- receiving packets on whichever radios this board has, for
 * os_rf (components/os_rf), which is what apps call.
 *
 * Three chips can be here: the LR2021 (V1's TFT SKU, V2, AIR), V1's SX1262
 * (the AMOLED SKU) and the CC1101 on the keyboard accessory (V1, V2). Each
 * receives FSK/GFSK packets of a fixed length after a sync word; the LR2021
 * also runs its own wM-Bus modem. Each also hands over its demodulated level
 * as runs (PULSES): the CC1101's GDO0 timed by the RMT, OOK or FSK; the
 * LR2021's envelope sliced by its own CPU and the SX1262's RSSI sliced by the
 * P4, OOK only. The two LoRa chips also receive LoRa packets (LORA), the
 * LR2021 on up to four spreading factors at once. What every chip was
 * measured to do, and with which settings, is in docs/RADIO.md.
 *
 * One receiver at a time, driven from one task: start, then poll about every
 * millisecond (each poll drains the chip's FIFO, which is 64 bytes on the
 * CC1101), then stop. The LR2021 and the SX1262 are borrowed from Meshtastic
 * (board_lora_lend.h), which pauses until stop. Never from the LVGL task:
 * start can wait for a LoRa transmit to finish.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BOARD_RADIO_NONE = 0,
    BOARD_RADIO_LR2021 = 1,
    BOARD_RADIO_SX1262 = 2,
    BOARD_RADIO_CC1101 = 3,
} board_radio_chip_t;

typedef enum {
    BOARD_RADIO_MOD_FSK = 0,       /* 2-FSK, no shaping */
    BOARD_RADIO_MOD_GFSK_BT05 = 1, /* Gaussian filter, BT 0.5 */
    BOARD_RADIO_MOD_GFSK_BT10 = 2, /* Gaussian filter, BT 1.0 */
} board_radio_mod_t;

typedef enum {
    BOARD_RADIO_RX_PACKET = 0, /* `length` raw bytes after the sync word */
    BOARD_RADIO_RX_WMBUS = 1,  /* the LR2021's wM-Bus modem */
    BOARD_RADIO_RX_PULSES = 2, /* level runs, signed us, with the RSSI */
    BOARD_RADIO_RX_LORA = 3,   /* LoRa packets with an explicit header */
} board_radio_rx_kind_t;

/* PULSES: bits (1 << value) in board_radio_caps_t.pulse_mods. */
typedef enum {
    BOARD_RADIO_PULSE_OOK = 0,
    BOARD_RADIO_PULSE_FSK = 1,
} board_radio_pulse_mod_t;

/* EN 13757-4 modes the LR2021's modem takes, by the chip's own numbers. */
typedef enum {
    BOARD_RADIO_WMBUS_T1 = 1, /* 868.95 MHz, 100 kchip/s, 3-of-6 */
    BOARD_RADIO_WMBUS_C1 = 5, /* 868.95 MHz, 100 kbps NRZ, format A */
} board_radio_wmbus_mode_t;

typedef struct {
    board_radio_rx_kind_t kind;
    uint32_t freq_hz;
    /* PACKET */
    uint32_t bw_hz;      /* receive filter; 0 = board_radio_auto_bw() */
    board_radio_mod_t mod;
    uint32_t bitrate;    /* bits (chips) a second on air */
    uint32_t deviation_hz;
    uint8_t sync[8];     /* sync[0] is sent first, MSB first; sync_bits of it */
    uint8_t sync_bits;   /* a multiple of 8 */
    uint16_t length;     /* bytes taken after the sync word, every time */
    /* WMBUS */
    board_radio_wmbus_mode_t wmbus_mode;
    /* PULSES: bw_hz (0 = widest) and, for FSK, deviation_hz above; each chip
     * takes its nearest setting. */
    board_radio_pulse_mod_t pulse_mod;
    /* LORA: bw_hz above is the bandwidth, one of the caps' lora_bw_hz, and
     * sync[0] the sync word. */
    uint16_t lora_sfs;      /* 1 << spreading factor, for each one to hear */
    uint16_t lora_preamble; /* symbols */
    bool lora_invert_iq;
} board_radio_rx_cfg_t;

/* What a chip takes, for os_rf to check a request against before it
 * reaches the chip. Bands and bitrates are the datasheets'; packet_max and
 * bitrate_tol_ppm are what was measured (docs/RADIO.md). */
#define BOARD_RADIO_BANDS_MAX 4
#define BOARD_RADIO_LORA_BWS_MAX 10

typedef struct {
    const char *name;
    uint8_t band_count;
    uint32_t band_lo[BOARD_RADIO_BANDS_MAX], band_hi[BOARD_RADIO_BANDS_MAX];
    uint32_t mods; /* 1 << board_radio_mod_t it demodulates */
    uint32_t bitrate_min, bitrate_max;
    uint32_t deviation_max;
    uint32_t bw_max;
    uint16_t packet_max;
    uint8_t sync_bits_min, sync_bits_max;
    uint32_t bitrate_tol_ppm;
    bool wmbus;       /* the chip's own wM-Bus modem: T1 and C1 */
    bool pauses_mesh; /* borrowing it stops Meshtastic */
    bool on_accessory;
    uint32_t pulse_mods;   /* 1 << board_radio_pulse_mod_t */
    uint16_t pulse_res_us; /* the shortest run it tells apart */
    /* LORA; lora_sfs is 0 on a chip without it. */
    uint16_t lora_sfs;     /* 1 << spreading factor */
    uint8_t lora_sf_count; /* how many of them at once */
    uint8_t lora_bw_count;
    uint32_t lora_bw_hz[BOARD_RADIO_LORA_BWS_MAX];
    bool iq; /* its raw baseband, as board_iq.h streams it */
} board_radio_caps_t;

/* The chips here now, in a stable order (LR2021, SX1262, CC1101); the CC1101
 * is listed only while the keyboard accessory is attached. */
size_t board_radio_list(board_radio_chip_t *out, size_t max);
bool board_radio_present(board_radio_chip_t chip);
/* False for BOARD_RADIO_NONE or a chip this build has no code for. */
bool board_radio_caps(board_radio_chip_t chip, board_radio_caps_t *out);
/* The receive filter for `bw_hz` = 0: 1.5 times Carson's bandwidth, and at
 * least 14 kHz more than it, for crystal offsets on narrow signals. */
uint32_t board_radio_auto_bw(uint32_t bitrate, uint32_t deviation_hz);
/* LORA: can the chip hear these spreading factors (1 << SF) at once? They must fit its count; on the LR2021 the
 * lowest and the highest are at most 4 apart, and from 500 kHz up it takes
 * three, or two when the lowest is SF10 or more (its driver's rules). */
bool board_radio_lora_sfs_ok(const board_radio_caps_t *caps, uint16_t mask, uint32_t bw_hz);

typedef enum {
    BOARD_RADIO_OK = 0,
    BOARD_RADIO_E_GONE,   /* not here, or the accessory was pulled */
    BOARD_RADIO_E_BUSY,   /* another job holds the chip */
    BOARD_RADIO_E_FAILED, /* the chip refused a command */
} board_radio_err_t;

/* PULSES: data holds len / 4 runs (int32, signed us, positive = carrier on
 * or the upper tone) and rssi_x2 is the chip's latest RSSI as they were
 * read; dropped counts runs the chip had no room for, since start. */
typedef struct {
    const uint8_t *data;
    uint16_t len;
    int64_t t_us;     /* esp_timer when its first bytes were read */
    int16_t rssi_x2;  /* half-dBm; INT16_MIN when the chip gave none */
    uint8_t lqi;      /* the LR2021's margin over its detection level, 0.25 dB; 0 elsewhere */
    uint32_t crc_bad; /* WMBUS: a bit per block whose CRC failed, bit 0 first */
    uint32_t dropped; /* PULSES */
    /* LORA. rssi_x2 is the signal's own strength, below the noise's when the
     * SNR is negative. */
    int8_t snr_x4;    /* quarter-dB */
    uint8_t lora_sf;
    uint8_t lora_cr;  /* 5..8: the 4/x the header says; 0 when the chip cannot tell */
    uint8_t lora_crc; /* 0: the packet had no CRC; 1: it had one, good; 2: the chip cannot tell which */
    /* LORA: a packet whose header or CRC failed. No data then. */
    bool lora_bad;
} board_radio_packet_t;

typedef void (*board_radio_sink)(const board_radio_packet_t *p, void *ctx);

/* Takes the chip, configures it and starts receiving. *cancel turning true
 * gives up a wait for the chip. The cfg is checked by the caller. */
board_radio_err_t board_radio_rx_start(board_radio_chip_t chip, const board_radio_rx_cfg_t *cfg,
    volatile bool *cancel);
/* Drains the chip; each finished packet goes to `sink` before this returns.
 * PULSES: the runs that came since the last poll, in one or more calls. */
board_radio_err_t board_radio_rx_poll(board_radio_chip_t chip, board_radio_sink sink, void *ctx);
/* Stops and gives the chip back. Safe after a failed start. */
void board_radio_rx_stop(board_radio_chip_t chip);
/* A receiver here holds the chip: the Sub-GHz app keeps off it. */
bool board_radio_receiving(board_radio_chip_t chip);

#ifdef __cplusplus
}
#endif
