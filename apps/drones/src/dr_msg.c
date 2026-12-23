#include "dr_msg.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

/* A message's bytes from its selector on, as in the published specification
 * of the encrypted one's inside (docs/apps/DRONES.md): the open one is laid
 * out the same, up to the product code. */
enum {
    AT_STATE = 4,
    AT_SERIAL = 6,
    AT_LON = 22,
    AT_LAT = 26,
    AT_HEIGHT = 32, /* decimetres */
    AT_NORTH = 34,  /* cm/s */
    AT_EAST = 36,
    AT_PILOT_LAT = 50,
    AT_PILOT_LON = 54,
    AT_PRODUCT = 66,
    OPEN_LENGTH = 88,
};
enum {
    STATE_SERIAL = 1 << 1,
    STATE_MOTORS = 1 << 4,
    STATE_IN_AIR = 1 << 5,
    STATE_POSITION = 1 << 6,
    STATE_HEIGHT = 1 << 8,
    STATE_SPEED = 1 << 9,
    STATE_PILOT = 1 << 12,
};

static uint32_t le(const uint8_t *p, int n)
{
    uint32_t v = 0;
    while (n--) {
        v = v << 8 | p[n];
    }
    return v;
}
/* Radians x 10^7 to degrees. */
static bool place(const uint8_t *lat, const uint8_t *lon, double *to_lat, double *to_lon)
{
    const int32_t a = (int32_t)le(lat, 4);
    const int32_t b = (int32_t)le(lon, 4);
    *to_lat = a / 174532.9252;
    *to_lon = b / 174532.9252;
    return (a || b) && fabs(*to_lat) <= 90 && fabs(*to_lon) <= 180;
}

static void open_message(const uint8_t *p, dr_msg_t *m)
{
    const uint32_t state = le(p + AT_STATE, 2);
    m->kind = DR_MSG_OPEN;
    if (state & STATE_SERIAL) {
        /* Padded with zeros; a Mini 2 was heard with a space before them. */
        int end = 0;
        for (int i = 0; i < 16 && p[AT_SERIAL + i]; i++) {
            const uint8_t c = p[AT_SERIAL + i];
            m->serial[i] = (char)(c >= 0x20 && c < 0x7f ? c : '?');
            end = c == ' ' ? end : i + 1;
        }
        m->serial[end] = '\0';
    }
    m->product = p[AT_PRODUCT];
    m->motors = state & STATE_MOTORS;
    m->in_air = state & STATE_IN_AIR;
    m->has_height = state & STATE_HEIGHT;
    m->height_m = (float)(int16_t)le(p + AT_HEIGHT, 2) / 10;
    m->has_speed = state & STATE_SPEED;
    const float north = (float)(int16_t)le(p + AT_NORTH, 2) / 100;
    const float east = (float)(int16_t)le(p + AT_EAST, 2) / 100;
    m->speed_ms = sqrtf(north * north + east * east);
    m->has_position = place(p + AT_LAT, p + AT_LON, &m->lat, &m->lon) && state & STATE_POSITION;
    m->has_pilot =
        place(p + AT_PILOT_LAT, p + AT_PILOT_LON, &m->pilot_lat, &m->pilot_lon) && state & STATE_PILOT;
}

void dr_parse(dr_code_t code, const uint8_t block[DR_BLOCK], dr_msg_t *m)
{
    *m = (dr_msg_t){0};
    if (code == DR_CODE_BAD) {
        return;
    }
    /* Its length, the message, a CRC16 of both and zeros. The newer drones'
     * empty frames have four bytes at the end that never change. */
    const int length = block[0];
    if (!length) {
        m->kind = DR_MSG_EMPTY;
        for (int i = 0; i < DR_BLOCK - 4; i++) {
            if (block[i]) {
                m->kind = DR_MSG_OTHER;
            }
        }
        return;
    }
    m->kind = DR_MSG_OTHER;
    if (length + 3 > DR_BLOCK || dr_crc16(block, length + 1) != le(block + length + 1, 2)) {
        return;
    }
    const uint8_t *p = block + 1;
    if (length >= 9 && ((p[0] == 0x13 && !memcmp(p + 1, "CRYP", 4)) ||
                        ((p[0] == 0x10 || p[0] == 0x11) && !memcmp(p + 1, "INFP", 4)))) {
        m->kind = DR_MSG_ENCRYPTED;
        memcpy(m->session, p + 5, sizeof m->session);
    } else if (p[0] == 0x10 && length == OPEN_LENGTH) {
        open_message(p, m);
    }
}

/* Product codes from DroneSecurity's list (RUB-SysSec, NDSS 2023), 84 from
 * the specification's author; the
 * generation, where the maker's specifications of that aircraft name it. */
static const struct {
    uint8_t product;
    uint8_t generation;
    const char *name;
} MODELS[] = {
    {16, 0, "Mavic Pro"},
    {17, 0, "Inspire 2"},
    {18, 0, "Phantom 4 Pro"},
    {21, 0, "Spark"},
    {24, 0, "Mavic Air"},
    {25, 0, "Matrice 200"},
    {26, 0, "Phantom 4"},
    {28, 0, "Matrice 210"},
    {35, 0, "Phantom 4 RTK"},
    {36, 0, "Phantom 4 Pro V2"},
    {41, 2, "Mavic 2"},
    {44, 0, "Matrice 200 V2"},
    {51, 0, "Mavic 2 Enterprise"},
    {53, 0, "Mavic Mini"},
    {58, 2, "Mavic Air 2"},
    {60, 0, "Matrice 300 RTK"},
    {61, 0, "FPV"},
    {63, 2, "Mini 2"},
    {66, 3, "Air 2S"},
    {67, 3, "Matrice 30"},
    {68, 3, "Mavic 3"},
    {69, 2, "Mavic 2 Enterprise Advanced"},
    {70, 0, "Mini SE"},
    {84, 3, "Mavic 3 Pro"},
};
#define MODEL_COUNT ((int)(sizeof MODELS / sizeof MODELS[0]))

const char *dr_model(uint8_t product)
{
    for (int i = 0; i < MODEL_COUNT; i++) {
        if (MODELS[i].product == product) {
            return MODELS[i].name;
        }
    }
    return NULL;
}
int dr_generation(uint8_t product)
{
    for (int i = 0; i < MODEL_COUNT; i++) {
        if (MODELS[i].product == product) {
            return MODELS[i].generation;
        }
    }
    return 0;
}

float dr_distance_m(double lat1, double lon1, double lat2, double lon2)
{
    const double rad = 3.14159265358979 / 180;
    const double y = (lat2 - lat1) * rad;
    const double lon = lon2 - lon1;
    const double x = (lon - 360 * floor(lon / 360 + .5)) * rad * cos((lat1 + lat2) / 2 * rad);
    return (float)(sqrt(x * x + y * y) * 6371008.8);
}
