/* AIR uses the shared decoders through the LR2021 external pulse source. */
#include "flipper_subghz.h"

float flipper_subghz_rx_cached_rssi(void);

bool flipper_subghz_begin(void)
{
    return false;
}
void flipper_subghz_end(void)
{
    flipper_subghz_rx_stop();
}
bool flipper_subghz_is_connected(void)
{
    return false;
}
uint8_t flipper_subghz_version(void)
{
    return 0;
}
uint32_t flipper_subghz_set_frequency(uint32_t hz)
{
    (void)hz;
    return 0;
}
void flipper_subghz_load_preset(flipper_subghz_preset_t preset)
{
    (void)preset;
}
float flipper_subghz_rssi(void)
{
    return flipper_subghz_rx_cached_rssi();
}
void flipper_subghz_rx_chip_only(void)
{
}
float flipper_subghz_rssi_now(void)
{
    return -127.0f;
}
bool flipper_subghz_spectrum_begin(uint8_t chanbw)
{
    (void)chanbw;
    return false;
}
bool flipper_subghz_calibrate(uint32_t hz, uint8_t fscal[3])
{
    (void)hz;
    (void)fscal;
    return false;
}
bool flipper_subghz_hop(uint32_t hz, const uint8_t fscal[3])
{
    (void)hz;
    (void)fscal;
    return false;
}
