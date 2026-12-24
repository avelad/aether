#include "sky_radio.h"

#include <stddef.h>

const sky_radio_t SKY_RADIO[SKY_RADIOS] = {
    {57166, true, "METEOR-M2 3", {{.down = 137900, .kind = SKY_TX_LRPT, .mode = "LRPT, 72/80 kbit/s"},
        {.down = 137100, .kind = SKY_TX_LRPT_2, .mode = "LRPT, 72/80 kbit/s"},
        {.down = 1700000, .kind = SKY_TX_HRPT, .mode = "HRPT"}}},
    {59051, true, "METEOR-M2 4", {{.down = 137900, .kind = SKY_TX_LRPT, .mode = "LRPT, 72/80 kbit/s"},
        {.down = 137100, .kind = SKY_TX_LRPT_2, .mode = "LRPT, 72/80 kbit/s"},
        {.down = 1700000, .kind = SKY_TX_HRPT, .mode = "HRPT"}}},
    {38771, true, "MetOp-B", {{.down = 1701300, .kind = SKY_TX_HRPT, .mode = "AHRPT"}}},
    {43689, true, "MetOp-C", {{.down = 1701300, .kind = SKY_TX_HRPT, .mode = "AHRPT"}}},
    {43013, true, "NOAA-20", {{.down = 7812000, .kind = SKY_TX_XBAND, .mode = "QPSK, 15 Mbaud"}}},
    {25544, false, "ISS", {{.down = 437800, .up = 145990, .kind = SKY_TX_REPEATER, .tone = true, .mode = "FM"},
        {.down = 145800, .kind = SKY_TX_VOICE, .mode = "FM"},
        {.down = 145825, .up = 145825, .kind = SKY_TX_APRS, .mode = "AFSK, 1200 baud"},
        {.down = 437550, .kind = SKY_TX_SSTV, .mode = "Robot 36"}}},
    {7530, false, "AO-7", {{.down = 145925, .down_to = 145975, .up = 432125, .up_to = 432175, .kind = SKY_TX_LINEAR,
        .mode = "SSB, CW"}, {.down = 145978, .kind = SKY_TX_BEACON, .mode = "CW"}}},
    {24278, false, "FO-29", {{.down = 435800, .down_to = 435900, .up = 145900, .up_to = 146000, .kind = SKY_TX_LINEAR,
        .mode = "SSB, CW"}, {.down = 435795, .kind = SKY_TX_BEACON, .mode = "CW"}}},
    {44909, false, "RS-44", {{.down = 435610, .down_to = 435670, .up = 145935, .up_to = 145995, .kind = SKY_TX_LINEAR,
        .mode = "SSB, CW"}, {.down = 435605, .kind = SKY_TX_BEACON, .mode = "CW"}}},
    {39444, false, "AO-73", {{.down = 145950, .down_to = 145970, .up = 435130, .up_to = 435150, .kind = SKY_TX_LINEAR,
        .mode = "SSB, CW"}, {.down = 145935, .kind = SKY_TX_TELEMETRY, .mode = "BPSK, 1200 baud"}}},
    {43803, false, "JO-97", {{.down = 145855, .down_to = 145875, .up = 435100, .up_to = 435120, .kind = SKY_TX_LINEAR,
        .mode = "SSB, CW"}, {.down = 145840, .kind = SKY_TX_TELEMETRY, .mode = "BPSK, 1200 baud"}}},
    {27607, false, "SO-50", {{.down = 436795, .up = 145850, .kind = SKY_TX_REPEATER, .tone = true, .mode = "FM"}}},
    {22825, false, "AO-27", {{.down = 436795, .up = 145850, .kind = SKY_TX_REPEATER, .mode = "FM"}}},
    {43017, false, "AO-91", {{.down = 145960, .up = 435250, .kind = SKY_TX_REPEATER, .mode = "FM"}}},
    {61781, false, "AO-123", {{.down = 435400, .up = 145850, .kind = SKY_TX_REPEATER, .mode = "FM"},
        {.down = 435400, .kind = SKY_TX_TELEMETRY, .mode = "BPSK, 9600 baud"}}},
    {43678, false, "PO-101", {{.down = 145900, .up = 437500, .kind = SKY_TX_REPEATER, .mode = "FM"},
        {.down = 145900, .kind = SKY_TX_BEACON, .mode = "CW"}}},
    {59112, false, "SONATE-2", {{.down = 145825, .up = 145825, .kind = SKY_TX_APRS, .mode = "AFSK, 1200 baud"},
        {.down = 145880, .kind = SKY_TX_SSTV, .mode = "Martin M1"}, {.down = 145840, .kind = SKY_TX_BEACON, .mode = "CW"},
        {.down = 437025, .kind = SKY_TX_TELEMETRY, .mode = "GMSK, 9600 baud"}}},
    {57172, false, "UmKA-1", {{.down = 437625, .kind = SKY_TX_SSTV, .mode = "SSTV"},
        {.down = 437625, .kind = SKY_TX_TELEMETRY, .mode = "GMSK, 4800/9600 baud"}}},
    {14781, false, "UO-11", {{.down = 145825, .kind = SKY_TX_TELEMETRY, .mode = "AFSK, 1200 baud"}}},
    {40908, false, "LilacSat-2", {{.down = 437200, .kind = SKY_TX_BEACON, .mode = "CW"},
        {.down = 437225, .kind = SKY_TX_TELEMETRY, .mode = "GFSK, 4800 baud"}}},
    {39440, false, "LO-74", {{.down = 437445, .kind = SKY_TX_TELEMETRY, .mode = "AFSK, 1200 baud"}}},
};

const sky_radio_t *sky_radio_of(int32_t norad)
{
    for (int i = 0; i < SKY_RADIOS; i++) {
        if (SKY_RADIO[i].norad == norad) {
            return &SKY_RADIO[i];
        }
    }
    return NULL;
}
