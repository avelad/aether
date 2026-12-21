/*
 * A wireless M-Bus frame taken apart, without a screen: the link layer
 * (EN 13757-4), the extended link layer (ELL), the authentication and
 * fragmentation layer (AFL), the transport layer (TPL), security modes 5 and
 * 7 (EN 13757-7) and the data records (EN 13757-3). Techem's Compact V heat
 * meters send their own unencrypted layout, decoded as wmbusmeters' compact5
 * driver does. Pure C, so test/host/test_wmbus.c checks it against telegrams
 * whose values other software already established.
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
#define WM_RECORDS_MAX 16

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
    WM_Q_COUNT,
} wm_quantity_t;

typedef struct {
    wm_quantity_t q;
    double value;       /* in the quantity's unit above */
    uint8_t function;   /* 0 instantaneous, 1 maximum, 2 minimum, 3 during error */
    uint32_t storage;   /* 0 now; 1 and up: earlier values, e.g. a billing date */
    uint16_t minutes;   /* WM_Q_DATETIME: hour * 60 + minute */
} wm_record_t;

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
    uint8_t tpl_ci;       /* 0x72 long, 0x7A short, 0x78 none, 0xA0..0xB7 manufacturer's */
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
    uint8_t data[WM_FRAME_MAX]; /* the frame, decrypted where it could be */

    int records;
    wm_record_t rec[WM_RECORDS_MAX];

    /* Techem Compact V: kWh this billing period and the last one. */
    bool compact5;
    uint32_t c5_current, c5_previous;
} wm_frame_t;

/* Takes the frame apart; key (16 bytes) or NULL. False when it is too short
 * for a link layer; anything past that is described as far as it goes. */
bool wm_frame_parse(const uint8_t *frame, size_t n, const uint8_t *key, wm_frame_t *f);

/* The three letters of a manufacturer code, e.g. "TCH". */
void wm_mfct(uint16_t m, char out[4]);

/* The id as printed on the meter, 8 hex digits from the 4 BCD bytes. */
void wm_id_text(const uint8_t a[6], char out[9]);

/* The meter the data is about: the TPL's address when the frame carries one
 * (a radio converter for a meter), else the link layer's. */
void wm_meter_address(const wm_frame_t *f, uint16_t *m, const uint8_t **a);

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
