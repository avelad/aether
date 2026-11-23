/* Read-only interpretation of captured transport card records. */
#pragma once
#include "board.h"

typedef enum {
    TRANSIT_NONE,
    TRANSIT_BIP,
    TRANSIT_TROIKA,
    TRANSIT_OPAL,
    TRANSIT_ITSO,
    TRANSIT_CLIPPER,
    TRANSIT_PODOROZHNIK,
    TRANSIT_MYKI,
    TRANSIT_TIANJIN,
    TRANSIT_MOSCOW_SOCIAL,
    TRANSIT_ZARAGOZA_BUS,
    TRANSIT_LAZO,
    TRANSIT_RENFE_VALENCIA,
    TRANSIT_TMOBILITAT,
    TRANSIT_CRTM,
    TRANSIT_RENFE,
    TRANSIT_CHARLIE,
    TRANSIT_GO_CARD,
    TRANSIT_METROMONEY,
    TRANSIT_SMARTRIDER,
    TRANSIT_TWO_CITIES,
    TRANSIT_UMARSH,
    TRANSIT_NOL,
    TRANSIT_INTERTIC,
    TRANSIT_TMONEY,
    TRANSIT_JAPAN_IC,
    TRANSIT_OCTOPUS,
    TRANSIT_NAVIGO,
    TRANSIT_OPUS,
    TRANSIT_RAV_KAV,
} nfc_transit_profile_t;
typedef enum {
    TRANSIT_BALANCE,
    TRANSIT_TRIPS_LEFT,
    TRANSIT_TRIPS_USED,
    TRANSIT_WEEKLY,
    TRANSIT_VALID_FROM,
    TRANSIT_VALID_TO,
    TRANSIT_USE_BEFORE,
    TRANSIT_EXPIRY,
    TRANSIT_TRANSFER_END,
    TRANSIT_LAST_TRANSACTION,
    TRANSIT_TOP_UP,
    TRANSIT_FARE,
    TRANSIT_LAST_RIDE,
    TRANSIT_SALE_DATE,
    TRANSIT_RIDE,
    TRANSIT_TRANSACTION,
} nfc_transit_field_t;
typedef enum {
    TRANSIT_MAIN,
    TRANSIT_METRO,
    TRANSIT_EDINY,
    TRANSIT_TAT,
    TRANSIT_GROUND,
    TRANSIT_PASS_1,
    TRANSIT_PASS_2,
    TRANSIT_PODOROZHNIK_WALLET,
    TRANSIT_TROIKA_WALLET,
    TRANSIT_CALYPSO_PASS_1,
    TRANSIT_CALYPSO_PASS_2,
    TRANSIT_CALYPSO_PASS_3,
    TRANSIT_CALYPSO_PASS_4,
} nfc_transit_section_t;

typedef struct {
    uint16_t year;
    uint8_t month, day, hour, minute, second;
    bool timed;
} nfc_transit_date_t;

typedef struct {
    nfc_transit_field_t field;
    nfc_transit_section_t section;
    int32_t number;
    nfc_transit_date_t date;
    uint16_t agency;
} nfc_transit_row_t;

typedef struct {
    nfc_transit_profile_t profile;
    char card_number[20];
    unsigned count;
    nfc_transit_row_t rows[18];
} nfc_transit_t;

const char *nfc_transit_name(nfc_transit_profile_t profile);
const char *nfc_transit_clipper_agency(uint16_t agency);
void nfc_transit_parse(const board_nfc_tag_t *tag, const uint8_t *dump, size_t size, nfc_transit_t *summary);
