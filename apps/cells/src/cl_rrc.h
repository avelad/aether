/*
 * The broadcast messages' contents (TS 36.331, TS 38.331; UPER, TS X.691):
 * who a cell belongs to, how it is set up, and the neighbours it announces.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define CL_PLMN_MAX 6
#define CL_NB_MAX   40
#define CL_PCI_MAX  16
#define CL_SI_MAX   12

typedef struct {
    uint16_t mcc;
    uint16_t mnc;
    uint8_t mnc_digits;
    bool five_g; /* 4G: SIB2 says 5G is on offer (upperLayerIndication) */
} cl_plmn_t;

#define CL_IOT 1 /* NB-IoT, where 2 to 5 say 2G to 5G */

/* A frequency the cell announces. */
typedef struct {
    uint8_t tech;       /* 2, 3, 4 or 5; CL_IOT for NB-IoT */
    uint16_t band;      /* its number, or 900 / 1800 / 850 / 1900 for 2G; 0 unknown */
    uint32_t khz;       /* 2G: the lowest of its channels */
    uint32_t khz_top;   /* 2G: the highest; the same as khz otherwise */
    uint8_t channels;   /* 2G: how many */
    bool same;          /* the cell's own frequency */
    uint8_t pci_count;  /* cells it names there */
    uint16_t pci[CL_PCI_MAX];
} cl_nb_t;

/* One scheduled message of SIB1's list. */
typedef struct {
    uint16_t period; /* frames */
    uint32_t sibs;   /* bit n: SIB n */
    bool on_demand;  /* 5G: sent only when asked for */
} cl_si_t;

typedef struct {
    /* SIB1 */
    bool sib1;
    uint8_t plmn_count;
    cl_plmn_t plmn[CL_PLMN_MAX];
    bool has_tac;
    uint32_t tac;
    uint64_t cell_id;
    bool barred;
    uint16_t band;
    uint8_t si_count;
    uint16_t si_window; /* 4G: subframes; 5G: slots */
    cl_si_t si[CL_SI_MAX];
    /* 5G, SIB1 */
    uint16_t point_a;      /* CORESET 0's grid from point A, blocks */
    uint16_t carrier_off;  /* the carrier's first block from point A */
    uint16_t carrier_rb;   /* its width, blocks */
    uint8_t carrier_scs;   /* kHz */
    uint8_t tda[16][2];    /* the PDSCH time list: first symbol, length */
    uint8_t tda_b[16];
    uint8_t osi_sym;       /* the symbol the other messages' search space starts at */
    /* SIB2 */
    bool has_power;
    int8_t ref_power;      /* the reference signal's, dBm */
    uint32_t up_khz;       /* NB-IoT: where things answer it; 0 while not said */
    uint8_t levels;        /* NB-IoT: how many levels of coverage it serves */
    uint32_t sibs;         /* bit n: SIB n has been read */
    uint8_t nb_count;
    cl_nb_t nb[CL_NB_MAX];
} cl_info_t;

/* n bits, one a byte. They fill in what they carry; false when the message
 * does not parse, and then what came before the fault is kept. */
bool cl_rrc_lte_sib1(const uint8_t *b, int n, cl_info_t *o);
bool cl_rrc_lte_si(const uint8_t *b, int n, cl_info_t *o);
bool cl_rrc_nr_sib1(const uint8_t *b, int n, cl_info_t *o);
bool cl_rrc_nr_si(const uint8_t *b, int n, cl_info_t *o);

/* When and how an NB-IoT cell sends its other messages: SIB1-NB's part for the
 * receiver alone. */
#define CL_NB_SI_MAX 8
typedef struct {
    uint8_t count;
    struct {
        uint16_t period; /* frames */
        uint8_t every;   /* a repeat each so many frames of the window */
        uint16_t bits;   /* the block's size */
        uint32_t sibs;   /* bit n: SIB n; SIB2 is in the first, unsaid */
    } si[CL_NB_SI_MAX];
    uint8_t window;    /* frames */
    uint8_t offset;    /* frames the windows start late */
    uint8_t control;   /* in a 4G carrier: symbols of each subframe that are not its own */
    uint8_t map_len;   /* 0, 10 or 40 subframes the map covers */
    uint64_t map;      /* bit n: subframe n may carry data */
} cl_nb_sched_t;
bool cl_rrc_nb_sib1(const uint8_t *b, int n, cl_info_t *o, cl_nb_sched_t *s);
bool cl_rrc_nb_si(const uint8_t *b, int n, cl_info_t *o);

/* Channel numbers to frequencies; 0 for a band this does not know. */
uint32_t cl_earfcn_khz(uint32_t earfcn, uint16_t *band);
uint32_t cl_nrarfcn_khz(uint32_t arfcn);
/* The 4G or 5G band a frequency falls in, by the first that matches; 0 for none. */
uint16_t cl_band_of(uint32_t khz, bool nr);
