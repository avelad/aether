/* Read-only interpretation of captured transport card records. */
#pragma once
#include "board.h"

typedef enum { TRANSIT_NONE, TRANSIT_BIP, TRANSIT_TROIKA, TRANSIT_OPAL, TRANSIT_ITSO } nfc_transit_profile_t;
typedef enum {
    TRANSIT_BALANCE, TRANSIT_TRIPS_LEFT, TRANSIT_TRIPS_USED, TRANSIT_WEEKLY,
    TRANSIT_VALID_FROM, TRANSIT_VALID_TO, TRANSIT_USE_BEFORE, TRANSIT_EXPIRY,
    TRANSIT_TRANSFER_END, TRANSIT_LAST_TRANSACTION, TRANSIT_TOP_UP, TRANSIT_FARE,
} nfc_transit_field_t;
typedef enum { TRANSIT_MAIN, TRANSIT_METRO, TRANSIT_EDINY, TRANSIT_TAT } nfc_transit_section_t;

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
} nfc_transit_row_t;

typedef struct {
    nfc_transit_profile_t profile;
    char card_number[20];
    unsigned count;
    nfc_transit_row_t rows[15];
} nfc_transit_t;

const char *nfc_transit_name(nfc_transit_profile_t profile);
void nfc_transit_parse(const board_nfc_tag_t *tag, const uint8_t *dump, size_t size,
                       nfc_transit_t *summary);
