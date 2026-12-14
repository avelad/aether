/*
 * svc_air — what the LR2021 listens to for air traffic, and the 868 MHz
 * aircraft it has heard.
 *
 * ONE CHOICE, FOUR ANSWERS. The LR2021 receives one thing at a time, so it
 * is told one of: nothing, ADS-B (1090 MHz, svc_adsb), FLARM and ADS-L (one
 * FSK receiver hears both) or FANET (LoRa). FSK and LoRa cannot share the
 * chip (measured, board_lora_air.cpp), which is why FANET is a choice of its
 * own. V1's SX1262 hears ADS-B alone; the screens offer it nothing else.
 * Remote ID is not here: it runs on the co-processor, beside any of these,
 * and is the OS_RADIO_RID switch.
 *
 * SESSION ONLY, like ADS-B before it, and for the same reason: every choice
 * but "nothing" lends Meshtastic's radio away (board.h), and a choice that
 * survived a reboot would silence the mesh on a device whose owner had long
 * forgotten why. Nothing at every boot.
 *
 * IT GIVES WAY TO THE APP ON SCREEN, as svc_adsb does: a background claim on
 * the LR2021 under the Air traffic app's id, BUSY while an app holds it.
 *
 * Threads: the receiver's sink runs on the radio task, decodes, and appends
 * to a ring; svc_air_poll() folds the ring into the table on the UI task,
 * which is the only thread that reads the table.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The id the LR2021 is claimed under, and the app's. */
#define SVC_AIR_OWNER "traffic"

typedef enum {
    SVC_AIR_LR_OFF = 0,
    SVC_AIR_LR_ADSB,
    SVC_AIR_LR_FSK,         /* FLARM and ADS-L */
    SVC_AIR_LR_FANET,
    SVC_AIR_LR_COUNT,
} svc_air_lr_t;

typedef enum {
    SVC_AIR_OFF = 0,
    SVC_AIR_LISTENING,
    SVC_AIR_BUSY,           /* chosen, waiting: an app holds the LR2021 */
} svc_air_state_t;

/* A LoRa radio that hears aircraft is fitted: the choice exists at all. */
bool svc_air_lr_available(void);
svc_air_lr_t svc_air_lr(void);
/* Stops what was listening and starts the choice. False when it was refused
 * (no LR2021, or the receiver would not start); the choice is then OFF. */
bool svc_air_set_lr(svc_air_lr_t lr);
/* The last choice other than OFF this session, ADS-B before any: what the
 * control-centre tile switches back on. */
svc_air_lr_t svc_air_lr_last(void);
svc_air_state_t svc_air_lr_state(void);
/* The carrier the choice listens on, in Hz; 0 for OFF. */
uint32_t svc_air_lr_hz(svc_air_lr_t lr);

/* --- the 868 MHz aircraft -------------------------------------------------- */

typedef enum {
    SVC_AIR_FLARM = 0,
    SVC_AIR_ADSL,
    SVC_AIR_FANET,
    SVC_AIR_PROTO_COUNT,
} svc_air_proto_t;

/* Dropped after this long unheard. FLARM and ADS-L send once a second, FANET
 * every few: a minute of silence is an aircraft that has landed or gone. */
#define SVC_AIR_TTL_MS 60000u
#define SVC_AIR_MAX    32

typedef struct {
    uint8_t proto;          /* svc_air_proto_t */
    uint32_t addr;           /* 24 bits; FANET: vendor << 16 | address */
    uint8_t addr_type;      /* FLARM: address type; ADS-L: table; FANET: vendor */
    uint8_t msg_type;
    uint8_t aircraft_category; /* ADS-L category or FANET airborne type; 0 when unknown */
    bool has_pos;
    double lat, lon;
    bool has_alt;
    int32_t alt_m;
    /* Derived from two positions at least two seconds apart: the packets carry
     * them too, but the decoder reads only what it was tested against. */
    bool has_track;
    float track_deg, speed_ms;
    int16_t rssi_x2;        /* last packet, half-dB */
    int8_t snr_x4;         /* FANET only */
    uint32_t frames;
    uint32_t first_ms, last_ms, pos_ms;
} svc_air_aircraft_t;

typedef struct {
    size_t n;
    svc_air_aircraft_t e[SVC_AIR_MAX];
} svc_air_table_t;

/* NULL until a choice was first made: the table comes from PSRAM then. */
const svc_air_table_t *svc_air_table(void);
const svc_air_aircraft_t *svc_air_find(uint8_t proto, uint32_t addr);

/* Fold what the radio heard into the table, drop the silent. UI task only. */
void svc_air_poll(void);
void svc_air_tick(void);
/* The clock first_ms, last_ms and t_ms are on. */
uint32_t svc_air_now_ms(void);

/* --- what the receiver heard, for the Monitor tab -------------------------- */

typedef struct {
    uint32_t good;           /* checksum passed */
    uint32_t bad;            /* recognised by its sync, checksum failed */
    uint32_t per_min;        /* good ones in the last 60 s */
} svc_air_count_t;

typedef struct {
    svc_air_count_t proto[SVC_AIR_PROTO_COUNT];
    uint32_t adsb_frames;    /* since the counters were reset */
    uint32_t adsb_per_min;
    uint32_t noise;          /* FSK sync matches that were neither protocol */
    bool has_rssi;       /* range of the good packets since the reset */
    int16_t rssi_min_x2, rssi_max_x2;
    uint32_t since_ms;       /* when the counters were reset */
    uint32_t lost;           /* dropped because the ring was full */
} svc_air_stats_t;
void svc_air_stats(svc_air_stats_t *out);
void svc_air_reset_stats(void);

typedef struct {
    uint32_t t_ms;
    uint8_t proto;          /* svc_air_proto_t */
    bool good;
    uint32_t addr;
    int16_t rssi_x2;
} svc_air_frame_t;
#define SVC_AIR_RECENT 8
/* The newest packets first, good or not; how many were copied. */
size_t svc_air_recent(svc_air_frame_t *out, size_t max);

#ifdef __cplusplus
}
#endif
