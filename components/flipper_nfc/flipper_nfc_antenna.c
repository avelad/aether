#include "flipper_nfc_antenna.h"
/* ST25R3916 register map: IO_CONF2.aat_en=bit5, ANT_TUNE_A/B=26h/27h. */
void flipper_nfc_antenna_reset(const void *ctx, flipper_antenna_read_t read, flipper_antenna_write_t write,
    flipper_antenna_reset_t reset, uint8_t io_driver)
{
    uint8_t aat = read(ctx, 0x01) & 0x20;
    uint8_t a = read(ctx, 0x26);
    uint8_t b = read(ctx, 0x27);
    reset(ctx);
    /* Load both voltages before enabling their outputs. Other IO settings are
     * configured by the HAL after it measures the supply voltage. */
    write(ctx, 0x26, a);
    write(ctx, 0x27, b);
    write(ctx, 0x01, io_driver | aat);
}
