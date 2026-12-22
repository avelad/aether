/* Operators by network code (cl_plan.h), from ITU-T E.212's national lists. */
#include "cl_plan.h"

#include <stdio.h>

typedef struct {
    uint16_t mcc, mnc;
    const char *name;
} op_t;
static const op_t OPS[] = {
    {202, 1, "Cosmote"},
    {202, 5, "Vodafone"},
    {202, 10, "Nova"},
    {204, 4, "Vodafone"},
    {204, 8, "KPN"},
    {204, 16, "Odido"},
    {204, 20, "Odido"},
    {206, 1, "Proximus"},
    {206, 10, "Orange"},
    {206, 20, "BASE"},
    {208, 1, "Orange"},
    {208, 10, "SFR"},
    {208, 15, "Free"},
    {208, 20, "Bouygues"},
    {214, 1, "Vodafone"},
    {214, 3, "Orange"},
    {214, 4, "Yoigo"},
    {214, 7, "Movistar"},
    {214, 22, "DIGI"},
    {222, 1, "TIM"},
    {222, 10, "Vodafone"},
    {222, 50, "Iliad"},
    {222, 88, "WindTre"},
    {222, 99, "WindTre"},
    {226, 1, "Vodafone"},
    {226, 3, "Telekom"},
    {226, 5, "DIGI"},
    {226, 10, "Orange"},
    {228, 1, "Swisscom"},
    {228, 2, "Sunrise"},
    {228, 3, "Salt"},
    {230, 1, "T-Mobile"},
    {230, 2, "O2"},
    {230, 3, "Vodafone"},
    {232, 1, "A1"},
    {232, 3, "Magenta"},
    {232, 5, "Drei"},
    {232, 10, "Drei"},
    {234, 10, "O2"},
    {234, 15, "Vodafone"},
    {234, 20, "Three"},
    {234, 30, "EE"},
    {234, 33, "EE"},
    {238, 1, "TDC"},
    {238, 2, "Telenor"},
    {238, 6, "3"},
    {238, 20, "Telia"},
    {240, 1, "Telia"},
    {240, 2, "Tre"},
    {240, 7, "Tele2"},
    {242, 1, "Telenor"},
    {242, 2, "Telia"},
    {242, 14, "ice"},
    {244, 5, "Elisa"},
    {244, 12, "DNA"},
    {244, 91, "Telia"},
    {260, 1, "Plus"},
    {260, 2, "T-Mobile"},
    {260, 3, "Orange"},
    {260, 6, "Play"},
    {262, 1, "Telekom"},
    {262, 2, "Vodafone"},
    {262, 3, "O2"},
    {262, 23, "1&1"},
    {268, 1, "Vodafone"},
    {268, 3, "NOS"},
    {268, 6, "MEO"},
    {272, 1, "Vodafone"},
    {272, 2, "Three"},
    {272, 3, "eir"},
    {272, 5, "Three"},
    {302, 220, "Telus"},
    {302, 610, "Bell"},
    {302, 720, "Rogers"},
    {310, 260, "T-Mobile"},
    {310, 410, "AT&T"},
    {311, 480, "Verizon"},
    {334, 20, "Telcel"},
    {334, 50, "AT&T"},
    {440, 10, "docomo"},
    {440, 11, "Rakuten"},
    {440, 20, "SoftBank"},
    {440, 50, "au"},
    {440, 51, "au"},
    {505, 1, "Telstra"},
    {505, 2, "Optus"},
    {505, 3, "Vodafone"},
    {724, 2, "TIM"},
    {724, 3, "TIM"},
    {724, 4, "TIM"},
    {724, 5, "Claro"},
    {724, 6, "Vivo"},
    {724, 10, "Vivo"},
    {724, 11, "Vivo"},
    {730, 1, "Entel"},
    {730, 2, "Movistar"},
    {730, 3, "Claro"},
    {730, 9, "WOM"},
};

void cl_network(uint16_t mcc, uint16_t mnc, uint8_t digits, char *out, size_t cap)
{
    snprintf(out, cap, digits == 3 ? "%03u-%03u" : "%03u-%02u", mcc, mnc);
}
void cl_operator(uint16_t mcc, uint16_t mnc, uint8_t digits, char *out, size_t cap)
{
    for (unsigned i = 0; i < sizeof OPS / sizeof OPS[0]; i++) {
        if (OPS[i].mcc == mcc && OPS[i].mnc == mnc) {
            snprintf(out, cap, "%s", OPS[i].name);
            return;
        }
    }
    cl_network(mcc, mnc, digits, out, cap);
}
