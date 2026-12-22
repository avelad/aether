#include "nfc_transit.h"
#include "cal_dates.h"
#include "flipper_nfc_file.h"
#include "flipper_nfc_calypso.h"
#include "flipper_nfc_felica.h"
#include "nfc_memory.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* Record layouts follow Flipper's supported-card parsers and the zgz-transport
 * specification. Check the capture's validity maps before interpreting bytes. */
const char *nfc_transit_name(nfc_transit_profile_t profile)
{
    static const char *const names[] = {
        NULL,
        "Bip!",
        "Troika",
        "Opal",
        "ITSO",
        "Clipper",
        "Podorozhnik",
        "myki",
        "TRT Tianjin Metro",
        "Moscow Social Card",
        "Tarjeta Bus Zaragoza",
        "Tarjeta Lazo",
        "SUMA / Móbilis (Renfe)",
        "T-mobilitat",
        "CRTM Madrid",
        "Renfe",
        "CharlieCard",
        "go card",
        "Metromoney",
        "SmartRider",
        "Troika + Podorozhnik",
        "Umarsh",
        "nol",
        "Intertic",
        "T-money",
        "Suica / Japan IC",
        "Octopus",
        "Navigo",
        "OPUS",
        "Rav-Kav",
    };
    return (unsigned)profile < sizeof names / sizeof names[0] ? names[profile] : NULL;
}

static uint32_t bits(const uint8_t *p, unsigned start, unsigned count, bool little)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned bit = start + i;
        unsigned in_byte = bit % 8;
        value |= ((p[bit / 8] >> (little ? in_byte : 7 - in_byte)) & 1u) << (little ? i : count - 1 - i);
    }
    return value;
}

static unsigned luhn_digit(const char *digits, size_t count)
{
    unsigned sum = 0;
    bool double_digit = true;
    while (count) {
        unsigned digit = digits[--count] - '0';
        if (double_digit) {
            digit *= 2;
        }
        sum += digit > 9 ? digit - 9 : digit;
        double_digit = !double_digit;
    }
    return (10 - sum % 10) % 10;
}

static bool date_valid(nfc_transit_date_t d)
{
    return d.year && d.month >= 1 && d.month <= 12 && d.day >= 1 &&
           d.day <= cal_days_in_month(d.year, d.month) && d.hour < 24 && d.minute < 60 && d.second < 60;
}

static nfc_transit_date_t epoch_date(unsigned year, unsigned days)
{
    while (days >= (unsigned)cal_days_in_year(year)) {
        days -= cal_days_in_year(year++);
    }
    unsigned month = 1;
    while (days >= (unsigned)cal_days_in_month(year, month)) {
        days -= cal_days_in_month(year, month++);
    }
    return (nfc_transit_date_t){.year = year, .month = month, .day = days + 1};
}

static nfc_transit_date_t epoch_time(unsigned year, uint32_t days, uint32_t seconds)
{
    nfc_transit_date_t date = epoch_date(year, days);
    date.hour = seconds / 3600;
    date.minute = seconds / 60 % 60;
    date.second = seconds % 60;
    date.timed = true;
    return date;
}

static void add(nfc_transit_t *out, nfc_transit_section_t section, nfc_transit_field_t field, int32_t number,
    nfc_transit_date_t date)
{
    if (out->count < sizeof out->rows / sizeof out->rows[0]) {
        out->rows[out->count++] =
            (nfc_transit_row_t){.field = field, .section = section, .number = number, .date = date};
    }
}

static void add_number(
    nfc_transit_t *out, nfc_transit_section_t section, nfc_transit_field_t field, int32_t number)
{
    add(out, section, field, number, (nfc_transit_date_t){0});
}

static const uint8_t *classic_block(const board_nfc_tag_t *tag, const uint8_t *dump, unsigned block)
{
    return block < tag->blocks && nfc_classic_valid(tag->valid_blocks, block) ? dump + 16u * block : NULL;
}

static bool has_key(
    const board_nfc_tag_t *tag, const uint8_t *dump, unsigned sector, bool key_b, const uint8_t key[6])
{
    const uint64_t mask = key_b ? tag->key_b_mask : tag->key_a_mask;
    return ((mask >> sector) & 1u) && !memcmp(dump + 16u * (sector * 4 + 3) + (key_b ? 10 : 0), key, 6);
}

static nfc_transit_date_t bip_date(const uint8_t *block)
{
    return (nfc_transit_date_t){
        .year = 2000 + bits(block, 15, 5, true),
        .month = bits(block, 11, 4, true),
        .day = bits(block, 6, 5, true),
        .hour = bits(block, 20, 5, true),
        .minute = bits(block, 25, 6, true),
        .second = bits(block, 31, 6, true),
        .timed = true,
    };
}

static uint64_t date_order(nfc_transit_date_t d)
{
    return (((uint64_t)d.year * 12u + d.month) * 31u + d.day) * 86400u + (uint64_t)d.hour * 3600u +
           (uint64_t)d.minute * 60u + d.second;
}

static void sort_history(nfc_transit_t *out, unsigned begin)
{
    for (unsigned i = begin + 1; i < out->count; i++) {
        nfc_transit_row_t entry = out->rows[i];
        unsigned j = i;
        while (j > begin && date_order(entry.date) > date_order(out->rows[j - 1].date)) {
            out->rows[j] = out->rows[j - 1];
            --j;
        }
        out->rows[j] = entry;
    }
}

static void bip_history(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump, unsigned first,
    nfc_transit_field_t field, unsigned amount_offset)
{
    unsigned begin = out->count;
    for (unsigned i = 0; i < 3; i++) {
        const uint8_t *block = classic_block(tag, dump, first + i);
        if (!block) {
            continue;
        }
        nfc_transit_date_t date = bip_date(block);
        if (date_valid(date)) {
            add(out, TRANSIT_MAIN, field, bits(block + amount_offset, 2, 14, true), date);
        }
    }
    sort_history(out, begin);
}

static bool bip_balance(const uint8_t *block, int32_t *balance)
{
    if (!block) {
        return false;
    }
    uint32_t value = bits(block, 0, 32, true);
    if ((value ^ bits(block + 4, 0, 32, true)) != UINT32_MAX || value != bits(block + 8, 0, 32, true) ||
        block[12] != block[14] || block[13] != block[15] || (block[12] ^ block[13]) != 0xff) {
        return false;
    }
    /* Bip! stores the magnitude in the low word. Bit 30 marks a negative
     * balance (Universidad de Chile, study of Bip! security, figure 5.4). */
    int32_t magnitude = value & 0xffff;
    *balance = (value & UINT32_C(0x40000000)) ? -magnitude : magnitude;
    return true;
}

static bool parse_bip(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    const uint8_t key_a[] = {0x3a, 0x42, 0xf3, 0x3a, 0xf4, 0x29};
    const uint8_t key_b[] = {0x1f, 0xc2, 0x35, 0xac, 0x13, 0x09};
    if (tag->blocks != 64 || !has_key(tag, dump, 0, false, key_a) || !has_key(tag, dump, 0, true, key_b)) {
        return false;
    }
    const uint8_t *id = classic_block(tag, dump, 1);
    if (id && bits(id, 32, 32, true)) {
        snprintf(out->card_number, sizeof out->card_number, "%" PRIu32, bits(id, 32, 32, true));
    }
    int32_t primary = 0;
    int32_t backup = 0;
    bool first = bip_balance(classic_block(tag, dump, 33), &primary);
    bool second = bip_balance(classic_block(tag, dump, 34), &backup);
    if ((first || second) && (!first || !second || primary == backup)) {
        add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, first ? primary : backup);
    }
    const uint8_t *window = classic_block(tag, dump, 21);
    if (window) {
        nfc_transit_date_t date = bip_date(window);
        if (date_valid(date)) {
            add(out, TRANSIT_MAIN, TRANSIT_TRANSFER_END, 0, date);
        }
    }
    bip_history(out, tag, dump, 40, TRANSIT_TOP_UP, 9);
    bip_history(out, tag, dump, 44, TRANSIT_FARE, 10);
    return out->count || out->card_number[0];
}

typedef struct {
    uint8_t offset, width;
} field_bits_t;
typedef enum {
    ABSOLUTE_DAYS,
    DURATION_DAYS,
    DURATION_MINUTES,
    MINUTE_BASE
} validity_t;
typedef struct {
    uint16_t id, epoch;
    field_bits_t use_before, from, end, journeys, balance, activation;
    validity_t validity;
    bool journeys_used, whole_rubles;
} ticket_layout_t;

/* All offsets are MSB-first, relative to the two consecutive data blocks.
 * E4's activation flag selects its day-based validity window. */
static const ticket_layout_t tickets[] = {
    {.id = 2,
        .epoch = 1992,
        .use_before = {56, 16},
        .from = {157, 16},
        .end = {173, 16},
        .journeys = {221, 16},
        .journeys_used = true},
    {.id = 6,
        .epoch = 1992,
        .use_before = {56, 16},
        .from = {157, 16},
        .end = {173, 16},
        .journeys = {197, 10}},
    {.id = 8,
        .epoch = 1992,
        .from = {128, 16},
        .end = {144, 8},
        .journeys = {168, 8},
        .validity = DURATION_DAYS},
    {.id = 0xa,
        .epoch = 2016,
        .from = {64, 12},
        .end = {76, 19},
        .journeys = {128, 8},
        .validity = DURATION_MINUTES},
    {.id = 0xc,
        .epoch = 1992,
        .use_before = {56, 16},
        .from = {128, 16},
        .end = {144, 8},
        .journeys = {166, 10},
        .validity = DURATION_DAYS},
    {.id = 0xd,
        .epoch = 1992,
        .use_before = {64, 16},
        .from = {128, 16},
        .end = {144, 8},
        .journeys = {166, 10},
        .validity = DURATION_DAYS},
    {.id = 0x1c1, .epoch = 1992, .use_before = {61, 16}, .balance = {196, 19}},
    {.id = 0x1c2,
        .epoch = 1992,
        .use_before = {71, 16},
        .from = {97, 16},
        .end = {131, 20},
        .journeys = {167, 10},
        .activation = {113, 9},
        .validity = DURATION_MINUTES},
    {.id = 0x1c3, .epoch = 1992, .use_before = {61, 16}, .balance = {188, 22}, .whole_rubles = true},
    {.id = 0x1c4,
        .epoch = 2016,
        .use_before = {71, 13},
        .from = {94, 13},
        .end = {128, 20},
        .activation = {107, 9},
        .validity = DURATION_MINUTES},
    {.id = 0x1c5, .epoch = 2019, .use_before = {61, 13}, .balance = {167, 19}},
    {.id = 0x1c6,
        .epoch = 2019,
        .use_before = {71, 13},
        .from = {94, 23},
        .end = {128, 20},
        .journeys = {182, 7},
        .validity = MINUTE_BASE},
    {.id = 0x3ccb, .epoch = 1992, .from = {66, 16}, .end = {82, 16}},
};

static void troika_ticket(nfc_transit_t *out, nfc_transit_section_t section, const uint8_t *p)
{
    unsigned department = bits(p, 0, 10, false);
    if (department != 0x106 && department != 0x108 && department != 0x10a && department != 0x10e &&
        department != 0x110 && department != 0x117) {
        return;
    }
    unsigned id = bits(p, 52, 4, false);
    if (id >= 0xe) {
        id = bits(p, 52, id == 0xe ? 9 : 14, false);
    }
    const ticket_layout_t *layout = NULL;
    for (unsigned i = 0; i < sizeof tickets / sizeof tickets[0]; i++) {
        if (tickets[i].id == id) {
            layout = &tickets[i];
            break;
        }
    }
    if (!layout || !bits(p, 20, 32, false)) {
        return;
    }
    unsigned before = bits(p, layout->use_before.offset, layout->use_before.width, false);
    unsigned from = bits(p, layout->from.offset, layout->from.width, false);
    unsigned end = bits(p, layout->end.offset, layout->end.width, false);
    unsigned activation = bits(p, layout->activation.offset, layout->activation.width, false);
    if (id == 0x1c4 && !bits(p, 0xd7, 1, false)) {
        activation = 0;
    }
    if (id == 2 && (!from || !end)) {
        return;
    }
    if (layout->balance.width) {
        int32_t funds = bits(p, layout->balance.offset, layout->balance.width, false);
        add_number(out, section, TRANSIT_BALANCE, layout->whole_rubles ? funds * 100 : funds);
    }
    if (layout->journeys.width) {
        add_number(out, section, layout->journeys_used ? TRANSIT_TRIPS_USED : TRANSIT_TRIPS_LEFT,
            bits(p, layout->journeys.offset, layout->journeys.width, false));
    }
    if (from) {
        unsigned from_days = layout->validity == MINUTE_BASE ? from / 1440 : from;
        add(out, section, TRANSIT_VALID_FROM, 0, epoch_date(layout->epoch, from_days));
        if (activation || end) {
            unsigned last = end;
            if (activation) {
                last = from + activation;
            } else if (layout->validity == DURATION_DAYS) {
                last = from + end;
            } else if (layout->validity == DURATION_MINUTES) {
                last = from + (end - 1) / 1440;
            } else if (layout->validity == MINUTE_BASE) {
                last = (from + end - 1) / 1440;
            }
            if (last >= from_days) {
                add(out, section, TRANSIT_VALID_TO, 0, epoch_date(layout->epoch, last));
            }
        }
    }
    if (before) {
        add(out, section, TRANSIT_USE_BEFORE, 0, epoch_date(layout->epoch, before));
    }
}

static void parse_troika(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    const uint8_t key_1k[] = {0x08, 0xb3, 0x86, 0x46, 0x32, 0x29};
    const uint8_t key_4k[] = {0xa7, 0x3f, 0x5d, 0xc1, 0xd3, 0x33};
    if (!has_key(tag, dump, tag->blocks == 64 ? 11 : 8, false, tag->blocks == 64 ? key_1k : key_4k)) {
        return;
    }
    const unsigned starts[] = {32, 28, 16};
    for (unsigned i = 0; i < 3; i++) {
        unsigned start = starts[i];
        const uint8_t *p = classic_block(tag, dump, start);
        if (p && classic_block(tag, dump, start + 1)) {
            troika_ticket(out, TRANSIT_METRO + i, p);
        }
    }
    if (out->count) {
        out->profile = TRANSIT_TROIKA;
    }
}

static bool parse_podorozhnik(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    /* The sector 8 identification key is shared by the 1K and 4K layouts. */
    const uint8_t key[] = {0x26, 0x97, 0x3e, 0xa7, 0x43, 0x21};
    if (!has_key(tag, dump, 8, false, key)) {
        return false;
    }
    const uint8_t *wallet = classic_block(tag, dump, 16);
    const uint8_t *ride = classic_block(tag, dump, 21);
    const uint8_t *fare = classic_block(tag, dump, 20);
    const uint8_t *top_up = classic_block(tag, dump, 18);
    if (wallet) {
        uint32_t cents = bits(wallet, 0, 32, true);
        if (cents <= INT32_MAX) {
            add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, cents);
        }
    }
    if (ride) {
        add_number(out, TRANSIT_MAIN, TRANSIT_TRIPS_USED, ride[0] + ride[1]);
        uint32_t minutes = bits(ride + 2, 0, 24, true);
        if (minutes) {
            add(out, TRANSIT_MAIN, TRANSIT_LAST_RIDE, 0,
                epoch_time(2010, minutes / 1440, minutes % 1440 * 60));
            if (fare) {
                add_number(out, TRANSIT_MAIN, TRANSIT_FARE, bits(fare + 6, 0, 16, true));
            }
        }
    }
    if (top_up) {
        uint32_t minutes = bits(top_up + 2, 0, 24, true);
        if (minutes) {
            add(out, TRANSIT_MAIN, TRANSIT_TOP_UP, bits(top_up + 8, 0, 24, true),
                epoch_time(2010, minutes / 1440, minutes % 1440 * 60));
        }
    }
    return out->count > 0;
}

static bool parse_moscow_social(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    const uint8_t key_a[] = {0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5};
    const uint8_t key_b[] = {0x7d, 0xe0, 0x2a, 0x7f, 0x60, 0x25};
    const uint8_t *id = classic_block(tag, dump, 60);
    if (!id || !has_key(tag, dump, 15, false, key_a) || !has_key(tag, dump, 15, true, key_b)) {
        return false;
    }

    char number[20];
    for (unsigned i = 0; i < 19; i++) {
        unsigned digit = bits(id, 8 + 4 * i, 4, false);
        if (digit > 9) {
            return false;
        }
        number[i] = '0' + digit;
    }
    number[19] = 0;
    if (memcmp(number, "964390", 6) != 0 || luhn_digit(number, 18) != (unsigned)(number[18] - '0')) {
        return false;
    }
    memcpy(out->card_number, number, sizeof number);
    out->profile = TRANSIT_MOSCOW_SOCIAL;
    unsigned year_hi = id[11] >> 4;
    unsigned year_lo = id[11] & 15;
    unsigned month_hi = id[12] >> 4;
    unsigned month_lo = id[12] & 15;
    unsigned month = 10 * month_hi + month_lo;
    if (year_hi <= 9 && year_lo <= 9 && month_lo <= 9 && month >= 1 && month <= 12) {
        add(out, TRANSIT_MAIN, TRANSIT_EXPIRY, 0,
            (nfc_transit_date_t){.year = 2000 + 10 * year_hi + year_lo, .month = month});
    }

    const uint8_t *metro = classic_block(tag, dump, 4);
    if (metro && classic_block(tag, dump, 5)) {
        troika_ticket(out, TRANSIT_METRO, metro);
    }
    const uint8_t *ground = classic_block(tag, dump, 16);
    if (ground && classic_block(tag, dump, 17)) {
        troika_ticket(out, TRANSIT_GROUND, ground);
    }
    return true;
}

static void parse_tianjin(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump, size_t size)
{
    /* The active sale record repeats the low 20 bits of the packed timestamp
     * on page 9. An unconfirmed or unread record cannot identify a ticket. */
    if (tag->block_size != 4 || size % 4 || size / 4 > tag->blocks || size / 4 < 13) {
        return;
    }
    uint32_t sale = bits(dump + 9 * 4, 0, 27, false);
    nfc_transit_date_t date = {
        .year = 2000 + (sale >> 20),
        .month = (sale >> 16) & 15,
        .day = (sale >> 11) & 31,
        .hour = (sale >> 6) & 31,
        .minute = sale & 63,
        .timed = true,
    };
    if (!date_valid(date) || !(sale & 0xfffff)) {
        return;
    }
    for (unsigned marker = 12; marker <= 14 && marker < size / 4; marker += 2) {
        if (dump[marker * 4] != 2 || bits(dump + (marker - 1) * 4, 3, 20, false) != (sale & 0xfffff)) {
            continue;
        }
        out->profile = TRANSIT_TIANJIN;
        add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, bits(dump + 8 * 4 + 2, 0, 16, false));
        add(out, TRANSIT_MAIN, TRANSIT_SALE_DATE, 0, date);
        return;
    }
}

/* https://git.hloth.dev/hloth/zgz-transport — card type, balance,
 * transaction log and subscription records shared by Avanza and Lazo. */
static bool zaragoza_checksum(const uint8_t *block)
{
    if (!block) {
        return false;
    }
    uint8_t parity = 0;
    for (unsigned i = 0; i < 16; i++) {
        parity ^= block[i];
    }
    return parity == 0;
}

static bool zaragoza_balance(const uint8_t *p, int32_t *balance)
{
    if (!p || memcmp(p + 12, "\x02\xfd\x02\xfd", 4) != 0) {
        return false;
    }
    uint32_t units = bits(p, 0, 32, true);
    if ((units ^ bits(p + 4, 0, 32, true)) != UINT32_MAX || units != bits(p + 8, 0, 32, true)) {
        return false;
    }
    *balance = units <= INT32_MAX ? (int32_t)units : (int32_t)((int64_t)units - INT64_C(4294967296));
    return true;
}

static nfc_transit_date_t zaragoza_date(const uint8_t *p)
{
    return (nfc_transit_date_t){
        .year = 2000 + bits(p, 0, 7, false), .month = bits(p, 7, 4, false), .day = p[1] & 31};
}

static void zaragoza_pass(
    nfc_transit_t *out, nfc_transit_section_t section, const uint8_t *meta, const uint8_t *pass)
{
    if (!zaragoza_checksum(meta) || !meta[0] || !bits(meta + 8, 0, 16, false) || !zaragoza_checksum(pass)) {
        return;
    }
    nfc_transit_date_t from = zaragoza_date(pass);
    nfc_transit_date_t to = zaragoza_date(pass + 2);
    if (!date_valid(from) || !date_valid(to) || memcmp(pass, pass + 2, 2) > 0) {
        return;
    }
    add(out, section, TRANSIT_VALID_FROM, 0, from);
    add(out, section, TRANSIT_VALID_TO, 0, to);
}

static void zaragoza_history(
    nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump, bool personal, uint8_t product)
{
    static const unsigned archive[] = {28, 29, 30, 32, 33};
    const uint8_t *latest = classic_block(tag, dump, 5);
    unsigned begin = out->count;
    for (unsigned i = 0; i <= sizeof archive / sizeof archive[0]; i++) {
        const uint8_t *p = i ? classic_block(tag, dump, archive[i - 1]) : latest;
        if (!p || (i && (p[15] != i - 1 || (latest && !memcmp(p, latest, 16))))) {
            continue;
        }
        if ((personal && (p[1] != 1 && p[1] != 2)) || (!personal && (p[0] != product || p[1]))) {
            continue;
        }
        unsigned kind = p[8];
        unsigned amount = bits(p + 2, 0, 16, false);
        if (kind != 1 && kind != 2 && (kind != 8 || personal)) {
            continue;
        }
        if (personal && amount) {
            continue;
        }
        if (!i && p[15] >= 5 && !(kind == 8 && p[15] == 0x21)) {
            continue;
        }
        nfc_transit_date_t date = zaragoza_date(p + 10);
        date.hour = p[12];
        date.minute = p[13];
        date.second = p[14];
        date.timed = true;
        if (date_valid(date)) {
            int event;
            if (kind == 8) {
                event = TRANSIT_TOP_UP;
            } else if (amount) {
                event = TRANSIT_FARE;
            } else {
                event = TRANSIT_RIDE;
            }
            add(out, TRANSIT_MAIN, event, amount, date);
        }
    }
    sort_history(out, begin);
}

static bool parse_zaragoza(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    const uint8_t *type = classic_block(tag, dump, 1);
    if (!zaragoza_checksum(type) || memcmp(type + 3, (uint8_t[12]){0}, 12) != 0) {
        return false;
    }
    unsigned code = bits(type, 0, 24, false);
    bool lazo = tag->blocks == 256 && (code == 0x0d371f || code == 0x0d375f);
    bool personal = tag->blocks == 64 && (code == 0x0a9775 || code == 0x0a98da);
    if (!lazo && !personal && (tag->blocks != 64 || code != 0x02699f)) {
        return false;
    }

    const uint8_t *id = classic_block(tag, dump, 2);
    const char *prefix;
    if (lazo) {
        prefix = "CT";
    } else if (personal) {
        prefix = "BP";
    } else {
        prefix = "BE";
    }
    if (zaragoza_checksum(id) && !memcmp(id, prefix, 2) && !memcmp(id + 5, (uint8_t[10]){0}, 10)) {
        char serial[7];
        for (unsigned i = 0; i < 6; i++) {
            unsigned digit = bits(id + 2, 4 * i, 4, false);
            serial[i] = digit <= 9 ? '0' + digit : 0;
        }
        serial[6] = 0;
        if (strlen(serial) == 6) {
            snprintf(out->card_number, sizeof out->card_number, "%s%s", prefix, serial);
        }
    }
    if (!personal) {
        int32_t primary = 0;
        int32_t backup = 0;
        bool first = zaragoza_balance(classic_block(tag, dump, 8), &primary);
        bool second = zaragoza_balance(classic_block(tag, dump, 9), &backup);
        if ((first || second) && (!first || !second || primary == backup)) {
            add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, first ? primary : backup);
        }
    }
    zaragoza_history(out, tag, dump, personal, type[0]);
    if (personal) {
        zaragoza_pass(out, TRANSIT_PASS_1, classic_block(tag, dump, 12), classic_block(tag, dump, 13));
        zaragoza_pass(out, TRANSIT_PASS_2, classic_block(tag, dump, 16), classic_block(tag, dump, 17));
    }
    out->profile = lazo ? TRANSIT_LAZO : TRANSIT_ZARAGOZA_BUS;
    return true;
}

/* Metroflip's renfe_sum10 layout covers Valencia SUMA and Móbilis cards
 * issued by Renfe. Require two matching sector keys before interpreting it. */
static bool parse_renfe_valencia(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    const uint8_t sector0[] = {0xa8, 0x84, 0x4b, 0x0b, 0xca, 0x06};
    const uint8_t sector2[] = {0x74, 0x99, 0x34, 0xcc, 0x8e, 0xd3};
    if (!has_key(tag, dump, 0, false, sector0) || !has_key(tag, dump, 2, false, sector2)) {
        return false;
    }
    out->profile = TRANSIT_RENFE_VALENCIA;
    const uint8_t *p = classic_block(tag, dump, 5);
    if (p && !memcmp(p, "\x01\x00\x00\x00", 4)) {
        add_number(out, TRANSIT_MAIN, TRANSIT_TRIPS_LEFT, p[4]);
    }
    return true;
}

/* Metroflip's Renfe Regular layout. Product guesses based on price alone
 * are insufficient. Match an observed sector key and the packed date header. */
static nfc_transit_date_t renfe_date(const uint8_t *data, unsigned start)
{
    unsigned value = bits(data, start, 15, true);
    return (nfc_transit_date_t){.year = 2000 + (value & 63), .month = (value >> 6) & 15, .day = value >> 10};
}

static bool parse_renfe(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    const uint8_t sector0[] = {0x37, 0xe0, 0xdb, 0x71, 0x7d, 0x08};
    const uint8_t sector1[] = {0x42, 0x1b, 0xfa, 0x44, 0x56, 0x57};
    const uint8_t *dates = classic_block(tag, dump, 8);
    if (!dates || (dates[1] & 0x3f) != 0x22 ||
        (!has_key(tag, dump, 0, false, sector0) && !has_key(tag, dump, 1, false, sector1))) {
        return false;
    }
    const uint8_t *ticket = classic_block(tag, dump, 12);
    if (ticket && ticket[0] == 0xe8 && ticket[1] == 0x03 && ticket[2] <= 10) {
        add_number(out, TRANSIT_MAIN, TRANSIT_TRIPS_LEFT, ticket[2]);
    }
    nfc_transit_date_t from = renfe_date(dates, 14);
    nfc_transit_date_t expiry = renfe_date(dates, 29);
    bool from_valid = date_valid(from);
    if (from_valid) {
        add(out, TRANSIT_MAIN, TRANSIT_VALID_FROM, 0, from);
    }
    if (date_valid(expiry) && (!from_valid || date_order(expiry) >= date_order(from))) {
        add(out, TRANSIT_MAIN, TRANSIT_EXPIRY, 0, expiry);
    }
    if (!out->count) {
        return false;
    }
    out->profile = TRANSIT_RENFE;
    return true;
}

/* Metroflip's Boston card layout uses two alternating purse sectors.
 * The lower counter identifies the active sector. */
static bool parse_charlie(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    const uint8_t key[] = {0x5e, 0xc3, 0x9b, 0x02, 0x2f, 0x2b};
    if (tag->blocks != 64 || (!has_key(tag, dump, 1, false, key) && !has_key(tag, dump, 3, false, key))) {
        return false;
    }
    if (tag->uid_len == 4) {
        snprintf(out->card_number, sizeof out->card_number, "5-%" PRIu32, bits(tag->uid, 0, 32, false));
    }
    const uint8_t *a = classic_block(tag, dump, 5);
    const uint8_t *b = classic_block(tag, dump, 6);
    if (a && b) {
        unsigned first = bits(a, 0, 16, false);
        unsigned second = bits(b, 0, 16, false);
        unsigned active = first <= second ? 8 : 12;
        unsigned counter = first <= second ? first : second;
        const uint8_t *purse = classic_block(tag, dump, active + 1);
        const uint8_t *info = classic_block(tag, dump, active);
        if (purse && counter) {
            add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, (bits(purse + 5, 0, 16, false) & 0x7fff) / 2);
            add_number(out, TRANSIT_MAIN, TRANSIT_TRIPS_USED, counter - 1);
            unsigned expiry = bits(purse + 1, 3, 21, false) * 8;
            unsigned issued = info ? bits(info + 6, 0, 24, false) : 0;
            if (issued) {
                add(out, TRANSIT_MAIN, TRANSIT_VALID_FROM, 0,
                    epoch_time(2003, issued / 1440, issued % 1440 * 60));
            }
            if (expiry && expiry >= issued) {
                add(out, TRANSIT_MAIN, TRANSIT_EXPIRY, 0,
                    epoch_time(2003, expiry / 1440, expiry % 1440 * 60));
            }
        }
    }
    out->profile = TRANSIT_CHARLIE;
    return true;
}

static nfc_transit_date_t go_card_date(const uint8_t *p)
{
    unsigned minutes = bits(p, 15, 11, true);
    return (nfc_transit_date_t){
        .year = 2000 + bits(p, 9, 6, true),
        .month = bits(p, 5, 4, true),
        .day = bits(p, 0, 5, true),
        .hour = minutes / 60,
        .minute = minutes % 60,
        .timed = true,
    };
}

static bool parse_go_card(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    static const uint8_t layouts[][14] = {
        {0x16, 0x18, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x5a, 0x5b, 0x20, 0x21, 0x22, 0x23},
        {0x16, 0x18, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x01, 0x01},
    };
    const uint8_t *layout = classic_block(tag, dump, 1);
    if (tag->blocks != 64 || !layout ||
        (memcmp(layout + 1, layouts[0], 14) != 0 && memcmp(layout + 1, layouts[1], 14) != 0)) {
        return false;
    }
    const uint8_t *a = classic_block(tag, dump, 4);
    const uint8_t *b = classic_block(tag, dump, 5);
    if (a && b) {
        const uint8_t *p = a[13] > b[13] ? a : b;
        unsigned raw = bits(p + 2, 0, 16, true);
        int32_t cents = raw & 0x7fff;
        add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, (raw & 0x8000 || p[1] & 0x80) ? -cents : cents);
    }
    const uint8_t *config = classic_block(tag, dump, 6);
    if (config) {
        nfc_transit_date_t expiry = go_card_date(config + 4);
        if (date_valid(expiry)) {
            add(out, TRANSIT_MAIN, TRANSIT_EXPIRY, 0, expiry);
        }
    }
    unsigned begin = out->count;
    for (unsigned block = 8; block <= 10; block++) {
        const uint8_t *p = classic_block(tag, dump, block);
        if (!p) {
            continue;
        }
        nfc_transit_date_t date = go_card_date(p + 2);
        unsigned amount = bits(p + 6, 0, 15, true);
        if (amount && date_valid(date)) {
            add(out, TRANSIT_MAIN, TRANSIT_TOP_UP, amount, date);
        }
    }
    sort_history(out, begin);
    if (!out->count) {
        return false;
    }
    out->profile = TRANSIT_GO_CARD;
    return true;
}

static bool parse_metromoney(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    const uint8_t key[] = {0x9c, 0x61, 0x65, 0x85, 0xe2, 0x6d};
    if (tag->blocks != 64 || tag->uid_len != 4 || !has_key(tag, dump, 1, false, key)) {
        return false;
    }
    snprintf(out->card_number, sizeof out->card_number, "%" PRIu32, bits(tag->uid, 0, 32, true));
    const uint8_t *wallet = classic_block(tag, dump, 5);
    if (wallet) {
        uint32_t value = bits(wallet, 0, 32, true);
        if (value <= INT32_MAX) {
            add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, (int32_t)value - 100);
        }
    }
    out->profile = TRANSIT_METROMONEY;
    return true;
}

static bool parse_smartrider(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    const uint8_t key[] = {0x20, 0x31, 0xd1, 0xe5, 0x7a, 0x3b};
    if (tag->blocks != 64 || !has_key(tag, dump, 0, false, key)) {
        return false;
    }
    const uint8_t *id = classic_block(tag, dump, 1);
    const uint8_t *wallet = classic_block(tag, dump, 14);
    if (id && memcmp(id + 6, (uint8_t[5]){0}, 5) != 0) {
        if (!id[6]) {
            snprintf(out->card_number, sizeof out->card_number, "SR0%02X%02X%02X%02X", id[7], id[8], id[9],
                id[10]);
        } else {
            snprintf(out->card_number, sizeof out->card_number, "%02X%02X%02X%02X%02X", id[6], id[7], id[8],
                id[9], id[10]);
        }
    }
    if (wallet) {
        add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, bits(wallet + 7, 0, 16, true));
    }
    unsigned begin = out->count;
    for (unsigned block = 40; block <= 52; block++) {
        if (block % 4 == 3) {
            continue;
        }
        const uint8_t *p = classic_block(tag, dump, block);
        if (!p) {
            continue;
        }
        uint32_t time = bits(p + 3, 0, 32, true);
        if (!time || time == UINT32_MAX || !bits(p, 0, 16, true)) {
            continue;
        }
        unsigned cents = bits(p + 13, 0, 16, true);
        if (cents == 0xffff) {
            continue;
        }
        add(out, TRANSIT_MAIN, cents ? TRANSIT_FARE : TRANSIT_RIDE, -(int32_t)cents,
            epoch_time(2000, time / 86400, time % 86400));
    }
    sort_history(out, begin);
    if (!out->count && !out->card_number[0]) {
        return false;
    }
    out->profile = TRANSIT_SMARTRIDER;
    return true;
}

static bool parse_two_cities(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    const uint8_t plantain[] = {0xe5, 0x6a, 0xc1, 0x27, 0xdd, 0x45};
    const uint8_t troika[] = {0xa7, 0x3f, 0x5d, 0xc1, 0xd3, 0x33};
    if (tag->blocks != 256 || !has_key(tag, dump, 4, false, plantain) ||
        !has_key(tag, dump, 8, false, troika)) {
        return false;
    }
    const uint8_t *wallet = classic_block(tag, dump, 16);
    const uint8_t *ticket = classic_block(tag, dump, 32);
    if (wallet && bits(wallet, 0, 32, true) <= INT32_MAX) {
        add_number(out, TRANSIT_PODOROZHNIK_WALLET, TRANSIT_BALANCE, bits(wallet, 0, 32, true));
    }
    if (ticket && classic_block(tag, dump, 33)) {
        troika_ticket(out, TRANSIT_TROIKA_WALLET, ticket);
    }
    if (!out->count) {
        return false;
    }
    out->profile = TRANSIT_TWO_CITIES;
    return true;
}

/* Flipper's Umarsh parser documents the complementary header and date fields. */
static nfc_transit_date_t umarsh_date(const uint8_t *p)
{
    unsigned v = bits(p, 0, 16, false);
    return (nfc_transit_date_t){.year = 2000 + (v >> 9), .month = (v >> 5) & 15, .day = v & 31};
}

static bool parse_umarsh(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    if (tag->blocks != 64) {
        return false;
    }
    const uint8_t *header = classic_block(tag, dump, 32);
    const uint8_t *id = classic_block(tag, dump, 33);
    const uint8_t *p = classic_block(tag, dump, 34);
    if (!header || !id || !p || (bits(header, 0, 32, false) ^ bits(header, 32, 32, false)) != UINT32_MAX) {
        return false;
    }
    uint32_t serial = bits(id + 8, 0, 32, false) & 0x3fffffff;
    nfc_transit_date_t expiry = umarsh_date(id + 1);
    nfc_transit_date_t until = umarsh_date(p);
    nfc_transit_date_t refill = umarsh_date(p + 6);
    unsigned kopeks = p[10] & 0x7f;
    if (!serial || !date_valid(expiry) || kopeks > 99) {
        return false;
    }
    snprintf(out->card_number, sizeof out->card_number, "%" PRIu32, serial);
    out->profile = TRANSIT_UMARSH;
    add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, (bits(p + 8, 0, 16, false) & 0x7fff) * 100 + kopeks);
    add(out, TRANSIT_MAIN, TRANSIT_EXPIRY, 0, expiry);
    if (date_valid(until)) {
        add(out, TRANSIT_MAIN, TRANSIT_VALID_TO, 0, until);
    }
    if (date_valid(refill)) {
        add(out, TRANSIT_MAIN, TRANSIT_LAST_TRANSACTION, 0, refill);
    }
    return true;
}

/* Metroflip's French Intertic 512AT layout, validated against its STAR examples.
 * Read only the selected event slot. Zero-filled usage slots hold no event. */
static void parse_intertic(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump, size_t size)
{
    if (tag->block_size != 4 || tag->blocks != 16 || size != 64) {
        return;
    }
    uint8_t p[64];
    for (unsigned i = 0; i < sizeof p; i++) {
        p[i] = dump[i ^ 3u];
    }
    if (bits(p, 27, 5, false) != 0x10 || bits(p + 4, 0, 12, false) != 0x250) {
        return;
    }
    uint8_t contract[9];
    memcpy(contract, p + 4, 8);
    contract[8] = p[0];
    if (!bits(contract, 30, 8, false)) {
        return;
    }
    unsigned expiry = bits(contract, 54, 14, false);
    if (!expiry) {
        return;
    }
    out->profile = TRANSIT_INTERTIC;
    add_number(out, TRANSIT_MAIN, TRANSIT_TRIPS_LEFT, bits(p + 21, 0, 24, false));
    add(out, TRANSIT_MAIN, TRANSIT_EXPIRY, 0, epoch_date(1997, expiry));
    const uint8_t *event = p + (p[27] & 1 ? 40 : 12);
    unsigned days = bits(event, 0, 10, false);
    unsigned minutes = bits(event, 10, 11, false);
    if ((days || minutes) && days <= expiry && minutes < 1440) {
        add(out, TRANSIT_MAIN, TRANSIT_LAST_RIDE, 0, epoch_time(1997, expiry - days, minutes * 60));
    }
}

/* Metrodroid's public FeliCa service layouts. Japan IC purse amounts are
 * whole yen. Octopus encodes tenths of HKD with the current deposit offset. */
static void parse_felica(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump, size_t size)
{
    if (tag->block_size != NFC_F_BLOCK_BYTES || tag->blocks > NFC_F_TRANSIT_BLOCKS ||
        size != tag->blocks * NFC_F_BLOCK_BYTES) {
        return;
    }
    if (tag->felica_system == NFC_F_OCTOPUS_SYSTEM && tag->blocks == 1) {
        uint32_t amount = bits(dump, 0, 32, false);
        if (amount > INT32_MAX / 10) {
            return;
        }
        out->profile = TRANSIT_OCTOPUS;
        add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, ((int32_t)amount - 500) * 10);
    } else if (tag->felica_system == NFC_F_JAPAN_SYSTEM) {
        for (unsigned i = 0; i < tag->blocks; i++) {
            const uint8_t *p = dump + i * NFC_F_BLOCK_BYTES;
            unsigned packed = bits(p + 4, 0, 16, false);
            nfc_transit_date_t date = {
                .year = 2000 + (packed >> 9), .month = (packed >> 5) & 15, .day = packed & 31};
            if (!date_valid(date) || (!p[0] && !p[1])) {
                continue;
            }
            if (!out->profile) {
                out->profile = TRANSIT_JAPAN_IC;
                add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, bits(p + 10, 0, 16, true));
            }
            add(out, TRANSIT_MAIN, out->count == 1 ? TRANSIT_LAST_TRANSACTION : TRANSIT_TRANSACTION, 0, date);
        }
    }
}

static const uint8_t *ats_history(const board_nfc_tag_t *tag, size_t *size)
{
    *size = 0;
    if (tag->ats_len < 2 || tag->ats_len > sizeof tag->ats || tag->ats[0] != tag->ats_len) {
        return NULL;
    }
    const uint8_t t0 = tag->ats[1];
    const unsigned start = 2 + !!(t0 & 0x10) + !!(t0 & 0x20) + !!(t0 & 0x40);
    if (start >= tag->ats_len) {
        return NULL;
    }
    *size = tag->ats_len - start;
    return tag->ats + start;
}

static bool parse_tmobilitat(nfc_transit_t *out, const uint8_t *history, size_t size)
{
    uint32_t serial = flipper_nfc_tmobilitat_serial(history, size);
    if (!serial) {
        return false;
    }
    const char letters[] = "TRWAGMYFPDXBNJZSQVHLCKE";
    unsigned remainder = serial % 23;
    snprintf(out->card_number, sizeof out->card_number, "%09" PRIu32 "%c%c", serial,
        letters[(serial / 23 + remainder + 1) % 23], letters[remainder]);
    out->profile = TRANSIT_TMOBILITAT;
    return true;
}

/* Metroflip's Intercode, OPUS and Rav-Kav layouts use MSB-first values
 * and optional fields ordered by the least-significant bit of each bitmap. */
typedef struct {
    nfc_transit_t *out;
    uint8_t contracts[4][FLIPPER_CALYPSO_RECORD_BYTES], events[3][FLIPPER_CALYPSO_RECORD_BYTES];
    uint8_t counters[FLIPPER_CALYPSO_RECORD_BYTES];
    bool have_counters;
} calypso_t;

static bool parse_calypso(const flipper_nfc_content_t *file, void *context)
{
    calypso_t *card = context;
    nfc_transit_t *out = card->out;
    const uint8_t rid[] = {0xa0, 0, 0, 4, 4};
    if (!file->iso7816 || file->length != FLIPPER_CALYPSO_RECORD_BYTES || file->iso_aid_length < sizeof rid ||
        memcmp(file->iso_aid, rid, sizeof rid) != 0) {
        return true;
    }
    const uint8_t *p = file->data;
    if (file->file == FLIPPER_CALYPSO_ENV) {
        flipper_calypso_profile_t profile = flipper_calypso_profile(p);
        if (profile == FLIPPER_CALYPSO_NAVIGO || profile == FLIPPER_CALYPSO_OPUS) {
            out->profile = profile == FLIPPER_CALYPSO_NAVIGO ? TRANSIT_NAVIGO : TRANSIT_OPUS;
            unsigned flags = bits(p, 6, 7, false);
            unsigned days = flags & 4 ? bits(p, 37 + (flags & 2 ? 8 : 0), 14, false) : 0;
            if (days && days != 0x3fff) {
                add(out, TRANSIT_MAIN, TRANSIT_EXPIRY, 0, epoch_date(1997, days));
            }
        } else if (profile == FLIPPER_CALYPSO_RAV_KAV) {
            out->profile = TRANSIT_RAV_KAV;
            add(out, TRANSIT_MAIN, TRANSIT_VALID_FROM, 0, epoch_date(1997, bits(p, 49, 14, false)));
            add(out, TRANSIT_MAIN, TRANSIT_EXPIRY, 0, epoch_date(1997, bits(p, 63, 14, false)));
        }
    } else if (file->record && out->profile) {
        if (file->file == FLIPPER_CALYPSO_CONTRACTS && file->record <= 4) {
            memcpy(card->contracts[file->record - 1], p, file->length);
        }
        if (file->file == FLIPPER_CALYPSO_EVENTS && file->record <= 3) {
            memcpy(card->events[file->record - 1], p, file->length);
        }
        if (file->file == FLIPPER_CALYPSO_COUNTERS || file->file == FLIPPER_CALYPSO_BALANCE) {
            memcpy(card->counters, p, file->length);
            card->have_counters = true;
        }
    }
    return true;
}

static unsigned calypso_skip_bitmap(const uint8_t *p, unsigned *offset, const uint8_t *widths, unsigned count)
{
    unsigned flags = bits(p, *offset, count, false);
    *offset += count;
    for (unsigned i = 0; i < count; i++) {
        if (flags & (1u << i)) {
            *offset += widths[i];
        }
    }
    return flags;
}

typedef struct {
    unsigned start, end;
    bool journeys;
} calypso_pass_t;

static calypso_pass_t rav_kav_contract(const uint8_t *p)
{
    calypso_pass_t pass = {0};
    if (!bits(p, 17, 8, false)) {
        return pass; /* Empty slot has no provider. */
    }
    unsigned flags = bits(p, 73, 9, false);
    unsigned end = 82;
    if (flags & 1) {
        end += 5;
    }
    if (flags & 2) {
        end += 5;
    }
    if (flags & 4) {
        end += 6;
    }
    pass.start = bits(p, 3, 14, false);
    if (flags & 8) {
        pass.end = bits(p, end, 14, false);
    }
    return pass;
}

static calypso_pass_t opus_contract(const uint8_t *p)
{
    calypso_pass_t pass = {0};
    unsigned flags = bits(p, 0, 7, false);
    if (!(flags & 4)) {
        return pass;
    }
    unsigned offset = 7 + (flags & 1 ? 8 : 0) + (flags & 2 ? 16 : 0);
    unsigned validity = bits(p, offset, 2, false);
    offset += 2;
    if (validity & 1) {
        pass.start = bits(p, offset, 14, false);
        offset += 14;
    }
    if (validity & 2) {
        pass.end = bits(p, offset, 14, false);
    }
    return pass;
}

static calypso_pass_t calypso_contract(nfc_transit_profile_t profile, const uint8_t *p)
{
    calypso_pass_t pass = {0};
    if (profile == TRANSIT_RAV_KAV) {
        return rav_kav_contract(p);
    }
    if (profile == TRANSIT_OPUS) {
        return opus_contract(p);
    }

    unsigned flags = bits(p, 0, 20, false);
    unsigned offset = 20;
    if (!(flags & (1u << 13))) {
        return pass;
    }
    static const uint8_t fixed[] = {24, 8, 16, 32, 0, 0, 6, 32, 11, 16, 16, 16};
    static const uint8_t customer[] = {6, 32};
    static const uint8_t passenger[] = {8, 8};
    static const uint8_t restriction[] = {11, 11, 8, 8, 8, 16, 16};
    for (unsigned i = 0; i < sizeof fixed; i++) {
        if (!(flags & (1u << i))) {
            continue;
        }
        if (i == 4) {
            calypso_skip_bitmap(p, &offset, customer, sizeof customer);
        } else if (i == 5) {
            calypso_skip_bitmap(p, &offset, passenger, sizeof passenger);
        } else {
            offset += fixed[i];
        }
    }
    if (flags & (1u << 12)) {
        /* Restriction follows the fixed fields, then validity. */
        if (offset + sizeof restriction > 8 * FLIPPER_CALYPSO_RECORD_BYTES) {
            return pass;
        }
        calypso_skip_bitmap(p, &offset, restriction, sizeof restriction);
    }
    if (offset + 9 > 8 * FLIPPER_CALYPSO_RECORD_BYTES) {
        return pass;
    }
    unsigned validity = bits(p, offset, 9, false);
    offset += 9;
    static const uint8_t fields[] = {14, 11, 14, 11, 8, 14, 8, 16, 16};
    for (unsigned i = 0; i < sizeof fields; i++) {
        if (!(validity & (1u << i))) {
            continue;
        }
        if (offset + fields[i] > 8 * FLIPPER_CALYPSO_RECORD_BYTES) {
            return (calypso_pass_t){0};
        }
        if (i == 0) {
            pass.start = bits(p, offset, 14, false);
        } else if (i == 2) {
            pass.end = bits(p, offset, 14, false);
        } else if (i == 7) {
            pass.journeys = bits(p, offset, 16, false) != 0;
        }
        offset += fields[i];
    }
    return pass;
}

static void calypso_summary(calypso_t *card)
{
    nfc_transit_t *out = card->out;
    if (out->profile == TRANSIT_RAV_KAV && card->have_counters) {
        add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, bits(card->counters, 0, 24, false));
    }
    for (unsigned i = 0; i < 3; i++) {
        const uint8_t *p = card->events[i];
        unsigned days;
        unsigned seconds;
        if (out->profile == TRANSIT_RAV_KAV) {
            unsigned stamp = bits(p, 23, 30, false);
            days = stamp / 86400;
            seconds = stamp % 86400;
        } else {
            days = bits(p, 0, 14, false);
            seconds = bits(p, 14, 11, false) * 60;
        }
        if (days && days < 0x3fff && seconds < 86400) {
            add(out, TRANSIT_MAIN, TRANSIT_TRANSACTION, 0, epoch_time(1997, days, seconds));
        }
    }
    for (unsigned i = 0; i < 4; i++) {
        calypso_pass_t pass = calypso_contract(out->profile, card->contracts[i]);
        nfc_transit_section_t section = TRANSIT_CALYPSO_PASS_1 + i;
        if (pass.start && pass.start != 0x3fff) {
            add(out, section, TRANSIT_VALID_FROM, 0, epoch_date(1997, pass.start));
        }
        if (pass.end && pass.end != 0x3fff &&
            (!pass.start || pass.start == 0x3fff || pass.end >= pass.start)) {
            add(out, section, TRANSIT_VALID_TO, 0, epoch_date(1997, pass.end));
        }
        if (pass.journeys && card->have_counters) {
            add_number(out, section, TRANSIT_TRIPS_LEFT, bits(card->counters, 24 * i, 6, false));
        }
    }
}

/* CRTM's BIT application as captured on Multi. The AID alone is shared with
 * other networks. The 12 file IDs, types and sizes form the signature. */
static const uint8_t crtm_sizes[] = {141, 141, 141, 132, 132, 132, 16, 62, 38, 17, 43, 167};
enum {
    CRTM_FILES = sizeof crtm_sizes / sizeof crtm_sizes[0]
};
enum {
    CLIPPER_RIDES = 16,
    CLIPPER_RECORD_SIZE = 32
};
typedef struct {
    uint32_t timestamp;
    uint16_t agency;
    int16_t fare;
} clipper_ride_t;

typedef struct {
    uint32_t serial, updated;
    int16_t balance;
    bool has_wallet, has_index;
    uint8_t index[CLIPPER_RIDES];
    clipper_ride_t rides[CLIPPER_RIDES];
} clipper_t;

typedef struct {
    nfc_transit_t *out;
    clipper_t clipper[2];
    uint32_t nol_serial;
    uint16_t crtm_seen;
    bool crtm_mismatch;
} desfire_transit_t;

static int16_t clipper_amount(const uint8_t *data)
{
    int32_t cents = bits(data, 0, 16, false);
    return cents > INT16_MAX ? cents - 65536 : cents;
}

static void clipper_content(clipper_t *card, const flipper_nfc_content_t *file)
{
    const uint8_t *p = file->data;
    if (!file->readable) {
        return;
    }
    if (file->file == 14 && file->standard && file->declared >= CLIPPER_RIDES * CLIPPER_RECORD_SIZE) {
        unsigned first = file->offset / CLIPPER_RECORD_SIZE;
        for (unsigned i = 0; i < file->length / CLIPPER_RECORD_SIZE && first + i < CLIPPER_RIDES;
            i++, p += CLIPPER_RECORD_SIZE) {
            if (p[0] == 0x10) {
                card->rides[first + i] = (clipper_ride_t){
                    .timestamp = bits(p + 12, 0, 32, false),
                    .agency = bits(p + 2, 0, 16, false),
                    .fare = clipper_amount(p + 6),
                };
            }
        }
    } else if (!file->offset) {
        if (file->file == 8 && file->standard && file->length >= 5 && file->declared >= 5) {
            card->serial = bits(p + 1, 0, 32, false);
        } else if (file->file == 2 && file->backup && file->length >= 32 && file->declared >= 32) {
            card->has_wallet = true;
            card->balance = clipper_amount(p + 0x12);
            card->updated = bits(p + 4, 0, 32, false);
        } else if (file->file == 6 && file->backup && file->length >= CLIPPER_RIDES &&
                   file->declared >= CLIPPER_RIDES) {
            memcpy(card->index, p, sizeof card->index);
            card->has_index = true;
        }
    }
}

static nfc_transit_date_t clipper_date(uint32_t seconds)
{
    return epoch_time(1900, seconds / 86400, seconds % 86400);
}

static bool parse_clipper(nfc_transit_t *out, const clipper_t *card)
{
    if (!card->serial && !card->has_wallet) {
        return false;
    }
    out->profile = TRANSIT_CLIPPER;
    if (card->serial) {
        snprintf(out->card_number, sizeof out->card_number, "%" PRIu32, card->serial);
    }
    if (card->has_wallet) {
        add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, card->balance);
    }
    if (card->updated) {
        add(out, TRANSIT_MAIN, TRANSIT_LAST_TRANSACTION, 0, clipper_date(card->updated));
    }
    uint16_t seen = 0;
    for (unsigned i = 0; card->has_index && i < CLIPPER_RIDES; i++) {
        unsigned slot = card->index[i];
        if (slot == 0xff) {
            break;
        }
        if (slot >= CLIPPER_RIDES || (seen & (1u << slot))) {
            continue;
        }
        seen |= 1u << slot;
        const clipper_ride_t *ride = &card->rides[slot];
        if (!ride->agency || !ride->timestamp) {
            continue;
        }
        add(out, TRANSIT_MAIN, TRANSIT_FARE, ride->fare, clipper_date(ride->timestamp));
        out->rows[out->count - 1].agency = ride->agency;
    }
    return true;
}

const char *nfc_transit_clipper_agency(uint16_t agency)
{
    static const char *const names[] = {
        [0x01] = "AC Transit",
        [0x04] = "BART",
        [0x06] = "Caltrain",
        [0x08] = "CCTA",
        [0x0b] = "GGT",
        [0x0f] = "SamTrans",
        [0x11] = "VTA",
        [0x12] = "Muni",
        [0x19] = "GG Ferry",
        [0x1b] = "SF Bay Ferry",
    };
    return agency < sizeof names / sizeof names[0] ? names[agency] : NULL;
}

/* CRTM is known by the size and kind of every file in its application. */
static bool crtm_content(desfire_transit_t *state, const flipper_nfc_content_t *file)
{
    unsigned id = file->file;
    if (!file->offset) {
        if (id >= CRTM_FILES || file->declared != crtm_sizes[id] ||
            (id < 8 ? !file->backup : !file->standard) || (state->crtm_seen & (1u << id))) {
            state->crtm_mismatch = true;
        } else {
            state->crtm_seen |= 1u << id;
        }
    }
    return true;
}

static bool myki_content(nfc_transit_t *out, const uint8_t *p)
{
    uint32_t prefix = bits(p, 0, 32, true);
    uint32_t serial = bits(p + 4, 0, 32, true);
    if (prefix != 308425 || serial < 10000000 || serial >= 100000000) {
        return true;
    }
    snprintf(out->card_number, sizeof out->card_number, "308425%08" PRIu32, serial);
    out->card_number[14] = '0' + luhn_digit(out->card_number, 14);
    out->card_number[15] = 0;
    out->profile = TRANSIT_MYKI;
    return false;
}

static bool opal_content(nfc_transit_t *out, const uint8_t *p)
{
    unsigned minutes = bits(p, 89, 11, true);
    if (bits(p, 32, 4, true) > 9 || minutes >= 1440 || !bits(p, 0, 32, true)) {
        return true;
    }
    int32_t cents = bits(p, 53, 21, true);
    if (cents >= 0x100000) {
        cents -= 0x200000;
    }
    out->profile = TRANSIT_OPAL;
    add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, cents);
    add_number(out, TRANSIT_MAIN, TRANSIT_WEEKLY, bits(p, 108, 4, true));
    unsigned days = bits(p, 74, 15, true);
    if (days || minutes) {
        nfc_transit_date_t date = epoch_date(1980, days);
        date.hour = minutes / 60;
        date.minute = minutes % 60;
        date.timed = true;
        add(out, TRANSIT_MAIN, TRANSIT_LAST_TRANSACTION, 0, date);
    }
    return false;
}

static bool itso_content(nfc_transit_t *out, const uint8_t *p)
{
    const uint8_t prefix[] = {0x63, 0x35, 0x97};
    if (memcmp(p + 2, prefix, sizeof prefix) != 0) {
        return true;
    }
    for (unsigned i = 0; i < 18; i++) {
        unsigned digit = bits(p, 16 + i * 4, 4, false);
        if (digit > 9) {
            out->card_number[0] = 0;
            return true;
        }
        out->card_number[i] = '0' + digit;
    }
    out->card_number[18] = 0;
    out->profile = TRANSIT_ITSO;
    unsigned days = bits(p, 112, 16, false);
    if (days && days != 0xffff) {
        add(out, TRANSIT_MAIN, TRANSIT_EXPIRY, 0, epoch_date(1997, days));
    }
    return false;
}

static bool parse_desfire(const flipper_nfc_content_t *file, void *context)
{
    desfire_transit_t *state = context;
    nfc_transit_t *out = state->out;
    if (!memcmp(file->application, "\x00\x00\x01", 3)) {
        return crtm_content(state, file);
    }
    const uint8_t opal_aid[] = {0x31, 0x45, 0x53};
    const uint8_t itso_aid[] = {0x16, 0x02, 0xa0};
    if ((file->application[0] == 0x90 || file->application[0] == 0x91) && file->application[1] == 0x11 &&
        file->application[2] == 0xf2) {
        clipper_content(&state->clipper[file->application[0] - 0x90], file);
        return true;
    }
    const uint8_t *p = file->data;
    if (!file->standard || !file->readable || file->offset) {
        return true;
    }
    if (file->file == 8 && file->length == 64 && file->declared >= 64 &&
        !memcmp(file->application, "\xff\xff\xff", 3)) {
        uint32_t serial = bits(p, 61, 32, false);
        if (serial != UINT32_MAX) {
            state->nol_serial = serial;
        }
        return true;
    }
    const uint8_t myki_aid[] = {0x00, 0x11, 0xf2};
    if (file->file == 15 && file->declared >= 8 && file->length >= 8 &&
        !memcmp(file->application, myki_aid, 3)) {
        return myki_content(out, p);
    }
    if (file->file == 7 && file->declared == 16 && file->length == 16 &&
        !memcmp(file->application, opal_aid, 3)) {
        return opal_content(out, p);
    }
    if (file->file == 15 && file->declared >= 32 && file->length >= 32 &&
        !memcmp(file->application, itso_aid, 3)) {
        return itso_content(out, p);
    }
    return true;
}

/* Cards an ISO 14443-4A answer-to-select names on its own. */
static bool type4a_history(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump, size_t size)
{
    size_t history_size;
    const uint8_t *history = ats_history(tag, &history_size);
    if (parse_tmobilitat(out, history, history_size)) {
        return true;
    }
    uint32_t won;
    if (dump && size && flipper_nfc_tmoney_ats(history, history_size) &&
        flipper_nfc_file_tmoney_balance(dump, size, &won) && won <= INT32_MAX) {
        out->profile = TRANSIT_TMONEY;
        add_number(out, TRANSIT_MAIN, TRANSIT_BALANCE, won);
        return true;
    }
    return false;
}

static void desfire_profile(nfc_transit_t *out, const uint8_t *dump, size_t size)
{
    desfire_transit_t state = {.out = out};
    if (flipper_nfc_file_content_each(dump, size, parse_desfire, &state)) {
        if (!state.crtm_mismatch && state.crtm_seen == (1u << CRTM_FILES) - 1) {
            out->profile = TRANSIT_CRTM;
        } else if (state.nol_serial &&
                   flipper_nfc_file_has_application(dump, size, (uint8_t[]){0x00, 0x40, 0x78})) {
            out->profile = TRANSIT_NOL;
            snprintf(out->card_number, sizeof out->card_number, "%010" PRIu32, state.nol_serial);
        } else if (!parse_clipper(out, &state.clipper[0])) {
            parse_clipper(out, &state.clipper[1]);
        }
    }
}

static void classic_parse(nfc_transit_t *out, const board_nfc_tag_t *tag, const uint8_t *dump)
{
    if (parse_bip(out, tag, dump)) {
        out->profile = TRANSIT_BIP;
    } else if (parse_moscow_social(out, tag, dump) || parse_zaragoza(out, tag, dump) ||
               parse_renfe_valencia(out, tag, dump) || parse_renfe(out, tag, dump) ||
               parse_charlie(out, tag, dump) || parse_go_card(out, tag, dump) ||
               parse_metromoney(out, tag, dump) || parse_smartrider(out, tag, dump) ||
               parse_two_cities(out, tag, dump) || parse_umarsh(out, tag, dump)) {
        return;
    } else if (parse_podorozhnik(out, tag, dump)) {
        out->profile = TRANSIT_PODOROZHNIK;
    } else {
        parse_troika(out, tag, dump);
    }
}

void nfc_transit_parse(const board_nfc_tag_t *tag, const uint8_t *dump, size_t size, nfc_transit_t *summary)
{
    memset(summary, 0, sizeof *summary);
    if (!tag) {
        return;
    }
    if (tag->kind == BOARD_NFC_A && tag->type == BOARD_NFC_T_TYPE4) {
        if (type4a_history(summary, tag, dump, size)) {
            return;
        }
    }
    if (!dump || !size) {
        return;
    }
    if (tag->type == BOARD_NFC_T_TYPE4 && (tag->kind == BOARD_NFC_A || tag->kind == BOARD_NFC_B)) {
        if (tag->files_read) {
            calypso_t card = {.out = summary};
            if (flipper_nfc_file_content_each(dump, size, parse_calypso, &card) && summary->profile) {
                calypso_summary(&card);
            }
        }
        return;
    }
    if (tag->kind == BOARD_NFC_ST25TB) {
        parse_intertic(summary, tag, dump, size);
        return;
    }
    if (tag->kind == BOARD_NFC_F) {
        parse_felica(summary, tag, dump, size);
        return;
    }
    if (tag->kind != BOARD_NFC_A) {
        return;
    }
    if (tag->type == BOARD_NFC_T_DESFIRE) {
        desfire_profile(summary, dump, size);
    } else if (tag->type == BOARD_NFC_T_CLASSIC && (tag->blocks == 64 || tag->blocks == 256) &&
               size == (size_t)tag->blocks * 16) {
        classic_parse(summary, tag, dump);
    } else if (tag->type == BOARD_NFC_T_ULTRALIGHT) {
        parse_tianjin(summary, tag, dump, size);
    }
}
