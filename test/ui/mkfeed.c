/* Bridge feed lines for the UI tests, encoded by libopendroneid itself.
 *
 * Using the reference encoder rather than hand-written bytes keeps the input
 * honest: if our idea of the wire format were wrong, hand-written bytes would
 * be wrong the same way and the test would agree with the bug.
 *
 * A real transmitter rotates through four technologies every two minutes, so it
 * is out of BLE reach for six minutes in eight. Nothing repeatable can be built
 * on that; this is what makes the aircraft screens testable at all.
 *
 *   mkfeed two       two aircraft, 880 m apart, both airborne
 *   mkfeed rotate    one aircraft that changes address mid-flight
 *   mkfeed malformed truncated and hostile containers
 */
#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include "opendroneid.h"

static void emit(const char *addr, int rssi, const uint8_t *msg)
{
    /* AD: len, type 0x16 (service data, 16-bit UUID), UUID FFFA, app 0x0D, counter */
    static uint8_t counter = 0;
    uint8_t ad[64];
    size_t n = 0;
    ad[n++] = 1 + 2 + 1 + 1 + 25;
    ad[n++] = 0x16;
    ad[n++] = 0xFA;
    ad[n++] = 0xFF;
    ad[n++] = 0x0D;
    ad[n++] = counter++;
    memcpy(ad + n, msg, 25);
    n += 25;
    printf("B\t%s\t%d\t0\t", addr, rssi);
    for (size_t i = 0; i < n; i++) {
        printf("%02x", ad[i]);
    }
    printf("\n");
}

static void emit_raw(const char *addr, int rssi, const uint8_t *ad, size_t n)
{
    printf("B\t%s\t%d\t0\t", addr, rssi);
    for (size_t i = 0; i < n; i++) {
        printf("%02x", ad[i]);
    }
    printf("\n");
}

int main(int argc, char **argv)
{
    const char *what = argc > 1 ? argv[1] : "two";
    printf("# synthetic feed: %s — encoded by libopendroneid\n", what);
    printf("S\tble\t1\n");

    if (!strcmp(what, "story")) {
        /* Two aircraft AND a findable tag, so one run can walk the whole story:
         * something appears, it is announced, you go and look at it, and the
         * tracker watch is running underneath the while. */
        const uint8_t findmy[] = {
            0x07, 0xFF, 0x4C, 0x00,   /* manufacturer data, Apple */
            0x12, 0x19, 0x00, 0x00    /* Find My accessory, separated */
        };
        emit_raw("a1:b2:c3:d4:e5:f6", -55, findmy, sizeof findmy);

        /* And one aircraft heard ONLY by Location — no Basic ID, so it has no
         * UAS ID and is keyed by its address instead. This is the case that
         * caught out three separate screens: the list skipped it, the detail
         * called it "unknown", and the map card matched nothing. An aircraft
         * that has not said its name yet is still an aircraft. */
        ODID_Location_data nl;
        memset(&nl, 0, sizeof nl);
        nl.Status = ODID_STATUS_AIRBORNE;
        nl.Direction = 15.0f;
        nl.SpeedHorizontal = 4.0f;
        nl.Latitude = 40.4190;
        nl.Longitude = -3.7050;
        nl.AltitudeBaro = 690.0f;
        nl.AltitudeGeo = 691.0f;
        nl.HeightType = ODID_HEIGHT_REF_OVER_TAKEOFF;
        nl.Height = 90.0f;
        nl.HorizAccuracy = ODID_HOR_ACC_3_METER;
        nl.VertAccuracy = ODID_VER_ACC_3_METER;
        nl.SpeedAccuracy = ODID_SPEED_ACC_1_METERS_PER_SECOND;
        nl.TSAccuracy = ODID_TIME_ACC_0_5_SECOND;
        nl.TimeStamp = 200.0f;
        ODID_Location_encoded nle;
        if (encodeLocationMessage(&nle, &nl) != ODID_SUCCESS) {
            return 1;
        }
        emit("de:ad:be:ef:00:99", -90, (const uint8_t *)&nle);

        what = "two";                 /* then fall through to the named pair */
    }

    if (!strcmp(what, "malformed")) {
        /* Every one of these must reach the parser and be refused. A scanner
         * that trusts a length field is a scanner somebody can crash. */
        const uint8_t truncated[] = {0x1e, 0x16, 0xfa, 0xff, 0x0d, 0x00, 0x02}; /* claims 30, has 7 */
        const uint8_t overlong[] = {0xff, 0x16, 0xfa, 0xff, 0x0d, 0x00, 0x02, 0x12}; /* length past the end */
        const uint8_t wrong_uuid[] = {0x1e, 0x16, 0xaa, 0xbb, 0x0d, 0x00, 0x02, 0x12}; /* not 0xFFFA */
        const uint8_t empty_ad[] = {0x00};
        emit_raw("aa:bb:cc:00:00:11", -50, truncated, sizeof truncated);
        emit_raw("aa:bb:cc:00:00:12", -50, overlong, sizeof overlong);
        emit_raw("aa:bb:cc:00:00:13", -50, wrong_uuid, sizeof wrong_uuid);
        emit_raw("aa:bb:cc:00:00:14", -50, empty_ad, sizeof empty_ad);
        return 0;
    }

    struct {
        const char *addr;
        const char *id;
        double lat, lon;
        float h, spd, dir;
        int rssi;
    } A[2] = {
        {"aa:bb:cc:00:00:01", "SYNTH-ALPHA-0001", 40.4168, -3.7038, 62.0f, 7.5f, 90.0f, -48},
        {"aa:bb:cc:00:00:02", "SYNTH-BRAVO-0002", 40.4172, -3.6928, 118.0f, 3.0f, 250.0f, -71},
    };

    /* One aircraft seen on two addresses: rid_table must fold them into one
     * row, and must NOT announce the second as a new arrival. */
    bool rotate = !strcmp(what, "rotate");
    for (int i = 0; i < 2; i++) {
        if (rotate) {
            A[i].lat = A[0].lat, A[i].lon = A[0].lon;
        }
        ODID_BasicID_data b;
        memset(&b, 0, sizeof b);
        b.UAType = ODID_UATYPE_HELICOPTER_OR_MULTIROTOR;
        b.IDType = ODID_IDTYPE_SERIAL_NUMBER;
        strncpy(b.UASID, rotate ? A[0].id : A[i].id, sizeof b.UASID - 1);
        ODID_BasicID_encoded be;
        if (encodeBasicIDMessage(&be, &b) != ODID_SUCCESS) {
            fprintf(stderr, "basic %d\n", i);
            return 1;
        }
        emit(A[i].addr, A[i].rssi, (const uint8_t *)&be);

        ODID_Location_data l;
        memset(&l, 0, sizeof l);
        l.Status = ODID_STATUS_AIRBORNE;
        l.Direction = A[i].dir;
        l.SpeedHorizontal = A[i].spd;
        l.SpeedVertical = 0.0f;
        l.Latitude = A[i].lat;
        l.Longitude = A[i].lon;
        l.AltitudeBaro = A[i].h + 600.0f;
        l.AltitudeGeo = A[i].h + 601.0f;
        l.HeightType = ODID_HEIGHT_REF_OVER_TAKEOFF;
        l.Height = A[i].h;
        l.HorizAccuracy = ODID_HOR_ACC_3_METER;
        l.VertAccuracy = ODID_VER_ACC_3_METER;
        l.SpeedAccuracy = ODID_SPEED_ACC_1_METERS_PER_SECOND;
        l.TSAccuracy = ODID_TIME_ACC_0_5_SECOND;
        l.TimeStamp = 100.0f + i;
        ODID_Location_encoded le;
        if (encodeLocationMessage(&le, &l) != ODID_SUCCESS) {
            fprintf(stderr, "loc %d\n", i);
            return 1;
        }
        emit(A[i].addr, A[i].rssi, (const uint8_t *)&le);
    }
    return 0;
}
