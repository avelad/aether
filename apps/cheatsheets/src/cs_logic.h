/*
 * Cheat sheets: the arithmetic behind the sheets that compute
 * (docs/apps/CHEATSHEETS.md). Pure C with no LVGL and no firmware calls, so
 * test/host/test_cheatsheets.c runs it on the host.
 *
 *  - the resistor colour code of IEC 60062, both ways, and the E24 / E96
 *    preferred values of IEC 60063;
 *  - the Wi-Fi channel plans of IEEE 802.11 for 2.4, 5 and 6 GHz at every
 *    channel width a band allows;
 *  - PMR446 channel frequencies and decimal formatting, all in integers.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ----------------------------------------------------- resistor colour code */

enum {
    CS_BLACK, CS_BROWN, CS_RED, CS_ORANGE, CS_YELLOW, CS_GREEN, CS_BLUE, CS_VIOLET, CS_GREY, CS_WHITE,
    CS_GOLD, CS_SILVER,
    CS_COLOURS,
};

typedef enum { CS_ROLE_DIGIT, CS_ROLE_MULT, CS_ROLE_TOL, CS_ROLE_TCR } cs_role_t;

#define CS_BANDS_MAX 6

/* The role of band `pos` (0-based) on a resistor of `n` bands (4, 5 or 6). */
cs_role_t cs_res_role(int n, int pos);

/* Whether `colour` may go on band `pos` of an `n`-band resistor. */
bool cs_res_allowed(int n, int pos, int colour);

/* The value mant * 10^exp ohms, the tolerance in hundredths of a percent
 * (500 = ±5 %) and the temperature coefficient in ppm/K (0 = not coded). */
typedef struct {
    uint32_t mant;
    int exp;
    int tol;
    int ppm;
} cs_res_t;

/* The colours -> the value. False when a colour is not allowed on its band. */
bool cs_res_decode(const int8_t *bands, int n, cs_res_t *out);

/* The decimal text `s` (digits and at most one '.') times 10^unit_exp, as
 * mant * 10^exp with no trailing zeros in mant. False when it has no digit, is
 * zero or has more than 9 significant digits. */
bool cs_res_parse(const char *s, int unit_exp, uint32_t *mant, int *exp);

typedef enum { CS_ENC_OK, CS_ENC_ROUNDED, CS_ENC_RANGE } cs_enc_t;

/* The value -> the digit bands and the multiplier band, written to bands[]
 * (n - 2 digits, then the multiplier: 3 bands for n = 4, 4 for n = 5 and 6).
 * CS_ENC_ROUNDED: the value has more significant digits than the bands carry,
 * so the bands show it rounded. CS_ENC_RANGE: no multiplier colour reaches it
 * (below 0.1 ohm on 4 bands, above 99 Gohm) and bands[] is untouched. */
cs_enc_t cs_res_encode(uint32_t mant, int exp, int n, int8_t *bands);

/* A tolerance colour in hundredths of a percent, a temperature-coefficient
 * colour in ppm/K, or the colour of a tolerance; -1 when there is none. */
int cs_res_tol_of(int colour);
int cs_res_ppm_of(int colour);
int cs_res_tol_colour(int tol);

/* 24 or 96 when the digits of `mant` are a preferred value of E24 or E96
 * (IEC 60063, any decade), else 0. */
int cs_res_series(uint32_t mant);

/* The nearest E24 (series 24) or E96 (series 96) value, by absolute
 * difference; a tie goes to the lower one. */
void cs_res_nearest(uint32_t mant, int exp, int series, uint32_t *out_mant, int *out_exp);

/* The engineering prefix of a value: 0 for ohm, 1 for k, 2 for M, 3 for G. */
int cs_res_prefix(uint32_t mant, int exp);

/* mant * 10^exp expressed in units of 10^unit_exp, as decimal text with no
 * trailing zeros ("4.7", "0.47", "4700"). */
void cs_fmt_scaled(uint64_t mant, int exp, int unit_exp, char *out, size_t out_len);

/* The lowest and highest value of mant * 10^exp ohms at ±tol, as cs_fmt_scaled
 * text in units of 10^unit_exp. */
void cs_res_range(uint32_t mant, int exp, int tol, int unit_exp, char *lo, char *hi, size_t len);

/* ------------------------------------------------------------ Wi-Fi channels */

typedef enum { CS_B24, CS_B5, CS_B6 } cs_band_t;

typedef struct {
    uint16_t ch;      /* the channel number, which is its centre */
    uint16_t lo, hi;  /* the first and the last 20 MHz channel it covers */
    uint16_t f_lo;    /* MHz, the lower edge */
    uint16_t f_hi;    /* MHz, the upper edge */
    bool dfs;         /* overlaps 5250-5350 or 5470-5725 MHz */
    uint8_t set;      /* 320 MHz: 1 or 2, the 320-1 or 320-2 plan; otherwise 0 */
} cs_wifi_ch_t;

#define CS_WIFI_MAX 64

/* Whether the band has channels of that width (20, 40, 80, 160 or 320). */
bool cs_wifi_width_ok(cs_band_t band, int width);

/* The centre frequency in MHz of channel number `ch`. In 6 GHz channel 2 is
 * the exception, at 5935 MHz below channel 1. */
int cs_wifi_centre(cs_band_t band, int ch);

/* The channels of that width in the EU or the US plan, lowest first; 0 when
 * the band has none. The EU plan is 2.4 GHz channels 1-13, 5 GHz up to
 * 5725 MHz and 6 GHz 5945-6425 MHz; the US plan is channels 1-11, the U-NII-1
 * to U-NII-3 5 GHz channels (U-NII-4, 5850-5895 MHz, is not listed) and 6 GHz
 * 5925-7125 MHz, which adds 20 MHz channel 2. */
int cs_wifi_channels(cs_band_t band, int width, bool eu, cs_wifi_ch_t *out, int max);

/* ---------------------------------------------------------------- frequencies */

/* PMR446 channel `n` in Hz: 1-16 on the 12.5 kHz plan (analogue FM and DMR),
 * 1-32 on the 6.25 kHz plan (dPMR). 0 when `n` is out of range. */
uint32_t cs_pmr_hz(int n);
uint32_t cs_dpmr_hz(int n);

/* Hz as MHz with at least 3 decimals and no more than needed: 446006250 gives
 * "446.00625", 446100000 gives "446.100". */
void cs_fmt_mhz(uint32_t hz, char *out, size_t out_len);
