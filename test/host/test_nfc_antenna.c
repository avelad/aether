#include "flipper_nfc_antenna.h"
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
static uint8_t registers[64];
static unsigned reads, writes;
static bool reset_seen;
static uint8_t read_reg(const void *ctx, uint8_t address)
{
    (void)ctx;
    assert(!reset_seen && reads < 3);
    reads++;
    return registers[address];
}
static void reset_reg(const void *ctx)
{
    (void)ctx;
    assert(reads == 3 && !writes);
    reset_seen = true;
    memset(registers, 0, sizeof registers);
    registers[0x26] = registers[0x27] = 0x80;
}
static void write_reg(const void *ctx, uint8_t address, uint8_t value)
{
    (void)ctx;
    assert(reset_seen);
    const uint8_t addresses[] = {0x26, 0x27, 0x01};
    assert(writes < 3 && address == addresses[writes++]);
    registers[address] = value;
}
int main(void)
{
    /* Independent ST register layout and RFAL's NFC-A board profile. Pull-down
     * bits are intentionally not carried into Flipper's IO driver setup. */
    registers[1] = 0x38;
    registers[0x26] = 0x82;
    registers[0x27] = 0x82;
    flipper_nfc_antenna_reset(NULL, read_reg, write_reg, reset_reg, 0x80);
    assert(registers[1] == 0xa0 && registers[0x26] == 0x82 && registers[0x27] == 0x82 && writes == 3);
    reads = writes = 0;
    reset_seen = false;
    registers[1] = 0x18;
    registers[0x26] = 0x51;
    registers[0x27] = 0xe2;
    flipper_nfc_antenna_reset(NULL, read_reg, write_reg, reset_reg, 0x80);
    assert(registers[1] == 0x80 && registers[0x26] == 0x51 && registers[0x27] == 0xe2);
    puts("NFC antenna: board matching voltages and AAT-enable survive reset, with ordered output enable");
}
