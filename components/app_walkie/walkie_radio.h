/*
 * The walkie talkie's radio side: everything between the LR2021 and the
 * speaker/microphone, with no LVGL in it. app_walkie.c reads state through
 * walkie_radio_status() from an lv_timer and owns no task of its own.
 *
 * Three tasks and who owns what (docs/apps/WALKIE.md §3, §4):
 *  - DSP (core 0, priority 3, below LVGL): the only owner of the receive
 *    stream and of speaker playback. It demodulates, squelches, gates on the
 *    CTCSS tone and plays.
 *  - TX: wakes on the talk button, asks the DSP task to step aside, then runs
 *    board_walkie_transmit() until the key is released.
 *  - Mic: reads the codec while the TX task is busy modulating.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WALKIE_TX_NONE = 0,   /* not transmitting                               */
    WALKIE_TX_PREPARING,  /* key down, carrier not up yet (mic and radio)   */
    WALKIE_TX_ON_AIR,
} walkie_tx_state_t;

typedef struct {
    int      channel;     /* 1..16                                          */
    int      ctcss;       /* 0 = none, 1..38                                */
    int      squelch;     /* 0 = open (monitor), 1..9                       */
    int      power;       /* 0 low, 1 medium, 2 high                        */
    int      timeout_s;   /* 0 = none                                       */
    bool     roger;       /* a beep at the end of a transmission            */
} walkie_cfg_t;

typedef struct {
    bool     radio_ok;    /* the LR2021 is ours and streaming               */
    bool     open;        /* squelch open                                   */
    bool     audible;     /* open AND the code matches: the speaker is on   */
    bool     mesh_paused;
    float    level_db;    /* in-channel power, dBFS, smoothed               */
    float    floor_db;    /* the learned noise floor                        */
    int      heard;       /* CTCSS tone on the channel now, 0 = none        */
    walkie_tx_state_t tx;
    uint32_t tx_ms;       /* time since the key went down                   */
    float    tx_level;    /* microphone peak 0..1, a deviation meter        */
    bool     timed_out;   /* the time-out ended the last transmission       */
    bool     tx_failed;   /* the last attempt never got on air              */
    uint32_t overflows;   /* I/Q blocks dropped because DSP fell behind     */
} walkie_status_t;

/* Allocate, start the tasks and begin listening. False if the radio or the
 * audio path is missing or memory is short. */
bool walkie_radio_open(const walkie_cfg_t *cfg);
void walkie_radio_close(void);

/* Change settings while open. A new channel retunes the receiver. */
void walkie_radio_configure(const walkie_cfg_t *cfg);

/* Key down / up. Returns false if a transmission cannot start. */
bool walkie_radio_ptt(bool down);

void walkie_radio_status(walkie_status_t *out);

/* Transmit power in dBm for a power step. */
int walkie_radio_power_dbm(int power);

#ifdef __cplusplus
}
#endif
