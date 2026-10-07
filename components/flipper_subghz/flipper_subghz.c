/* The front door: the chip half of the public API. Receiving and transmitting
 * live in flipper_subghz_rx.c, which owns the worker. See docs/apps/SUBGHZ.md. */
#include "flipper_subghz.h"

#include <stdlib.h>

#include "hal/flipper_subghz_chip.h"

/* Filled by the worker in flipper_subghz_rx.c. */
float flipper_subghz_rx_cached_rssi(void);

bool flipper_subghz_begin(void) {
    return flipper_subghz_chip_begin();
}

void flipper_subghz_end(void) {
    flipper_subghz_rx_stop();
    flipper_subghz_chip_end();
}

bool flipper_subghz_is_connected(void) {
    return flipper_subghz_chip_is_connected();
}

uint8_t flipper_subghz_version(void) {
    return flipper_subghz_chip_version();
}

uint32_t flipper_subghz_set_frequency(uint32_t hz) {
    return flipper_subghz_chip_set_frequency(hz);
}

void flipper_subghz_load_preset(flipper_subghz_preset_t preset) {
    flipper_subghz_chip_load_preset(preset);
}

/* The cache the worker fills; see the header. Reading the chip from whatever
 * task asks would put a second owner on the SPI bus. */
float flipper_subghz_rssi(void) {
    return flipper_subghz_rx_cached_rssi();
}

/* --- analyser mode --------------------------------------------------------
 *
 * A frequency sweep is the radio doing one thing at a time: tune, dwell, read,
 * move on. The receive worker is NOT running while this happens, which is what
 * makes reading the chip directly safe -- the rule this port keeps is one owner
 * at a time, not one owner for ever. */
void flipper_subghz_rx_chip_only(void) {
    flipper_subghz_chip_rx();
}

float flipper_subghz_rssi_now(void) {
    return flipper_subghz_chip_rssi();
}

bool flipper_subghz_spectrum_begin(uint8_t chanbw) {
    return flipper_subghz_chip_spectrum_begin(chanbw);
}

bool flipper_subghz_calibrate(uint32_t hz, uint8_t fscal[3]) {
    return flipper_subghz_chip_calibrate(hz, fscal);
}

bool flipper_subghz_hop(uint32_t hz, const uint8_t fscal[3]) {
    return flipper_subghz_chip_hop(hz, fscal);
}
