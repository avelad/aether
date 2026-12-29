/* The AIR's clock against a register model of the RX8130CE, with LILYGO's real
 * driver in between. Expected register bytes are written out by hand from the
 * chip's register map (BCD calendar at 10h-16h, one bit per weekday, VLF in
 * 1Dh bit 1, STOP in 1Eh bit 6); weekdays come from the published calendar. */
#include "board_rtc_rx8130ce.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
            exit(1);                                                \
        }                                                           \
    } while (0)

static constexpr uint8_t CAL = 0x10, FLAG = 0x1D, CTRL0 = 0x1E, CTRL1 = 0x1F;
static constexpr uint8_t VLF = 0x02, AF = 0x08, STOP = 0x40;

struct Chip : cpp_bus_driver::I2cBusBase {
    uint8_t reg[256] = {};
    int fail_write_to = -1; /* a write starting at this register is refused */
    bool dead = false;
    int writes = 0;

    bool Init(uint32_t, uint16_t address) override
    {
        return address == 0x32;
    }
    bool Write(const uint8_t *data, size_t length) override
    {
        if (dead || data[0] == fail_write_to) {
            return false;
        }
        writes++;
        for (size_t i = 1; i < length; i++) {
            const uint8_t r = (uint8_t)(data[0] + i - 1);
            /* Flags: writing 0 clears, writing 1 keeps. */
            reg[r] = r == FLAG ? (uint8_t)(reg[r] & data[i]) : data[i];
        }
        return true;
    }
    bool WriteRead(const uint8_t *out, size_t, uint8_t *in, size_t length) override
    {
        if (dead) {
            return false;
        }
        memcpy(in, reg + out[0], length);
        return true;
    }
};

static bool same(const board_rtc_time_t &a, const board_rtc_time_t &b)
{
    return a.year == b.year && a.month == b.month && a.day == b.day && a.hour == b.hour &&
           a.minute == b.minute && a.second == b.second;
}

int main(void)
{
    auto chip = std::make_shared<Chip>();
    cpp_bus_driver::Rx8130ce rtc(chip);
    CHECK(rtc.Init());
    CHECK(chip->reg[CTRL1] & 0x10); /* INIEN: it runs from its backup supply */

    static const struct {
        board_rtc_time_t t;
        uint8_t bytes[7]; /* second, minute, hour, weekday bit, day, month, year */
    } KNOWN[] = {
        {{2026, 12, 29, 23, 59, 58}, {0x58, 0x59, 0x23, 0x04, 0x29, 0x12, 0x26}}, /* Tuesday */
        {{2000, 1, 1, 0, 0, 0}, {0x00, 0x00, 0x00, 0x40, 0x01, 0x01, 0x00}},      /* Saturday */
        {{2024, 2, 29, 12, 34, 56}, {0x56, 0x34, 0x12, 0x10, 0x29, 0x02, 0x24}},  /* Thursday */
        {{2027, 2, 28, 9, 8, 7}, {0x07, 0x08, 0x09, 0x01, 0x28, 0x02, 0x27}},     /* Sunday */
        {{2099, 12, 31, 20, 10, 40}, {0x40, 0x10, 0x20, 0x10, 0x31, 0x12, 0x99}}, /* Thursday */
    };
    for (const auto &k : KNOWN) {
        board_rtc_time_t got = {};
        /* Write: the calendar, the clock running, and only VLF cleared. */
        memset(chip->reg + CAL, 0xFF, 7);
        chip->reg[FLAG] = VLF | AF;
        CHECK(!board_rx8130ce_read(rtc, &got));
        CHECK(board_rx8130ce_write(rtc, &k.t));
        CHECK(memcmp(chip->reg + CAL, k.bytes, 7) == 0);
        CHECK(chip->reg[FLAG] == AF);
        CHECK(!(chip->reg[CTRL0] & STOP));
        /* Read: from the hand-written bytes, not from what was written. */
        memcpy(chip->reg + CAL, k.bytes, 7);
        CHECK(board_rx8130ce_read(rtc, &got) && same(got, k.t));
    }

    /* A time that cannot be trusted is refused, and left out of the result. */
    const board_rtc_time_t untouched = {1, 2, 3, 4, 5, 6};
    board_rtc_time_t got = untouched;
    chip->reg[FLAG] = VLF;
    CHECK(!board_rx8130ce_read(rtc, &got) && same(got, untouched));
    chip->reg[FLAG] = 0;
    chip->reg[CTRL0] |= STOP;
    CHECK(!board_rx8130ce_read(rtc, &got) && same(got, untouched));
    chip->reg[CTRL0] = 0;
    static const uint8_t GARBAGE[7] = {0x7D, 0x00, 0x01, 0x8C, 0x01, 0x01, 0x26};
    memcpy(chip->reg + CAL, GARBAGE, 7);
    CHECK(!board_rx8130ce_read(rtc, &got) && same(got, untouched));

    /* A write that fails halfway never leaves a trusted time behind. */
    const board_rtc_time_t good = KNOWN[0].t;
    for (uint8_t at : {CAL, CTRL0, FLAG}) {
        chip->reg[FLAG] = VLF;
        chip->fail_write_to = at;
        CHECK(!board_rx8130ce_write(rtc, &good));
        chip->fail_write_to = -1;
        CHECK(chip->reg[FLAG] & VLF);
        CHECK(!board_rx8130ce_read(rtc, &got));
    }
    CHECK(board_rx8130ce_write(rtc, &good)); /* and the next one recovers */
    CHECK(board_rx8130ce_read(rtc, &got) && same(got, good));

    /* Impossible times reach no register: 258 would wrap to February. */
    static const board_rtc_time_t BAD[] = {
        {1999, 12, 31, 0, 0, 0},
        {2100, 1, 1, 0, 0, 0},
        {2026, 0, 1, 0, 0, 0},
        {2026, 13, 1, 0, 0, 0},
        {2026, 258, 1, 0, 0, 0},
        {2026, 1, 0, 0, 0, 0},
        {2026, 1, 32, 0, 0, 0},
        {2026, 2, 29, 0, 0, 0},
        {2026, 1, 1, 24, 0, 0},
        {2026, 1, 1, -1, 0, 0},
        {2026, 1, 1, 0, 60, 0},
        {2026, 1, 1, 0, 0, 60},
        {2026, 1, 1, 256, 0, 0},
        {2026, 1, 1, 0, 256, 0},
        {2026, 1, 1, 0, 0, -1},
    };
    chip->writes = 0;
    for (const auto &b : BAD) {
        CHECK(!board_rx8130ce_write(rtc, &b));
    }
    CHECK(!board_rx8130ce_write(rtc, nullptr));
    CHECK(!board_rx8130ce_read(rtc, nullptr));
    CHECK(chip->writes == 0);

    chip->dead = true;
    got = untouched;
    CHECK(!board_rx8130ce_read(rtc, &got) && same(got, untouched));
    CHECK(!board_rx8130ce_write(rtc, &good));
    puts("rx8130ce: ok");
    return 0;
}
