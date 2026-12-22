/*
 * A wireless M-Bus frame taken apart, without a screen: the link layer
 * (EN 13757-4), the extended link layer (ELL), the authentication and
 * fragmentation layer (AFL), the transport layer (TPL), security modes 5 and
 * 7 (EN 13757-7) and the data records (EN 13757-3). Meters that send their
 * manufacturer's own layout (Techem, Apator, Diehl, Qundis, BMETERS, GWF,
 * Zenner, BFW) are decoded as wmbusmeters' drivers for them do. Pure C, so
 * test/host/test_wmbus.c checks it against telegrams whose values other
 * software already established.
 *
 * A frame comes as os_rf.h hands it over: from the C field, without L and
 * the block CRCs.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WM_FRAME_MAX   256
#define WM_DATA_MAX    512 /* a frame, or a compact one with its headers put back */
#define WM_RECORDS_MAX 96
#define WM_STATUS_MAX  256

typedef enum {
    WM_PLAIN,       /* readable: no encryption, or none needed */
    WM_ENCRYPTED,   /* encrypted and no key for it */
    WM_DECRYPTED,   /* encrypted, and the key opened it (2F 2F checked) */
    WM_BAD_KEY,     /* a key was tried and the check failed */
    WM_UNSUPPORTED, /* encrypted with a mode this app does not open */
} wm_sec_state_t;

typedef enum {
    WM_Q_NONE,
    WM_Q_ENERGY,      /* Wh */
    WM_Q_VOLUME,      /* m3 */
    WM_Q_MASS,        /* kg */
    WM_Q_POWER,       /* W */
    WM_Q_FLOW,        /* m3/h */
    WM_Q_FLOW_TEMP,   /* degrees C */
    WM_Q_RETURN_TEMP, /* degrees C */
    WM_Q_TEMP_DIFF,   /* K */
    WM_Q_EXT_TEMP,    /* degrees C */
    WM_Q_PRESSURE,    /* bar */
    WM_Q_HCA,         /* heat cost allocator units */
    WM_Q_DATE,        /* value = year * 10000 + month * 100 + day */
    WM_Q_DATETIME,    /* value = date, minutes in `minutes` */
    WM_Q_VOLTAGE,     /* V */
    WM_Q_YEARS,       /* years, e.g. a battery's left */
    WM_Q_DAYS,        /* days */
    WM_Q_SECONDS,     /* s */
    WM_Q_HOURS,       /* h */
    WM_Q_CURRENT,     /* A */
    WM_Q_FREQUENCY,   /* Hz */
    WM_Q_HUMIDITY,    /* % relative */
    WM_Q_REACTIVE_ENERGY, /* varh */
    WM_Q_APPARENT_ENERGY, /* VAh */
    WM_Q_REACTIVE_POWER,  /* var */
    WM_Q_APPARENT_POWER,  /* VA */
    WM_Q_FACTOR,      /* a power factor */
    WM_Q_COUNTER,     /* pulses or events */
    WM_Q_COUNT,
} wm_quantity_t;

/* What a value is, where the quantity and storage do not say it: the
 * manufacturers' layouts carry values EN 13757-3 has no code for. */
typedef enum {
    WM_TAG_NONE,
    WM_TAG_TARGET,     /* at the last billing date (a value), or that date */
    WM_TAG_MONTHS_AGO, /* at the end of the month n months back */
    WM_TAG_YEARS_AGO,  /* at the billing date n years back */
    WM_TAG_MONTH,      /* in calendar month n (1 January .. 12) */
    WM_TAG_BACKFLOW,   /* volume that flowed backwards */
    WM_TAG_LEAK,       /* the date a leak was detected */
    WM_TAG_TAMPER,     /* the date tampering (a broken seal, a magnet) was detected */
    WM_TAG_SEASON,     /* the date the heating season began */
    WM_TAG_BATTERY,    /* the battery: years left, or its voltage */
    WM_TAG_TX_PERIOD,  /* how often the meter sends */
    WM_TAG_OPERATING,  /* how long the meter has worked */
    WM_TAG_TOTAL,      /* since the meter was installed, where the plain value is a period's */
    WM_TAG_ON,         /* how long the meter has been on */
    WM_TAG_ALARM,      /* alarms: how many, or the last one's date */
    WM_TAG_REMOVED,    /* removals, the same */
    WM_TAG_TEST,       /* tests by its button, the same */
    WM_TAG_PERIOD,     /* used between the date before and its own, not a reading */
    WM_TAG_INPUT,      /* at the meter's input n */
    WM_TAG_COUNT,
} wm_tag_t;

/* Which of a quantity's values it is, as many as apply. */
enum {
    WM_MOD_REVERSE = 0x01,    /* the other way: exported energy, water flowing back */
    WM_MOD_NET = 0x02,        /* import less export */
    WM_MOD_RESETTABLE = 0x04, /* a counter the user can reset */
    WM_MOD_PARTIAL = 0x08,    /* a partial counter */
    WM_MOD_COOLING = 0x10,    /* of cold, on a meter of both */
    WM_MOD_AVERAGE = 0x20,
    WM_MOD_MAX = 0x40,
    WM_MOD_BASE = 0x80,       /* gas at base conditions */
};

/* The phase of an electricity meter's value: 1 to 3, or one of these. */
enum {
    WM_PHASE_N = 4, /* the neutral wire */
    WM_PHASE_L1L2,  /* between two phases */
    WM_PHASE_L2L3,
    WM_PHASE_L3L1,
};

typedef struct {
    double value;       /* in the quantity's unit above */
    uint32_t storage;   /* 0 now; 1 and up: earlier values, e.g. a billing date */
    uint16_t minutes;   /* WM_Q_DATETIME: hour * 60 + minute */
    uint8_t q;          /* wm_quantity_t */
    uint8_t function;   /* 0 instantaneous, 1 maximum, 2 minimum, 3 during error */
    uint8_t tag;        /* wm_tag_t */
    uint8_t n;          /* WM_TAG_MONTHS_AGO, _YEARS_AGO, _MONTH, _INPUT: which */
    uint8_t mods;       /* WM_MOD_ flags */
    uint8_t phase;      /* 0: all, or not said */
    uint8_t tariff;     /* 0: all, or not said */
    uint8_t subunit;    /* 0: the meter itself */
} wm_record_t;

/* The manufacturers' layouts besides Techem's, each named for the
 * wmbusmeters driver that reads it the same way. */
typedef enum {
    WM_L_NONE,
    WM_L_APATOR08,     /* Apator AT-WMBUS-08: litres x 3 */
    WM_L_APATOR162,    /* Apator AT-WMBUS-16-2: tagged fields after DIF 0F */
    WM_L_APATOR172,    /* Apator AT-WMBUS-17-2: m3 x 3 */
    WM_L_EITN,         /* Apator E-ITN 30: heat cost allocator */
    WM_L_EITN40,       /* Apator E-ITN 40: heat cost allocator with months */
    WM_L_NA1,          /* Apator NA-1: AES, with the key or the factory one */
    WM_L_BFW240,       /* BFW 240 Radio: heat cost allocator */
    WM_L_FMRADIO4,     /* Techem FM Radio 4: water meter */
    WM_L_GWF,          /* GWF water meters: status after DIF 0F */
    WM_L_HYDROCLIMA2,  /* BMETERS Hydroclima v2: after DIF 0F */
    WM_L_HYDROCLIMA34, /* BMETERS Hydroclima v3/v4: scrambled words */
    WM_L_HYDRODIGIT,   /* BMETERS Hydrodigit: after DIF 0F */
    WM_L_IZAR,         /* Diehl Izar: PRIOS, LFSR-scrambled */
    WM_L_MINOMESS,     /* Zenner Minomess: OMS, its target in binary */
    WM_L_QCALORIC,     /* Qundis Q caloric: walk-by data set */
    WM_L_QHEAT,        /* Qundis Q heat: walk-by data set */
    WM_L_QWATER,       /* Qundis Q water: walk-by data set */
    WM_L_QHEAT55US,    /* Landis+Gyr Qheat 5.5 US: error flags after DIF 0F */
    WM_L_RFMTX1,       /* BMETERS RFM-TX1: scrambled BCD */
    WM_L_ZENNER0B,     /* Zenner 0B: after DIF 0F */
    WM_L_COUNT,
} wm_layout_t;

/* Techem's own layouts (CI A0..B7), each named for the wmbusmeters driver
 * that reads it the same way (drivers/src/<driver>.xmq). */
typedef enum {
    WM_TCH_NONE,
    WM_TCH_COMPACT5, /* Compact V heat meter: kWh */
    WM_TCH_VARIO451, /* Vario 4 heat meter: kWh, sent in 1/1000 GJ */
    WM_TCH_FHKV3,    /* FHKV data III heat cost allocator: units, two temperatures */
    WM_TCH_MKRADIO3, /* MK Radio 3 water meter: m3, with the period's dates */
    WM_TCH_MKRADIO4, /* MK Radio 4 water meter: m3 */
    WM_TCH_MKRADIO3A, /* MK Radio 3a water meter: the meter's total, m3 */
    WM_TCH_TSD2,     /* smoke detector: its status */
} wm_tch_model_t;

/* What a Techem layout carries. Dates are year * 10000 + month * 100 + day,
 * 0 when the frame carries none. */
typedef struct {
    wm_tch_model_t model;
    bool has_periods;   /* current and previous are set */
    bool has_total;     /* total is set */
    double current;     /* this billing period: kWh, units or m3 */
    double previous;    /* the last billing period */
    double total;       /* compact5, vario451, mkradio3/4: previous + current; mkradio3a: the meter's */
    uint32_t prev_date; /* the last period's end */
    uint32_t curr_date; /* the date of the current value */
    bool has_temps;
    double t_room, t_radiator; /* degrees C */
    uint8_t status;     /* TSD2: 0x00 no alarm, 0x01 smoke, 0x80 defect */
} wm_tch_t;

typedef struct {
    /* Link layer. */
    uint8_t c;
    uint16_t m;           /* manufacturer, as sent (little-endian) */
    uint8_t a[6];         /* id (4 bytes, BCD, little-endian), version, type */
    uint8_t ci;           /* the first CI after the link layer */

    /* Extended link layer. */
    bool ell;
    uint8_t ell_ci, ell_cc, ell_acc;

    /* Authentication and fragmentation layer. */
    bool afl;
    uint16_t afl_fc;
    uint8_t afl_mcl;
    bool afl_has_mcr;
    uint8_t afl_mcr[4];   /* the message counter, little-endian */
    uint8_t afl_mac_len;
    uint8_t afl_mac[16];

    /* Transport layer. */
    uint8_t tpl_ci;       /* 0x72 long, 0x7A short, 0x78 none (compact: 0x73, 0x7B, 0x79), 0xA0..0xB7 manufacturer's */
    size_t tpl_at;        /* where the TPL CI is in the frame */
    bool tpl_long;        /* carries the meter's own address */
    uint16_t tpl_m;
    uint8_t tpl_a[6];
    uint8_t acc, sts;
    uint16_t cfg;
    uint8_t cfg_ext;
    uint8_t sec_mode;     /* 0 none, 5 AES-CBC with IV, 7 AES-CBC with derived key, other: as sent */
    uint8_t enc_blocks;   /* blocks encrypted, 0: all that follow */

    /* What came of it. */
    wm_sec_state_t sec;
    bool mac_ok;          /* mode 7: the AFL MAC matched under the key */
    size_t data_at;       /* the application data, in data[] */
    size_t data_len;
    size_t enc_end;       /* where plain records follow the encrypted ones, 0: nowhere */
    uint8_t data[WM_DATA_MAX]; /* the frame, decrypted where it could be */
    bool compact_unread;  /* a compact frame, and the headers of its records are not known yet */

    int records;
    wm_record_t rec[WM_RECORDS_MAX];

    /* A Techem layout, when the frame is one this app reads. */
    wm_tch_t tch;

    /* Another manufacturer's layout, when the frame is one this app reads;
     * its values are in rec[] with the records. */
    uint8_t layout;       /* wm_layout_t, WM_L_NONE when none was read */
    char status[WM_STATUS_MAX]; /* the meter's flags as wmbusmeters names them, "OK", or "" when it says none */

    /* Diehl's PRIOS frames carry the meter's number in a different order. */
    bool addr_own;
    uint16_t addr_m;
    uint8_t addr[6];

    /* What the record walk found for the layouts. */
    size_t mfct_at, mfct_len; /* after DIF 0F: the manufacturer's data */
    size_t wbds_at, wbds_len; /* 0D FF 5F: Qundis's walk-by data set */
    bool has_err;             /* VIF FD 17: error flags */
    uint32_t err;
    bool has_eid;             /* 07 79: the enhanced identification */
    uint8_t eid[8];
} wm_frame_t;

/* Takes the frame apart; key (16 bytes) or NULL. False when it is too short
 * for a link layer; anything past that is described as far as it goes. */
bool wm_frame_parse(const uint8_t *frame, size_t n, const uint8_t *key, wm_frame_t *f);

/* The three letters of a manufacturer code, e.g. "TCH". */
void wm_mfct(uint16_t m, char out[4]);

/* The id as printed on the meter, 8 hex digits from the 4 BCD bytes. */
void wm_id_text(const uint8_t a[6], char out[9]);

/* The meter the data is about: the TPL's address when the frame carries one
 * (a radio converter for a meter), Diehl's order for a PRIOS frame, else the
 * link layer's. */
void wm_meter_address(const wm_frame_t *f, uint16_t *m, const uint8_t **a);

/* The model, for the meters this app names by their manufacturer, version
 * and type (as wmbusmeters detects them), e.g. "Compact V"; NULL when it
 * does not know it. */
const char *wm_model(uint16_t m, uint8_t version, uint8_t type);

/* EN 13757-3's device types (and Techem's own), coarsely. */
typedef enum {
    WM_MEDIUM_OTHER,
    WM_MEDIUM_ELECTRICITY,
    WM_MEDIUM_GAS,
    WM_MEDIUM_HEAT,
    WM_MEDIUM_WARM_WATER,
    WM_MEDIUM_WATER,
    WM_MEDIUM_HCA,
    WM_MEDIUM_COOLING,
    WM_MEDIUM_SMOKE,
    WM_MEDIUM_CONVERTER,
    WM_MEDIUM_REPEATER,
    WM_MEDIUM_SENSOR,
    WM_MEDIUM_COUNT,
} wm_medium_t;

wm_medium_t wm_medium(uint16_t m, uint8_t type);

/* The medium of the meter the frame is about: by its type, or by its model
 * where the type says something else (Apator sends 0x03 for water). */
wm_medium_t wm_frame_medium(const wm_frame_t *f);

/* The keys file: one key a line, "<id> <32 hex digits> [label]"; '#' starts
 * a comment. Returns the keys read, at most max. */
typedef struct {
    uint8_t id[4];        /* as in the frame: little-endian BCD */
    uint8_t key[16];
    char label[32];
} wm_key_t;

int wm_keys_parse(const char *text, wm_key_t *keys, int max);

#ifdef __cplusplus
}
#endif
