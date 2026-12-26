/*
 * The LR2021 below 100 MHz -- private to the board component.
 *
 * ROM 1.24 refuses SetRfFrequency under 100 MHz and front-end calibration
 * under 104 MHz, but the synthesizer goes lower: ask the ROM for 100 MHz,
 * which leaves the dividers where the low end needs them, then write the
 * frequency word by hand just before SetRx (lr2021-sdr,
 * research/below-100mhz). SetRfFrequency and SetRxPath put the ROM's own word
 * back; SetRx and a packet type leave ours. The word is only a request, so a
 * lock bit says whether the synthesizer followed. It sits below the wanted
 * frequency by more the wider the receive filter, so the limit moves with it:
 * V1 locks from 84.3 MHz at 200 kHz and from 86.7 at 2.7 MHz, within ~105 us
 * (docs/apps/ESPECTRO.md §8.1).
 *
 * Receive only, with the radio borrowed and its lock held.
 */
#pragma once

#include <stdint.h>

#include "esp_rom_sys.h"

extern "C" {
#include "lr2021_iq_dev.h"
#include "lr20xx_regmem.h"
}

/* What to ask the ROM for when the receiver is wanted at `hz`. */
static inline uint32_t lr_low_rom_hz(uint32_t hz)
{
    return hz < LR2021_IQ_ROM_MIN_HZ ? LR2021_IQ_ROM_MIN_HZ : hz;
}

/* The lowest frequency the front end calibrates at, for a band from `hz`. */
static inline uint32_t lr_low_cal_hz(uint32_t hz)
{
    return hz < LR2021_IQ_CAL_MIN_HZ ? LR2021_IQ_CAL_MIN_HZ : hz;
}

/* Right before SetRx. Nothing to do, and true, from 100 MHz up. */
static inline bool lr_low_word_put(const void *ctx, uint32_t hz)
{
    const uint32_t word = lr2021_iq_low_word(hz);
    return !word || lr20xx_regmem_write_regmem32(ctx, LR2021_IQ_REG_SYNTH_WORD, &word, 1) == LR20XX_STATUS_OK;
}

/* While receiving: the synthesizer reached `hz`. Waits up to 2 ms for it. True
 * from 100 MHz up, where the chip's own error flags report a missed lock. */
static inline bool lr_low_locked(const void *ctx, uint32_t hz)
{
    if (!lr2021_iq_low_word(hz)) {
        return true;
    }
    for (int i = 0; i < 20; i++) {
        uint32_t v = 0;
        if (lr20xx_regmem_read_regmem32(ctx, LR2021_IQ_REG_SYNTH_STATUS, &v, 1) != LR20XX_STATUS_OK) {
            return false;
        }
        if (v >> 31) {
            return true;
        }
        esp_rom_delay_us(100);
    }
    return false;
}
