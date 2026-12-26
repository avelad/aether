/*
 * os_rf -- receiving with the board's radios, for apps (API 1.7).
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
 * IQ (API 1.3) is bursts of raw complex baseband, for an app to do its own
 * signal processing: up to 80 MS/s from the co-processor's own receiver,
 * 1850-2700 MHz, at once or at times on its clock; and from 1.7 a continuous
 * 250 kS/s from the LR2021, on any frequency it tunes, for signals up to
 * 200 kHz wide. os_rf_info_t.iq_rate_hz tells them apart: look for the rate.
 * While a session is open on the co-processor it does nothing else -- no Remote ID, no Bluetooth scan -- and it
 * does not open while the Wi-Fi station is on (os_rf_wifi_off()).
 *
 * PULSES is the demodulated signal as the time it spends at each
 * level: OOK carrier on and off, or the FSK tone, as runs of microseconds,
 * the way rtl_433 and Flipper's .sub files take them. The firmware cuts them
 * into bursts behind a squelch and decodes nothing: the app does, for
 * weather stations, tyre sensors or anything else that keys a carrier.
 *
 * LORA (API 1.5) is whole LoRa packets: a sync word, a bandwidth and one or
 * more spreading factors (four at once on the LR2021, one on the SX1262).
 * The radio undoes the modulation and checks the CRC of a packet that has
 * one; what the bytes mean -- LoRaWAN, LoRa-APRS -- is the app's.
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
    OS_RF_CHIP_C6 = 4,     /* the ESP32-C6 co-processor's Wi-Fi receiver: IQ only */
} os_rf_chip_t;

/* Receive modes: bits in os_rf_info_t.modes, one of them in a cfg. */
typedef enum {
    /* `length` bytes after a sync word, as they were on air: the chip checks
     * no CRC and undoes no whitening, Manchester or 3-of-6. */
    OS_RF_PACKET = 1u << 0,
    /* Whole frames of a protocol, checked by the radio or the firmware
     * (os_rf_proto_t). */
    OS_RF_FRAME = 1u << 1,
    /* Bursts of complex baseband samples (API 1.3): OS_RF_REC_IQ. */
    OS_RF_IQ = 1u << 2,
    /* Bursts of level runs: OS_RF_REC_PULSES. A firmware that lists it in
     * os_rf_info_t.modes has it; one that does not returns OS_RF_E_MODE. */
    OS_RF_PULSES = 1u << 3,
    /* LoRa packets (API 1.5): OS_RF_REC_LORA. */
    OS_RF_LORA = 1u << 4,
} os_rf_mode_t;

/* PULSES: what the levels are. Bits (1 << value) in os_rf_info_t.pulse_mods. */
typedef enum {
    OS_RF_PULSE_OOK = 0, /* carrier on (positive runs) and off (negative) */
    OS_RF_PULSE_FSK = 1, /* the upper tone (positive) and the lower (negative) */
} os_rf_pulse_mod_t;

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
#define OS_RF_IQ_RATES_MAX 4
#define OS_RF_LORA_BWS_MAX 10
/* os_rf_cfg_t.iq_gain: the receiver's own AGC, which settles on whatever is
 * strongest in each burst. */
#define OS_RF_IQ_GAIN_AGC 0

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
     * who holds the chip. -1: nothing to claim (the co-processor). */
    int os_chip;

    /* IQ (API 1.3) */
    uint8_t iq_rate_count;
    uint32_t iq_rate_hz[OS_RF_IQ_RATES_MAX]; /* samples a second, fastest first */
    /* How far either side of the centre each rate's filter is flat; past it
     * the response falls and, further out, what is outside folds in. */
    uint32_t iq_flat_hz[OS_RF_IQ_RATES_MAX];
    uint32_t iq_samples_max;   /* in one burst */
    /* Up to this many a session starts at once; more restarts the
     * co-processor first (about 2 s) for the RAM a longer burst needs. */
    uint32_t iq_samples_quick;
    uint8_t iq_gain_max;       /* a fixed gain index 1..this, or OS_RF_IQ_GAIN_AGC */
    uint32_t iq_clock_hz;      /* the clock of os_rf_rec_t.iq_t and iq_period_ticks */

    /* PULSES */
    uint32_t pulse_mods;       /* 1 << os_rf_pulse_mod_t it takes */
    /* The shortest run it tells apart, us: shorter ones are not seen, and
     * every run is a multiple of about this. */
    uint16_t pulse_res_us;

    /* LORA (API 1.5) */
    uint16_t lora_sfs;         /* the spreading factors it has, 1 << SF */
    uint8_t lora_sf_count;     /* how many of them it hears at once */
    uint8_t lora_bw_count;
    uint32_t lora_bw_hz[OS_RF_LORA_BWS_MAX];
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

    uint32_t ring_bytes;    /* the session's buffer; 0 = 64 KiB (IQ: four bursts), at most 1 MiB */

    /* IQ (API 1.3). freq_hz is the centre, to the kHz. */
    uint32_t iq_rate_hz;    /* one of info.iq_rate_hz */
    uint32_t iq_samples;    /* in each burst, 1..info.iq_samples_max */
    /* 0: each burst as soon as the last was read out. Otherwise a burst every
     * this many ticks of info.iq_clock_hz on the co-processor's clock, the
     * first as soon as it can (or at os_rf_iq_at()); a burst whose time has
     * gone by is not taken late but counted in os_rf_rec_t.lost. On the
     * LR2021 the clock counts its own samples, four ticks each, and a period
     * of exactly one burst leaves no sample out between two; there the
     * bursts have the signal's rssi_x2. */
    uint32_t iq_period_ticks;
    uint8_t iq_gain;        /* OS_RF_IQ_GAIN_AGC, or a fixed index 1..info.iq_gain_max */

    /* PULSES. freq_hz is where the carrier is. bw_hz and
     * deviation_hz (FSK) say what the signal needs; a radio takes the nearest
     * setting it has (docs/RADIO.md), and 0 takes its widest. */
    os_rf_pulse_mod_t pulse_mod;
    /* Quiet for this long ends a burst; 0 = 10 ms. 1000..1000000. */
    uint32_t pulse_gap_us;
    /* A burst opens when the signal is this far above the noise floor the
     * session learns, and closes once it has fallen back and stayed quiet
     * for pulse_gap_us; 0 = 8 dB. 1..60. */
    uint8_t pulse_squelch_db;
    /* Runs shorter than this are joined into the one before, as Flipper's
     * receiver does; 0 keeps every run. At most 10000. */
    uint16_t pulse_min_us;
    /* Runs in one record, 16..16384; 0 = 4096. A longer burst goes on in the
     * next record (os_rf_rec_t.pulse_more). */
    uint16_t pulse_max;

    /* LORA (API 1.5). bw_hz is the bandwidth, one of info.lora_bw_hz (0 =
     * 125 kHz), and sync[0] the sync word, with sync_bits 8: 0x34 is
     * LoRaWAN's, 0x12 the private one LoRa-APRS uses. The coding rate is
     * read from each packet's header; packets without a header (implicit
     * mode) are not heard. */
    uint16_t lora_sfs;      /* 1 << SF for each to hear: at most
                             * info.lora_sf_count, no more than 4 apart; at
                             * 500 kHz at most 3, or 2 from SF10 up */
    uint16_t lora_preamble; /* the transmitter's, in symbols; 0 = 8 */
    uint8_t lora_invert_iq; /* 1: what a LoRaWAN gateway sends */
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
    OS_RF_E_RATE,        /* IQ: not one of info.iq_rate_hz */
    OS_RF_E_SAMPLES,     /* IQ: 0, past info.iq_samples_max, or more than the ring holds */
    OS_RF_E_GAIN,        /* IQ: past info.iq_gain_max */
    OS_RF_E_PULSE,       /* PULSES: a gap, squelch, minimum or count out of range */
    OS_RF_E_SF,          /* LORA: none, not on this radio, or too many or too far apart at once */
} os_rf_err_t;

typedef struct os_rf_session os_rf_session_t;

/* Checks cfg at once and returns the first thing wrong; *out is NULL then.
 * The radio is started by the session's task: Meshtastic and background
 * receivers give way first (up to ~2 s), and the first record, STARTED or
 * STOPPED, says how it went. Safe from the LVGL task. */
os_rf_err_t os_rf_open(int index, const os_rf_cfg_t *cfg, os_rf_session_t **out);
/* Another frequency, same everything else: the radio restarts on it. IQ: the
 * next burst is taken on it (a retune costs it about 3 ms). */
os_rf_err_t os_rf_tune(os_rf_session_t *s, uint32_t freq_hz);
/* IQ (API 1.3): the next burst starts when the co-processor's clock reads
 * iq_t, and with iq_period_ticks those after it follow every period from
 * there -- an app that found where a frame starts in one burst lines the
 * next ones up on it. A time ahead is waited for (up to two minutes: the
 * clock wraps every 268 s); one already gone is counted lost. A burst takes
 * about 25-45 ms to read out, so bursts closer together than that are lost
 * too. OS_RF_E_MODE on a session that is not IQ. */
os_rf_err_t os_rf_iq_at(os_rf_session_t *s, uint32_t iq_t);
/* IQ (API 1.6): the Wi-Fi connection is on, so an IQ session does not open
 * (OS_RF_E_BUSY). */
bool os_rf_wifi_on(void);
/* IQ (API 1.6): the Wi-Fi switch, off, for a button that says so: it is the
 * person's own setting, it ends what the network was being used for, and only
 * they turn it on again. A session can be opened at once and waits for the
 * station to leave, about a second. From the LVGL task. */
void os_rf_wifi_off(void);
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
    /* IQ: iq_samples complex samples, int16 I then Q for each, ten bits of
     * range (-512..512), the spectrum the right way up (a carrier above the
     * centre turns positive). Not corrected: the converter's DC offset (tens
     * of counts on V1) and the LO's leak are in it. */
    OS_RF_REC_IQ = 3,
    /* PULSES: one burst, int32 runs in microseconds, positive for carrier on
     * (OOK) or the upper tone (FSK), negative for the other, alternating. It
     * starts with the runs just before the squelch opened (up to 128: the
     * signal's first edges arrive before its strength is read) and ends with
     * the quiet that closed it, at most pulse_gap_us. */
    OS_RF_REC_PULSES = 4,
    /* LORA: a packet's payload, whose CRC was good or that had none
     * (lora_crc). Those whose header or CRC failed are only counted
     * (os_rf_stats_t.bad). */
    OS_RF_REC_LORA = 5,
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

    /* IQ (API 1.3). `lost` counts bursts: not read in time, or whose time
     * had gone by. t_us is when the P4 had it, tens of ms after the air. */
    uint32_t iq_t;          /* the co-processor's clock at the trigger, info.iq_clock_hz */
    uint32_t iq_rate_hz;
    uint8_t iq_gain_min;    /* the gain index over the burst: two that differ */
    uint8_t iq_gain_max;    /* mean the AGC moved during it */
    uint16_t iq_clipped;    /* samples at the converter's limit */

    /* PULSES. rssi_x2 is the strongest reading in the burst; t_us
     * is when its first run ended. `lost` counts bursts the ring had no room
     * for, and runs the radio dropped show as pulse_dropped. */
    int16_t noise_x2;       /* the learned floor when it opened, half-dBm */
    uint8_t pulse_more;     /* 1: the burst goes on in the next record */
    uint32_t pulse_dropped; /* runs the radio could not hand over in time, this session */

    /* LORA (API 1.5). rssi_x2 is the signal's own strength, which is below
     * the noise when the SNR is negative; t_us is when the packet ended. */
    int8_t snr_x4;          /* quarter-dB */
    uint8_t lora_sf;        /* the spreading factor it came in */
    uint8_t lora_cr;        /* 5..8: coding rate 4/5..4/8; 0: not known */
    /* 0: it had no CRC; 1: it had one, and it was good; 2: not known which.
     * The LR2021 keeps both this and the coding rate from one packet to the
     * next, so once it has received several kinds it can no longer say. */
    uint8_t lora_crc;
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
    uint32_t bad;           /* LORA (API 1.5): packets whose header or CRC failed */
} os_rf_stats_t;

void os_rf_stats(os_rf_session_t *s, os_rf_stats_t *st);

#ifdef __cplusplus
}
#endif
