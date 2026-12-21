/*
 * os_rf -- receiving with the board's radios, for apps (API 1.2).
 *
 * An app opens a session on a radio, one per radio and as many radios as
 * the board has at once. It describes the signal, not the chip: a
 * frequency, a modulation, a bitrate, a sync word and how many bytes follow
 * it (PACKET); or a protocol whose frames come checked (FRAME, wM-Bus: the
 * LR2021's modem, the firmware's decoder on the SX1262 and the CC1101).
 * os_rf_info() says what each radio takes,
 * and os_rf_open() checks a request against it at once and names the first
 * thing wrong. What each radio was measured to do is in docs/RADIO.md.
 *
 * The firmware's radio task fills the session's ring (in PSRAM) and the app
 * reads records from it on its own task. No app code runs on the radio task,
 * so a slow app loses records -- counted -- and never stalls the radio. A
 * session the app leaves open is closed when the app closes.
 *
 * Receive only. Every struct starts with `size`, which the caller sets to
 * sizeof the struct it was built with: a later API can add fields at the end.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- the radios ---- */

typedef enum {
    OS_RF_CHIP_LR2021 = 1,
    OS_RF_CHIP_SX1262 = 2,
    OS_RF_CHIP_CC1101 = 3, /* on the keyboard accessory */
} os_rf_chip_t;

/* Receive modes: bits in os_rf_info_t.modes, one of them in a cfg. */
typedef enum {
    /* `length` bytes after a sync word, as they were on air: the chip checks
     * no CRC and undoes no whitening, Manchester or 3-of-6. */
    OS_RF_PACKET = 1u << 0,
    /* Whole frames of a protocol, checked by the radio or the firmware
     * (os_rf_proto_t). */
    OS_RF_FRAME = 1u << 1,
} os_rf_mode_t;

typedef enum {
    OS_RF_MOD_FSK = 0,       /* 2-FSK, no shaping */
    OS_RF_MOD_GFSK_BT05 = 1, /* Gaussian, BT 0.5 */
    OS_RF_MOD_GFSK_BT10 = 2, /* Gaussian, BT 1.0 */
} os_rf_mod_t;

/* FRAME protocols: bits (1 << value) in os_rf_info_t.protocols. */
typedef enum {
    OS_RF_PROTO_WMBUS = 1, /* EN 13757-4 wireless M-Bus; proto_mode below */
} os_rf_proto_t;

/* wM-Bus modes: bits (1 << value) in os_rf_info_t.wmbus_modes. */
typedef enum {
    OS_RF_WMBUS_T1 = 1, /* 868.95 MHz, 100 kchip/s, 3-of-6 */
    OS_RF_WMBUS_C1 = 5, /* 868.95 MHz, 100 kbps; format A (B too where decoded by the firmware) */
    /* Both at once, on a radio whose frames the firmware decodes: T1 and C1
     * share the frequency, the rate and the sync word. Each frame's record
     * says which it was. */
    OS_RF_WMBUS_T1C1 = 13,
} os_rf_wmbus_mode_t;

typedef struct {
    uint32_t lo_hz, hi_hz;
} os_rf_band_t;

#define OS_RF_BANDS_MAX 4

typedef struct {
    uint32_t size;          /* the caller sets sizeof(os_rf_info_t) */
    os_rf_chip_t chip;
    const char *name;       /* "LR2021", "SX1262", "CC1101" */
    uint32_t modes;         /* os_rf_mode_t bits */
    uint32_t mods;          /* PACKET: 1 << os_rf_mod_t it takes */
    uint32_t protocols;     /* FRAME: 1 << os_rf_proto_t */
    uint32_t wmbus_modes;   /* FRAME wM-Bus: 1 << os_rf_wmbus_mode_t */
    uint8_t band_count;
    os_rf_band_t bands[OS_RF_BANDS_MAX];
    uint32_t bitrate_min, bitrate_max; /* PACKET, bits (chips) a second */
    uint32_t deviation_max;            /* PACKET, Hz */
    uint32_t bw_max;                   /* PACKET receive filter, Hz */
    uint16_t packet_max;               /* PACKET length, bytes */
    uint8_t sync_bits_min, sync_bits_max; /* PACKET sync word: whole bytes */
    /* PACKET: the transmitter's bitrate error a 255-byte packet was measured
     * to survive, in ppm. 0 means it must match: set the transmitter's real
     * rate (the LR2021 already corrupts past byte ~100 at 250 ppm). */
    uint32_t bitrate_tol_ppm;
    bool pauses_mesh;       /* a session stops Meshtastic until it closes */
    bool on_accessory;      /* goes away when the keyboard is pulled */
    /* The os_chip_t (os_svc.h) this radio is: an app claims it with
     * os_chip_claim() while its session is open, so the status bar shows
     * who holds the chip. */
    int os_chip;
} os_rf_info_t;

/* The radios here now, in a stable order; the CC1101 only while the keyboard
 * accessory is attached. */
int os_rf_count(void);
/* False for an index past the count. Writes at most info->size bytes. */
bool os_rf_info(int index, os_rf_info_t *info);

/* ---- a session ---- */

typedef struct {
    uint32_t size;          /* the caller sets sizeof(os_rf_cfg_t) */
    os_rf_mode_t mode;   /* exactly one */
    /* FRAME: 0 takes the protocol's own frequency (868.95 MHz for T1/C1). */
    uint32_t freq_hz;

    /* PACKET */
    os_rf_mod_t mod;
    uint32_t bitrate;       /* bits (chips) a second on air */
    uint32_t deviation_hz;
    uint32_t bw_hz;         /* receive filter; 0 = 1.5 x (2 x deviation + bitrate), at least that + 14 kHz */
    uint8_t sync[8];        /* sync[0] is sent first, MSB first */
    uint8_t sync_bits;      /* whole bytes, info.sync_bits_min..max */
    uint16_t length;        /* bytes taken after the sync word, 1..info.packet_max */

    /* FRAME */
    os_rf_proto_t proto;
    uint8_t proto_mode;     /* wM-Bus: an os_rf_wmbus_mode_t */

    uint32_t ring_bytes;    /* the session's buffer; 0 = 64 KiB, at most 1 MiB */
} os_rf_cfg_t;

typedef enum {
    OS_RF_OK = 0,
    OS_RF_E_NO_RADIO,    /* index past the count, or the accessory went */
    OS_RF_E_BUSY,        /* this radio has a session, or another job holds the chip */
    OS_RF_E_MODE,        /* a mode or modulation this radio does not take */
    OS_RF_E_FREQ,        /* outside every band of the radio */
    OS_RF_E_BITRATE,
    OS_RF_E_DEVIATION,
    OS_RF_E_BW,
    OS_RF_E_SYNC,
    OS_RF_E_LENGTH,      /* 0, or past info.packet_max */
    OS_RF_E_PROTO,       /* FRAME: not this protocol or mode here */
    OS_RF_E_ARG,         /* a NULL pointer, a size too small, a bad ring size */
    OS_RF_E_NO_MEMORY,
    OS_RF_E_FAILED,      /* the radio refused a command */
} os_rf_err_t;

typedef struct os_rf_session os_rf_session_t;

/* Checks cfg at once and returns the first thing wrong; *out is NULL then.
 * The radio is started by the session's task: Meshtastic and background
 * receivers give way first (up to ~2 s), and the first record, STARTED or
 * STOPPED, says how it went. Safe from the LVGL task. */
os_rf_err_t os_rf_open(int index, const os_rf_cfg_t *cfg, os_rf_session_t **out);
/* Another frequency, same everything else: the radio restarts on it. */
os_rf_err_t os_rf_tune(os_rf_session_t *s, uint32_t freq_hz);
/* Stops, gives the radio back and frees the ring; records not read are lost.
 * Waits for the radio task, a few milliseconds. NULL is ignored. */
void os_rf_close(os_rf_session_t *s);

/* ---- what a session hears ---- */

typedef enum {
    OS_RF_REC_PACKET = 1,   /* `length` bytes, MSB first as on air */
    /* wM-Bus: the frame from its C field on, without L and the CRCs. crc_bad
     * has a bit set per block whose CRC failed (bit 0 = the first block);
     * those bytes are kept as received, or 0 where the packet ended first.
     * All bits set: the LR2021's modem found the length bad. The firmware's
     * decoder drops a frame whose first block fails: noise. */
    OS_RF_REC_FRAME = 2,
    OS_RF_REC_STARTED = 16, /* no payload: the radio is receiving at freq_hz */
    OS_RF_REC_STOPPED = 17, /* no payload: it stopped; status is an os_rf_err_t */
} os_rf_rec_type_t;

typedef struct {
    uint32_t size;          /* the caller sets sizeof(os_rf_rec_t) */
    uint16_t type;          /* os_rf_rec_type_t */
    uint16_t status;        /* STOPPED: why */
    uint32_t bytes;         /* payload bytes the record had */
    int64_t t_us;           /* esp_timer_get_time() when it was heard */
    uint32_t freq_hz;       /* tuned when it was heard */
    int16_t rssi_x2;        /* half-dBm; INT16_MIN when unknown */
    uint8_t lqi;            /* the LR2021's margin over its detection level, 0.25 dB */
    uint32_t lost;          /* records dropped just before this one: the ring was full */
    uint32_t crc_bad;       /* FRAME */
    uint8_t proto_mode;     /* FRAME wM-Bus: OS_RF_WMBUS_T1 or _C1, the mode it came in */
} os_rf_rec_t;

/* The next record: its header in *rec and up to cap bytes of its payload in
 * buf (rec->bytes says how many it had; a longer one is cut to cap). Waits up
 * to timeout_ms (UINT32_MAX: for ever); false when nothing came. From the
 * app's own task, not LVGL's unless timeout_ms is 0. */
bool os_rf_read(os_rf_session_t *s, os_rf_rec_t *rec, void *buf, size_t cap, uint32_t timeout_ms);

typedef struct {
    uint32_t size;          /* the caller sets sizeof(os_rf_stats_t) */
    uint32_t records;       /* written to the ring */
    uint32_t lost;          /* dropped because the app did not read in time */
    uint32_t restarts;      /* the radio was set up again (os_rf_tune) */
    uint32_t ring_peak;     /* most bytes waiting at once */
} os_rf_stats_t;

void os_rf_stats(os_rf_session_t *s, os_rf_stats_t *st);

#ifdef __cplusplus
}
#endif
