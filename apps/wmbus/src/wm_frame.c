/*
 * A wM-Bus frame taken apart (wm_frame.h). The layer order and the security
 * modes follow EN 13757-4/-7 as wmbusmeters reads them (src/wmbus.cc,
 * src/wmbus_utils.cc): ELL, then AFL, then the TPL; mode 5 decrypts with an
 * IV of the address and the access number, mode 7 with a key derived by
 * AES-CMAC from the message counter and the address, and an IV of zeros; the
 * ELL's own AES-CTR is checked by its payload CRC.
 */
#include "wm_frame.h"

#include <string.h>

#include "wm_aes.h"
#include "wm_compact.h"
#include "wm_layout.h"
#include "wm_records.h"

#define MFCT(a, b, c) ((uint16_t)((((a) - 64) << 10) | (((b) - 64) << 5) | ((c) - 64)))

void wm_mfct(uint16_t m, char out[4])
{
    out[0] = (char)('@' + ((m >> 10) & 0x1F));
    out[1] = (char)('@' + ((m >> 5) & 0x1F));
    out[2] = (char)('@' + (m & 0x1F));
    out[3] = '\0';
}

void wm_id_text(const uint8_t a[6], char out[9])
{
    static const char hex[] = "0123456789ABCDEF";
    for (int i = 0; i < 4; i++) {
        out[2 * i] = hex[a[3 - i] >> 4];
        out[2 * i + 1] = hex[a[3 - i] & 0xF];
    }
    out[8] = '\0';
}

void wm_meter_address(const wm_frame_t *f, uint16_t *m, const uint8_t **a)
{
    if (f->tpl_long) {
        *m = f->tpl_m;
        *a = f->tpl_a;
    } else if (f->addr_own) {
        *m = f->addr_m;
        *a = f->addr;
    } else {
        *m = f->m;
        *a = f->a;
    }
}

wm_medium_t wm_medium(uint16_t m, uint8_t type)
{
    if (m == MFCT('T', 'C', 'H')) {
        switch (type) {
        case 0x43:
        case 0xC3: return WM_MEDIUM_HEAT;
        case 0x62: return WM_MEDIUM_WARM_WATER;
        case 0x72: return WM_MEDIUM_WATER;
        case 0x80: return WM_MEDIUM_HCA;
        case 0xF0: return WM_MEDIUM_SMOKE;
        default: break;
        }
    }
    switch (type) {
    case 0x02: return WM_MEDIUM_ELECTRICITY;
    case 0x03: return WM_MEDIUM_GAS;
    case 0x04:
    case 0x0C:
    case 0x0D: return WM_MEDIUM_HEAT;
    case 0x06:
    case 0x15: return WM_MEDIUM_WARM_WATER;
    case 0x07:
    case 0x16:
    case 0x17:
    case 0x28: return WM_MEDIUM_WATER;
    case 0x08: return WM_MEDIUM_HCA;
    case 0x0A:
    case 0x0B: return WM_MEDIUM_COOLING;
    case 0x1A: return WM_MEDIUM_SMOKE;
    case 0x1B:
    case 0x18:
    case 0x2A: return WM_MEDIUM_SENSOR;
    case 0x36:
    case 0x37: return WM_MEDIUM_CONVERTER;
    case 0x32:
    case 0x33: return WM_MEDIUM_REPEATER;
    default: return WM_MEDIUM_OTHER;
    }
}

/* ------------------------------------------------------------------ layers */

/* ------------------------------------------------------------------ models */

/* The models with a layout of their own, and Techem's, by (manufacturer,
 * version, type) as wmbusmeters detects them (drivers/src/<driver>.xmq). A
 * Techem one with a layout decodes below, the other manufacturers' in
 * wm_layout.c; Techem's rest send OMS records, read like any other meter's.
 * Every other driver's are in wm_drivers.inc. */
static const struct {
    uint16_t m;
    uint8_t version, type;
    wm_tch_model_t tch;
    const char *name;          /* NULL: the driver covers meters of several names */
    wm_layout_t layout;
    wm_medium_t medium;        /* WM_MEDIUM_OTHER: the type says it */
} MODELS[] = {
    {MFCT('T', 'C', 'H'), 0x45, 0x04, WM_TCH_COMPACT5, "Compact V", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x45, 0xC3, WM_TCH_COMPACT5, "Compact V", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x22, 0x43, WM_TCH_COMPACT5, "Compact V", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x45, 0x43, WM_TCH_COMPACT5, "Compact V", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x39, 0x43, WM_TCH_COMPACT5, "Compact V", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x27, 0x04, WM_TCH_VARIO451, "Vario 4.5.1", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x27, 0xC3, WM_TCH_VARIO451, "Vario 4.5.1", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x17, 0x04, WM_TCH_NONE, "Vario 4.5.1 MID", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x28, 0x04, WM_TCH_NONE, "Vario 4.1.1", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x69, 0x80, WM_TCH_FHKV3, "FHKV data III", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x94, 0x80, WM_TCH_FHKV3, "FHKV data III", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x69, 0x08, WM_TCH_NONE, "FHKV data IV", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x6A, 0x08, WM_TCH_NONE, "FHKV data IV", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x94, 0x08, WM_TCH_NONE, "FHKV data IV", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x74, 0x62, WM_TCH_MKRADIO3, "MK Radio 3", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x74, 0x72, WM_TCH_MKRADIO3, "MK Radio 3", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x50, 0x72, WM_TCH_MKRADIO3A, "MK Radio 3a", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x95, 0x62, WM_TCH_MKRADIO4, "MK Radio 4", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x70, 0x62, WM_TCH_MKRADIO4, "MK Radio 4", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x95, 0x72, WM_TCH_MKRADIO4, "MK Radio 4", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x70, 0x72, WM_TCH_MKRADIO4, "MK Radio 4", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('H', 'Y', 'D'), 0xFE, 0x06, WM_TCH_NONE, "MK Radio 4a", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x76, 0xF0, WM_TCH_TSD2, "TSD2", WM_L_NONE, WM_MEDIUM_OTHER},
    {MFCT('A', 'P', 'T'), 0x03, 0x03, WM_TCH_NONE, "AT-WMBUS-08", WM_L_APATOR08, WM_MEDIUM_WATER},
    {MFCT('A', 'P', 'T'), 0x0F, 0x0F, WM_TCH_NONE, "AT-WMBUS-08", WM_L_APATOR08, WM_MEDIUM_WATER},
    {MFCT('A', 'P', 'A'), 0x05, 0x06, WM_TCH_NONE, "AT-WMBUS-16-2", WM_L_APATOR162, WM_MEDIUM_OTHER},
    {MFCT('A', 'P', 'A'), 0x05, 0x07, WM_TCH_NONE, "AT-WMBUS-16-2", WM_L_APATOR162, WM_MEDIUM_OTHER},
    {MFCT('A', 'P', 'T'), 0x04, 0x11, WM_TCH_NONE, "AT-WMBUS-17-2", WM_L_APATOR172, WM_MEDIUM_WATER},
    {MFCT('A', 'P', 'A'), 0x04, 0x08, WM_TCH_NONE, "E-ITN 30", WM_L_EITN, WM_MEDIUM_OTHER},
    {MFCT('A', 'P', 'T'), 0x04, 0x08, WM_TCH_NONE, "E-ITN 30", WM_L_EITN, WM_MEDIUM_OTHER},
    {MFCT('A', 'P', 'A'), 0x09, 0x08, WM_TCH_NONE, "E-ITN 40", WM_L_EITN40, WM_MEDIUM_OTHER},
    {MFCT('A', 'P', 'A'), 0x0A, 0x08, WM_TCH_NONE, "E-ITN 40", WM_L_EITN40, WM_MEDIUM_OTHER},
    {MFCT('A', 'P', 'A'), 0x0D, 0x08, WM_TCH_NONE, "E-ITN 40", WM_L_EITN40, WM_MEDIUM_OTHER},
    {MFCT('A', 'P', 'A'), 0x0E, 0x08, WM_TCH_NONE, "E-ITN 40", WM_L_EITN40, WM_MEDIUM_OTHER},
    {MFCT('A', 'P', 'T'), 0x09, 0x08, WM_TCH_NONE, "E-ITN 40", WM_L_EITN40, WM_MEDIUM_OTHER},
    {MFCT('A', 'P', 'T'), 0x0A, 0x08, WM_TCH_NONE, "E-ITN 40", WM_L_EITN40, WM_MEDIUM_OTHER},
    {MFCT('A', 'P', 'T'), 0x0D, 0x08, WM_TCH_NONE, "E-ITN 40", WM_L_EITN40, WM_MEDIUM_OTHER},
    {MFCT('A', 'P', 'T'), 0x0E, 0x08, WM_TCH_NONE, "E-ITN 40", WM_L_EITN40, WM_MEDIUM_OTHER},
    {MFCT('A', 'P', 'A'), 0x14, 0x07, WM_TCH_NONE, "NA-1", WM_L_NA1, WM_MEDIUM_OTHER},
    {MFCT('B', 'F', 'W'), 0x02, 0x08, WM_TCH_NONE, "240 Radio", WM_L_BFW240, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x52, 0x62, WM_TCH_NONE, "FM Radio 4", WM_L_FMRADIO4, WM_MEDIUM_OTHER},
    {MFCT('T', 'C', 'H'), 0x52, 0x72, WM_TCH_NONE, "FM Radio 4", WM_L_FMRADIO4, WM_MEDIUM_OTHER},
    {MFCT('G', 'W', 'F'), 0x01, 0x0E, WM_TCH_NONE, NULL, WM_L_GWF, WM_MEDIUM_WATER},
    {MFCT('G', 'W', 'F'), 0x3C, 0x07, WM_TCH_NONE, NULL, WM_L_GWF, WM_MEDIUM_OTHER},
    {MFCT('B', 'M', 'P'), 0x53, 0x08, WM_TCH_NONE, "Hydroclima", WM_L_HYDROCLIMA2, WM_MEDIUM_OTHER},
    {MFCT('B', 'M', 'P'), 0x85, 0x08, WM_TCH_NONE, "Hydroclima", WM_L_HYDROCLIMA2, WM_MEDIUM_OTHER},
    {MFCT('B', 'M', 'P'), 0x34, 0x08, WM_TCH_NONE, "Hydroclima", WM_L_HYDROCLIMA34, WM_MEDIUM_OTHER},
    {MFCT('B', 'M', 'T'), 0x13, 0x06, WM_TCH_NONE, "Hydrodigit", WM_L_HYDRODIGIT, WM_MEDIUM_OTHER},
    {MFCT('B', 'M', 'T'), 0x17, 0x06, WM_TCH_NONE, "Hydrodigit", WM_L_HYDRODIGIT, WM_MEDIUM_OTHER},
    {MFCT('B', 'M', 'T'), 0x13, 0x07, WM_TCH_NONE, "Hydrodigit", WM_L_HYDRODIGIT, WM_MEDIUM_OTHER},
    {MFCT('B', 'M', 'T'), 0x15, 0x07, WM_TCH_NONE, "Hydrodigit", WM_L_HYDRODIGIT, WM_MEDIUM_OTHER},
    {MFCT('B', 'M', 'T'), 0x17, 0x07, WM_TCH_NONE, "Hydrodigit", WM_L_HYDRODIGIT, WM_MEDIUM_OTHER},
    {MFCT('H', 'Y', 'D'), 0x85, 0x07, WM_TCH_NONE, "Izar", WM_L_IZAR, WM_MEDIUM_OTHER},
    {MFCT('H', 'Y', 'D'), 0x86, 0x07, WM_TCH_NONE, "Izar", WM_L_IZAR, WM_MEDIUM_OTHER},
    {MFCT('D', 'M', 'E'), 0x78, 0x07, WM_TCH_NONE, "Izar", WM_L_IZAR, WM_MEDIUM_OTHER},
    {MFCT('D', 'M', 'E'), 0x78, 0x06, WM_TCH_NONE, "Izar", WM_L_IZAR, WM_MEDIUM_OTHER},
    {MFCT('S', 'A', 'P'), 0x00, 0x07, WM_TCH_NONE, "Izar", WM_L_IZAR, WM_MEDIUM_OTHER},
    {MFCT('Z', 'R', 'I'), 0x00, 0x07, WM_TCH_NONE, "Minomess", WM_L_MINOMESS, WM_MEDIUM_OTHER},
    {MFCT('Z', 'R', 'I'), 0x00, 0x16, WM_TCH_NONE, "Minomess", WM_L_MINOMESS, WM_MEDIUM_OTHER},
    {MFCT('Z', 'R', 'I'), 0x01, 0x16, WM_TCH_NONE, "Minomess", WM_L_MINOMESS, WM_MEDIUM_OTHER},
    {MFCT('Z', 'R', 'I'), 0x01, 0x06, WM_TCH_NONE, "Minomess", WM_L_MINOMESS, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x34, 0x08, WM_TCH_NONE, "Q caloric", WM_L_QCALORIC, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x2C, 0x08, WM_TCH_NONE, "Q caloric", WM_L_QCALORIC, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x33, 0x08, WM_TCH_NONE, "Q caloric", WM_L_QCALORIC, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x35, 0x08, WM_TCH_NONE, "Q caloric", WM_L_QCALORIC, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x35, 0x08, WM_TCH_NONE, "Q caloric", WM_L_QCALORIC, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x34, 0x08, WM_TCH_NONE, "Q caloric", WM_L_QCALORIC, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x36, 0x08, WM_TCH_NONE, "Q caloric", WM_L_QCALORIC, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x3A, 0x08, WM_TCH_NONE, "Q caloric", WM_L_QCALORIC, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x18, 0x08, WM_TCH_NONE, "Q caloric", WM_L_QCALORIC, WM_MEDIUM_OTHER},
    {MFCT('Z', 'R', 'I'), 0xFD, 0x08, WM_TCH_NONE, "Q caloric", WM_L_QCALORIC, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x23, 0x04, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x3F, 0x04, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x23, 0x0C, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x1A, 0x0C, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x23, 0x37, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_HEAT},
    {MFCT('Q', 'D', 'S'), 0x3C, 0x04, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x3C, 0x37, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_HEAT},
    {MFCT('Q', 'D', 'S'), 0x3E, 0x04, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x3E, 0x37, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_HEAT},
    {MFCT('Q', 'D', 'S'), 0x46, 0x04, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x46, 0x37, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_HEAT},
    {MFCT('Q', 'D', 'S'), 0x47, 0x04, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x47, 0x37, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_HEAT},
    {MFCT('Q', 'D', 'S'), 0x48, 0x04, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x48, 0x37, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_HEAT},
    {MFCT('Q', 'D', 'S'), 0x3F, 0x37, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_HEAT},
    {MFCT('Q', 'D', 'S'), 0x48, 0x0C, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x23, 0x04, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x23, 0x37, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_HEAT},
    {MFCT('L', 'S', 'E'), 0x3E, 0x04, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x3E, 0x37, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_HEAT},
    {MFCT('L', 'S', 'E'), 0x46, 0x04, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x46, 0x37, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_HEAT},
    {MFCT('L', 'S', 'E'), 0x47, 0x04, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x47, 0x37, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_HEAT},
    {MFCT('L', 'S', 'E'), 0x48, 0x04, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x48, 0x37, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_HEAT},
    {MFCT('L', 'S', 'E'), 0x1A, 0x04, WM_TCH_NONE, "Q heat", WM_L_QHEAT, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x33, 0x37, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_WATER},
    {MFCT('Q', 'D', 'S'), 0x33, 0x06, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x35, 0x06, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x35, 0x07, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x35, 0x37, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_WATER},
    {MFCT('Q', 'D', 'S'), 0x16, 0x06, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x16, 0x07, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x17, 0x06, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x17, 0x07, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x18, 0x06, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x18, 0x07, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x19, 0x06, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x19, 0x07, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x1A, 0x06, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x1A, 0x07, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x1D, 0x06, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x1D, 0x07, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x36, 0x06, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('Q', 'D', 'S'), 0x36, 0x07, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x19, 0x07, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x1A, 0x06, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x1A, 0x07, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x1D, 0x06, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x1D, 0x07, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x33, 0x37, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_WATER},
    {MFCT('L', 'S', 'E'), 0x35, 0x37, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_WATER},
    {MFCT('L', 'S', 'E'), 0x36, 0x06, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('L', 'S', 'E'), 0x36, 0x07, WM_TCH_NONE, "Q water", WM_L_QWATER, WM_MEDIUM_OTHER},
    {MFCT('L', 'U', 'G'), 0x07, 0x04, WM_TCH_NONE, "Qheat 5.5 US", WM_L_QHEAT55US, WM_MEDIUM_OTHER},
    {MFCT('L', 'U', 'G'), 0x0A, 0x04, WM_TCH_NONE, "Qheat 5.5 US", WM_L_QHEAT55US, WM_MEDIUM_OTHER},
    {MFCT('B', 'M', 'T'), 0x05, 0x07, WM_TCH_NONE, "RFM-TX1", WM_L_RFMTX1, WM_MEDIUM_OTHER},
    {MFCT('Z', 'R', 'I'), 0x0B, 0x16, WM_TCH_NONE, NULL, WM_L_ZENNER0B, WM_MEDIUM_OTHER},
};

static int model_at(uint16_t m, uint8_t version, uint8_t type)
{
    m &= 0x7FFF; /* three letters of five bits: some meters set the top one too */
    for (size_t i = 0; i < sizeof MODELS / sizeof *MODELS; i++) {
        if (MODELS[i].m == m && MODELS[i].version == version && MODELS[i].type == type) {
            return (int)i;
        }
    }
    return -1;
}

const char *wm_model(uint16_t m, uint8_t version, uint8_t type)
{
    const int i = model_at(m, version, type);
    const char *name = i < 0 ? NULL : MODELS[i].name;
    if (i < 0) {
        (void)wm_oms_driver(m, version, type, &name, NULL);
    }
    return name;
}

wm_medium_t wm_frame_medium(const wm_frame_t *f)
{
    uint16_t m;
    const uint8_t *a;
    wm_meter_address(f, &m, &a);
    const int i = model_at(m, a[4], a[5]);
    wm_medium_t medium = i >= 0 ? MODELS[i].medium : WM_MEDIUM_OTHER;
    if (i < 0) {
        (void)wm_oms_driver(m, a[4], a[5], NULL, &medium);
    }
    return medium != WM_MEDIUM_OTHER ? medium : wm_medium(m, a[5]);
}

/* ------------------------------------------------------------------ Techem */

static uint32_t le16(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8);
}

static uint32_t le24(const uint8_t *b)
{
    return le16(b) | ((uint32_t)b[2] << 16);
}

static uint32_t ymd(uint32_t year, uint32_t month, uint32_t day)
{
    if (day < 1 || day > 31 || month < 1 || month > 12) {
        return 0;
    }
    return year * 10000 + month * 100 + day;
}

/* Techem's packing of the last period's end: day in bits 0-4, month in 5-8,
 * years since 2000 from bit 9. */
static uint32_t tch_date(uint32_t w)
{
    return ymd(2000 + (w >> 9), (w >> 5) & 0x0F, w & 0x1F);
}

/* The current value's date: day in bits 4-8, month in 9-12, and no year: it
 * is the last period's, or the next one when the month and day are not past
 * it. fhkvdataiii reads a day 0 as 1 and a month 0 as 12; mkradio3 does not. */
static uint32_t tch_curr_date(uint32_t w, uint32_t prev_w, bool zero_fix)
{
    uint32_t day = (w >> 4) & 0x1F;
    uint32_t month = (w >> 9) & 0x0F;
    if (zero_fix) {
        day += day == 0;
        month += month == 0 ? 12 : 0;
    }
    const uint32_t prev_day = prev_w & 0x1F;
    const uint32_t prev_month = (prev_w >> 5) & 0x0F;
    const uint32_t year = 2000 + (prev_w >> 9) +
                          (month < prev_month || (month == prev_month && day <= prev_day));
    return ymd(year, month, day);
}

/* d: the payload after the CI, n bytes of it. */
static void parse_techem(wm_tch_model_t model, const uint8_t *d, size_t n, wm_tch_t *t)
{
    switch (model) {
    case WM_TCH_COMPACT5:
        /* 3 bytes, the last period (3), 1, this one (3); in kWh. */
        if (n < 10) {
            return;
        }
        t->previous = le24(d + 3);
        t->current = le24(d + 7);
        t->has_periods = t->has_total = true;
        break;
    case WM_TCH_VARIO451:
        /* 3 bytes, the last period (2), 2, this one (2); in 1/1000 GJ. */
        if (n < 9) {
            return;
        }
        t->previous = le16(d + 3) / 3.6;
        t->current = le16(d + 7) / 3.6;
        t->has_periods = t->has_total = true;
        break;
    case WM_TCH_FHKV3: {
        /* A version byte (01 and 11 alike, or 0F with a byte more before
         * the temperatures), then dates, units and temperatures in 1/100 C. */
        const size_t temps = d[0] == 0x0F ? 10 : 9;
        if (n < temps + 4 || (d[0] != 0x01 && d[0] != 0x11 && d[0] != 0x0F)) {
            return;
        }
        t->prev_date = tch_date(le16(d + 1));
        t->previous = le16(d + 3);
        t->curr_date = tch_curr_date(le16(d + 5), le16(d + 1), true);
        t->current = le16(d + 7);
        t->has_periods = true;
        t->t_room = (int16_t)le16(d + temps) / 100.0;
        t->t_radiator = (int16_t)le16(d + temps + 2) / 100.0;
        t->has_temps = true;
        break;
    }
    case WM_TCH_MKRADIO3:
    case WM_TCH_MKRADIO4:
        /* 1 byte, the last period's date (2) and m3 (2), this period's date
         * (2) and m3 (2); in 1/10 m3. MK Radio 4 sends no dates. */
        if (n < 9) {
            return;
        }
        t->previous = le16(d + 3) / 10.0;
        t->current = le16(d + 7) / 10.0;
        t->has_periods = t->has_total = true;
        if (model == WM_TCH_MKRADIO3) {
            t->prev_date = tch_date(le16(d + 1));
            t->curr_date = tch_curr_date(le16(d + 5), le16(d + 1), false);
        }
        break;
    case WM_TCH_MKRADIO3A:
        /* 2 bytes, the date (2, packed like a last period's end), the
         * meter's total (3, 1/10 m3), then twelve months of history. */
        if (n < 7) {
            return;
        }
        t->curr_date = tch_date(le16(d + 2));
        t->has_total = true;
        break;
    case WM_TCH_TSD2:
        /* The status, then the last period's end. */
        if (n < 3) {
            return;
        }
        t->status = d[0];
        t->prev_date = tch_date(le16(d + 1));
        break;
    case WM_TCH_NONE:
    default: return;
    }
    if (model == WM_TCH_MKRADIO3A) {
        t->total = le24(d + 4) / 10.0;
    } else if (t->has_total) {
        t->total = t->previous + t->current;
    }
    t->model = model;
}

static void derive(const uint8_t key[16], uint8_t dc, const uint8_t mcr[4], const uint8_t id[4], uint8_t out[16])
{
    uint8_t in[16];
    in[0] = dc;
    memcpy(in + 1, mcr, 4);
    memcpy(in + 5, id, 4);
    memset(in + 9, 0x07, 7);
    wm_aes_cmac(key, in, sizeof in, out);
}

/* The payload's CRC, after the session number: right once it is decrypted. */
static bool ell_crc_ok(const wm_frame_t *f, size_t sn_at, size_t n)
{
    const size_t crc_at = sn_at + 4;
    const uint16_t want = (uint16_t)(f->data[crc_at] | (f->data[crc_at + 1] << 8));
    return wm_crc16(f->data + crc_at + 2, n - crc_at - 2) == want;
}

/* The ELL's AES-CTR over everything after its session number; the payload
 * CRC that follows the session number checks the key. */
static bool ell_ctr(wm_frame_t *f, size_t sn_at, const uint8_t *key, size_t n)
{
    uint8_t iv[16];
    iv[0] = (uint8_t)f->m;
    iv[1] = (uint8_t)(f->m >> 8);
    memcpy(iv + 2, f->a, 6);
    iv[8] = (uint8_t)(f->ell_cc & ~0x12);
    memcpy(iv + 9, f->data + sn_at, 4);
    iv[13] = iv[14] = iv[15] = 0;
    wm_aes_t a;
    wm_aes_init(&a, key);
    for (size_t at = sn_at + 4; at < n; at += 16) {
        uint8_t ks[16];
        wm_aes_encrypt(&a, iv, ks);
        for (size_t i = 0; i < 16 && at + i < n; i++) {
            f->data[at + i] ^= ks[i];
        }
        for (int i = 15; i >= 0 && ++iv[i] == 0; i--) {
        }
    }
    return ell_crc_ok(f, sn_at, n);
}

static size_t parse_ell(wm_frame_t *f, size_t p, size_t n, const uint8_t *key, bool *stop)
{
    static const uint8_t LEN[4] = {2, 8, 10, 16}; /* 8C, 8D, 8E, 8F */
    f->ell = true;
    f->ell_ci = f->data[p];
    const size_t len = LEN[f->ell_ci - 0x8C];
    if (p + 1 + len > n) {
        *stop = true;
        return n;
    }
    f->ell_cc = f->data[p + 1];
    f->ell_acc = f->data[p + 2];
    const bool has_sn = f->ell_ci == 0x8D || f->ell_ci == 0x8F;
    if (has_sn) {
        const size_t sn_at = p + 1 + (f->ell_ci == 0x8F ? 10 : 2);
        const int sec = f->data[sn_at + 3] >> 5;
        if (sec == 1) {
            if (ell_crc_ok(f, sn_at, n)) {
                f->sec = WM_PLAIN; /* says encrypted, is not */
            } else if (!key) {
                f->sec = WM_ENCRYPTED;
                *stop = true;
            } else if (ell_ctr(f, sn_at, key, n)) {
                f->sec = WM_DECRYPTED;
            } else {
                f->sec = WM_BAD_KEY;
                *stop = true;
            }
        } else if (sec != 0) {
            f->sec = WM_UNSUPPORTED;
            *stop = true;
        }
    }
    return p + 1 + len;
}

static size_t parse_afl(wm_frame_t *f, size_t p, size_t n, bool *stop)
{
    if (p + 2 > n) {
        *stop = true;
        return n;
    }
    const size_t len = f->data[p + 1];
    const size_t next = p + 2 + len;
    if (next > n || len < 2) {
        *stop = true;
        return n;
    }
    f->afl = true;
    size_t q = p + 2;
    f->afl_fc = (uint16_t)(f->data[q] | (f->data[q + 1] << 8));
    q += 2;
    if ((f->afl_fc & 0x2000) && q < next) {
        f->afl_mcl = f->data[q++];
    }
    if (f->afl_fc & 0x0200) {
        q += 2; /* key information */
    }
    if ((f->afl_fc & 0x0800) && q + 4 <= next) {
        memcpy(f->afl_mcr, f->data + q, 4);
        f->afl_has_mcr = true;
        q += 4;
    }
    if (f->afl_fc & 0x0400) {
        static const uint8_t MAC_LEN[16] = {0, 0, 0, 2, 4, 8, 12, 16, 12};
        const uint8_t ml = MAC_LEN[f->afl_mcl & 0x0F];
        if (ml && q + ml <= next) {
            memcpy(f->afl_mac, f->data + q, ml);
            f->afl_mac_len = ml;
        }
    }
    return next;
}

/* The TPL header: the address (long), ACC, STS and the configuration word. */
static size_t parse_tpl(wm_frame_t *f, size_t p, size_t n, bool *stop)
{
    f->tpl_ci = f->data[p];
    f->tpl_at = p;
    p++;
    if (f->tpl_ci == 0x72 || f->tpl_ci == 0x73) {
        if (p + 8 > n) {
            *stop = true;
            return n;
        }
        f->tpl_long = true;
        memcpy(f->tpl_a, f->data + p, 4);
        f->tpl_m = (uint16_t)(f->data[p + 4] | (f->data[p + 5] << 8));
        f->tpl_a[4] = f->data[p + 6];
        f->tpl_a[5] = f->data[p + 7];
        p += 8;
    } else if (f->tpl_ci != 0x7A && f->tpl_ci != 0x7B) {
        return p; /* 0x78, 0x79: no header; the manufacturer's CIs: their own layout */
    }
    if (p + 4 > n) {
        *stop = true;
        return n;
    }
    f->acc = f->data[p];
    f->sts = f->data[p + 1];
    f->cfg = (uint16_t)(f->data[p + 2] | (f->data[p + 3] << 8));
    p += 4;
    f->sec_mode = (uint8_t)((f->cfg >> 8) & 0x1F);
    if (f->sec_mode == 5 || f->sec_mode == 7) {
        f->enc_blocks = (uint8_t)((f->cfg >> 4) & 0x0F);
    }
    if (f->sec_mode == 7) {
        if (p >= n) {
            *stop = true;
            return n;
        }
        f->cfg_ext = f->data[p++];
    }
    return p;
}

/* Mode 5 or 7 over data[p..n). */
static void decrypt_tpl(wm_frame_t *f, const uint8_t *frame, size_t p, size_t n, const uint8_t *key)
{
    size_t bytes = f->enc_blocks ? (size_t)f->enc_blocks * 16 : n - p;
    if (bytes > n - p) {
        bytes = n - p;
    }
    bytes -= bytes % 16;
    if (bytes < 16) {
        f->sec = WM_BAD_KEY;
        return;
    }
    uint16_t m;
    const uint8_t *a;
    wm_meter_address(f, &m, &a);
    uint8_t iv[16] = {0};
    uint8_t k[16];
    if (f->sec_mode == 5) {
        iv[0] = (uint8_t)m;
        iv[1] = (uint8_t)(m >> 8);
        memcpy(iv + 2, a, 6);
        memset(iv + 8, f->acc, 8);
        memcpy(k, key, 16);
    } else {
        const int kdf = (f->cfg_ext >> 4) & 3;
        if (kdf != 1 || !f->afl_has_mcr) {
            f->sec = WM_UNSUPPORTED;
            return;
        }
        derive(key, 0x00, f->afl_mcr, a, k);
        if (f->afl_mac_len) {
            uint8_t kmac[16];
            derive(key, 0x01, f->afl_mcr, a, kmac);
            uint8_t in[WM_FRAME_MAX + 5];
            in[0] = f->afl_mcl;
            memcpy(in + 1, f->afl_mcr, 4);
            memcpy(in + 5, frame + f->tpl_at, n - f->tpl_at);
            uint8_t mac[16];
            wm_aes_cmac(kmac, in, 5 + n - f->tpl_at, mac);
            f->mac_ok = memcmp(mac, f->afl_mac, f->afl_mac_len) == 0;
        }
    }
    wm_aes_t aes;
    wm_aes_init(&aes, k);
    wm_aes_cbc_decrypt(&aes, iv, f->data + p, f->data + p, bytes);
    if (f->data[p] == 0x2F && f->data[p + 1] == 0x2F) {
        f->sec = WM_DECRYPTED;
        f->enc_end = bytes < n - p ? p + bytes : 0;
    } else if (bytes > 16 && f->data[p + bytes - 1] == 0x2F && f->data[p + bytes - 2] == 0x2F) {
        /* Sanxing's meters fill the check bytes with something else: the
         * filler at the end tells as much. */
        f->sec = WM_DECRYPTED;
        f->data_at += 2;
        f->data_len = bytes - 2;
    } else {
        f->sec = WM_BAD_KEY;
    }
}

/* Opens what the TPL says is encrypted, from p on. False when it stays
 * unreadable; f->sec says why. */
static bool open_tpl(wm_frame_t *f, const uint8_t *frame, size_t p, size_t n, const uint8_t *key)
{
    if (f->sec_mode == 5 || f->sec_mode == 7) {
        if (n - p >= 2 && f->data[p] == 0x2F && f->data[p + 1] == 0x2F) {
            f->sec = WM_PLAIN; /* says encrypted, is not */
            return true;
        }
        const uint8_t *k = key;
        if (!k && f->sec_mode == 5) {
            k = wm_layout_diehl_aes(f);
        }
        if (k) {
            decrypt_tpl(f, frame, p, n, k);
        }
        if (!key) {
            f->sec =
                k && f->sec == WM_DECRYPTED ? WM_PLAIN : WM_ENCRYPTED; /* the maker's own key is no secret */
        }
        return f->sec == WM_DECRYPTED || f->sec == WM_PLAIN;
    }
    if (f->sec_mode >= 16 && f->addr_own) {
        return wm_layout_diehl_open(f, frame, n, key);
    }
    if (f->sec_mode != 0) {
        f->sec = WM_UNSUPPORTED;
        return false;
    }
    return true;
}

bool wm_frame_parse(const uint8_t *frame, size_t n, const uint8_t *key, wm_frame_t *f)
{
    memset(f, 0, sizeof *f);
    if (n < 10) {
        return false;
    }
    if (n > WM_FRAME_MAX) {
        n = WM_FRAME_MAX;
    }
    memcpy(f->data, frame, n);
    f->c = frame[0];
    f->m = (uint16_t)(frame[1] | (frame[2] << 8));
    memcpy(f->a, frame + 3, 6);
    f->ci = frame[9];
    f->sec = WM_PLAIN;

    bool stop = false;
    size_t p = 9;
    if (f->data[p] >= 0x8C && f->data[p] <= 0x8F) {
        p = parse_ell(f, p, n, key, &stop);
    }
    if (!stop && p < n && f->data[p] == 0x90) {
        p = parse_afl(f, p, n, &stop);
    }
    if (stop || p >= n) {
        return true;
    }
    p = parse_tpl(f, p, n, &stop);
    if (stop) {
        return true;
    }
    f->data_at = p;
    f->data_len = n - p;

    wm_layout_diehl_address(f);
    uint16_t m;
    const uint8_t *a;
    wm_meter_address(f, &m, &a);
    const int i = model_at(m, a[4], a[5]);
    wm_layout_t layout = i >= 0 ? MODELS[i].layout : WM_L_NONE;
    if (f->addr_own && f->tpl_ci != 0x7A) {
        layout = WM_L_IZAR; /* PRIOS, whatever the model: its first byte is checked */
    } else if (layout == WM_L_IZAR) {
        layout = WM_L_NONE; /* the same meter sending OMS */
    }
    if (wm_layout_own(layout)) {
        wm_layout_decode(f, layout, frame, n, key);
        return true;
    }
    if (f->tpl_ci >= 0xA0 && f->tpl_ci <= 0xB7) {
        if (i >= 0) {
            parse_techem(MODELS[i].tch, f->data + p, n - p, &f->tch);
        }
        return true;
    }
    if (!open_tpl(f, frame, p, n, key)) {
        return true;
    }
    const bool compact = f->tpl_ci == 0x73 || f->tpl_ci == 0x7B || f->tpl_ci == 0x79;
    if (compact && !wm_compact_expand(f)) {
        f->compact_unread = true;
        return true;
    }
    if (compact || f->tpl_ci == 0x72 || f->tpl_ci == 0x7A || f->tpl_ci == 0x78) {
        f->layout = (uint8_t)layout; /* the walk treats some of their records apart */
        /* A converter this app knows, whatever the meter behind it; then the meter. */
        int driver = i >= 0 ? WM_DRIVER_NONE : wm_oms_driver(f->m, f->a[4], f->a[5], NULL, NULL);
        if (driver == WM_DRIVER_UNKNOWN) {
            driver = wm_oms_driver(m, a[4], a[5], NULL, NULL);
        }
        wm_records_parse(f, driver);
        f->layout = WM_L_NONE;
        wm_layout_decode(f, layout, frame, n, key);
    }
    return true;
}

/* ------------------------------------------------------------------- keys */

static int hexval(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/* n hex digits at s into out (n / 2 bytes, in order); false unless all are. */
static bool hex_bytes(const char *s, size_t n, uint8_t *out)
{
    for (size_t i = 0; i < n; i++) {
        const int v = hexval(s[i]);
        if (v < 0) {
            return false;
        }
        if (i % 2 == 0) {
            out[i / 2] = (uint8_t)(v << 4);
        } else {
            out[i / 2] |= (uint8_t)v;
        }
    }
    return true;
}

static const char *skip_space(const char *s)
{
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    return s;
}

static size_t token(const char *s)
{
    size_t n = 0;
    while (s[n] && s[n] != ' ' && s[n] != '\t' && s[n] != '\n' && s[n] != '\r' && s[n] != '#') {
        n++;
    }
    return n;
}

int wm_keys_parse(const char *text, wm_key_t *keys, int max)
{
    int count = 0;
    const char *line = text;
    while (line && *line && count < max) {
        const char *s = skip_space(line);
        const char *eol = strchr(s, '\n');
        wm_key_t k;
        memset(&k, 0, sizeof k);
        const size_t idn = token(s);
        uint8_t id_be[4];
        if (idn == 8 && hex_bytes(s, 8, id_be)) {
            for (int i = 0; i < 4; i++) {
                k.id[i] = id_be[3 - i];
            }
            const char *ks = skip_space(s + idn);
            if (token(ks) == 32 && hex_bytes(ks, 32, k.key)) {
                const char *ls = skip_space(ks + 32);
                size_t ln = 0;
                while (ls[ln] && ls[ln] != '\n' && ls[ln] != '\r' && ls[ln] != '#' && ln + 1 < sizeof k.label) {
                    k.label[ln] = ls[ln];
                    ln++;
                }
                while (ln && (k.label[ln - 1] == ' ' || k.label[ln - 1] == '\t')) {
                    k.label[--ln] = '\0';
                }
                keys[count++] = k;
            }
        }
        line = eol ? eol + 1 : NULL;
    }
    return count;
}
