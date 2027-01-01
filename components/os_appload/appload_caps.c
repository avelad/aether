/*
 * Capability names: what a manifest's "requires" may list, and how this
 * board answers each. The same names are the store's filter (sdk/README.md),
 * so a name here is part of the app API: add names, never rename one.
 */
#include <stdio.h>
#include <string.h>

#include "board.h"
#include "board_iq.h"
#include "board_walkie.h"
#include "os_rf.h"
#include "appload_private.h"

static bool lora_any(void)
{
    return board_lora_kind() != BOARD_LORA_NONE;
}

static bool lora_lr2021(void)
{
    return board_lora_kind() == BOARD_LORA_LR2021;
}

static bool mic(void)
{
    const board_info_t *bi = board_info();
    return bi && bi->has_mic;
}

/* os_rf.h: a radio that receives packets, one that gives wM-Bus frames, one
 * that gives level runs, and one that gives raw bursts (the co-processor). The
 * CC1101 counts while the
 * keyboard is attached. */
static bool radio_has(uint32_t modes, uint32_t protocols)
{
    os_rf_info_t info = {.size = sizeof info};
    for (int i = 0; os_rf_info(i, &info); i++) {
        if ((info.modes & modes) && (!protocols || (info.protocols & protocols))) {
            return true;
        }
        info.size = sizeof info;
    }
    return false;
}

static bool radio_any(void)
{
    return radio_has(OS_RF_PACKET, 0);
}

static bool radio_wmbus(void)
{
    return radio_has(OS_RF_FRAME, 1u << OS_RF_PROTO_WMBUS);
}

static bool radio_pulses(void)
{
    return radio_has(OS_RF_PULSES, 0);
}

static bool radio_iq(void)
{
    /* The co-processor's: the LR2021's 250 kS/s are not what "iq" promises. */
    os_rf_info_t info = {.size = sizeof info};
    for (int i = 0; os_rf_info(i, &info); i++) {
        if (info.chip == OS_RF_CHIP_C6 && (info.modes & OS_RF_IQ)) {
            return true;
        }
        info.size = sizeof info;
    }
    return false;
}

static bool radio_iq24(void)
{
    /* 2.4 GHz at 16 MS/s or 20: either co-processor's. */
    os_rf_info_t info = {.size = sizeof info};
    for (int i = 0; os_rf_info(i, &info); i++) {
        if ((info.chip == OS_RF_CHIP_C6 || info.chip == OS_RF_CHIP_C5) && (info.modes & OS_RF_IQ)) {
            return true;
        }
        info.size = sizeof info;
    }
    return false;
}

static bool always(void)
{
    return true;
}

typedef struct {
    const char *name;
    bool (*present)(void);
} cap_t;

/* "gps" and "internet" are doors as well as hardware: os_appload also sets
 * the app's needs_gps / needs_internet from them (os_core.h). "internet",
 * "lan" and "server" are what appload_net.c lets the app do. */
static const cap_t CAPS[] = {
    {"audio", always},
    {"fft", board_lora_fft_available},
    {"fm", board_fm_available},
    {"gps", board_gps_available},
    {"haptic", board_haptic_available},
    {"internet", always},
    {"iq", radio_iq},
    {"iq24", radio_iq24},
    {"keyboard", board_keyboard_present},
    {"lan", always},
    {"lora", lora_any},
    {"lr2021", lora_lr2021},
    {"mic", mic},
    {"nrf24", board_nrf_available},
    {"pulses", radio_pulses},
    {"radio", radio_any},
    {"server", always},
    {"subghz", always}, /* the CC1101, the LR2021 or V1's SX1262 */
    {"walkie", board_walkie_available},
    {"wmbus", radio_wmbus},
};

bool appload_cap_known(const char *name)
{
    for (size_t i = 0; i < sizeof CAPS / sizeof CAPS[0]; i++) {
        if (strcmp(CAPS[i].name, name) == 0) {
            return true;
        }
    }
    return false;
}

size_t appload_caps_json(char *out, size_t cap)
{
    size_t k = (size_t)snprintf(out, cap, "[");
    bool first = true;
    for (size_t i = 0; i < sizeof CAPS / sizeof CAPS[0] && k < cap; i++) {
        if (CAPS[i].present()) {
            k += (size_t)snprintf(out + k, cap - k, "%s\"%s\"", first ? "" : ",", CAPS[i].name);
            first = false;
        }
    }
    if (k < cap) {
        k += (size_t)snprintf(out + k, cap - k, "]");
    }
    return k < cap ? k : cap - 1;
}

bool appload_cap_possible(const char *name)
{
    /* What the keyboard expansion alone brings, and the boards that take it. */
    static const char *const EXPANSION[] = {"keyboard", "nrf24"};
    const board_info_t *bi = board_info();
    const bool takes = bi && bi->target != BOARD_TARGET_T_DISPLAY_P4_AIR;
    for (size_t i = 0; takes && i < sizeof EXPANSION / sizeof EXPANSION[0]; i++) {
        if (strcmp(EXPANSION[i], name) == 0) {
            return true;
        }
    }
    return !appload_cap_known(name) || appload_cap_present(name);
}

bool appload_cap_present(const char *name)
{
    for (size_t i = 0; i < sizeof CAPS / sizeof CAPS[0]; i++) {
        if (strcmp(CAPS[i].name, name) == 0) {
            return CAPS[i].present();
        }
    }
    return false;
}
