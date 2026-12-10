// PC test of the firmware's YSF GPS codec (src/services/ysf_gps.c): the position packets in the
// DT fields of DN and V/D mode 1. Build and run:
//
//   gcc -O2 -Wall -Wextra -Isrc/services ysf/c/ysf_gps_test.c src/services/ysf_gps.c -o /tmp/ysf_gps_test
//   /tmp/ysf_gps_test
//
// The two vectors are real captures (a DMR2YSF/YSFGateway log and a zero position); the encoder is
// checked against the first 14 bytes of the first one and by round-trip.
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>

#include "ysf_gps.h"

static int failures;

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("FAIL: %s\n", what);
        failures++;
    }
}

static void check_near(int32_t got, int32_t want, int32_t tolerance, const char *what)
{
    int32_t diff = got - want;

    if ((diff < -tolerance) || (diff > tolerance)) {
        printf("FAIL: %s: got %ld want %ld\n", what, (long)got, (long)want);
        failures++;
    }
}

static void test_decode(const char *name, const uint8_t *packet, unsigned len, int32_t lat, int32_t lon)
{
    int32_t got_lat = 0;
    int32_t got_lon = 0;

    check(ysf_gps_decode(packet, len, &got_lat, &got_lon), name);
    check_near(got_lat, lat, 20, name);
    check_near(got_lon, lon, 20, name);
}

int main(void)
{
    // Real capture: 40.5375 N, 105.1198 W.
    static const uint8_t real[20] = {0x1D, 0x22, 0x62, 0x5F, 0x29, 0x54, 0x30, 0x53,
                                     0x52, 0x52, 0x55, 0x71, 0x5F, 0x2F, 0x6C, 0x21,
                                     0x52, 0x20, 0x03, 0xFA};
    // A zero position (a station without a fix): decodes, the caller shows nothing for 0,0.
    static const uint8_t zero[20] = {0x7E, 0x22, 0x62, 0x5F, 0x29, 0x50, 0x30, 0x50,
                                     0x50, 0x50, 0x30, 0x76, 0x58, 0x1C, 0x6C, 0x20,
                                     0x1C, 0x20, 0x03, 0xDF};
    static const int32_t positions[][2] = {
        {0, 0}, {4053750, -10511983}, {-3460370, -5838160}, {5150000, -120000}, {8990000, 17990000},
        {-8990000, -17990000},
    };
    uint8_t encoded[YSF_GPS_DT_LEN];
    uint8_t bad[20];
    int32_t lat;
    int32_t lon;

    test_decode("real capture", real, sizeof(real), 4053750, -10511983);
    test_decode("zero capture", zero, sizeof(zero), 0, 0);

    // The encoder against the real capture's first 14 bytes (the rest are the fields the gateways
    // ignore and the sum, which differ from that particular radio's).
    check(ysf_gps_encode(4053750, -10511983, encoded), "encode real");
    // Byte 0 is the message's first byte: not documented, the gateways ignore it (0x19 here,
    // 0x1D in that particular capture). Compare from the signature on.
    for (int i = 1; i < 14; i++) {
        if (encoded[i] != real[i]) {
            printf("FAIL: encode byte %d: %02X want %02X\n", i, encoded[i], real[i]);
            failures++;
        }
    }
    check(ysf_gps_decode(encoded, sizeof(encoded), &lat, &lon), "decode own encoding");
    check_near(lat, 4053750, 20, "own encoding lat");
    check_near(lon, -10511983, 20, "own encoding lon");

    // Round-trip.
    for (unsigned i = 0; i < sizeof(positions) / sizeof(positions[0]); i++) {
        check(ysf_gps_encode(positions[i][0], positions[i][1], encoded), "encode round-trip");
        check(ysf_gps_decode(encoded, sizeof(encoded), &lat, &lon), "decode round-trip");
        check_near(lat, positions[i][0], 20, "round-trip lat");
        check_near(lon, positions[i][1], 20, "round-trip lon");
    }

    // A corrupt sum and an out-of-range position are refused.
    for (int i = 0; i < 20; i++) {
        bad[i] = real[i];
    }
    bad[19] ^= 0x01;
    check(!ysf_gps_decode(bad, sizeof(bad), &lat, &lon), "bad sum");
    check(!ysf_gps_encode(9000000, 0, encoded), "90 degrees");
    check(!ysf_gps_encode(0, 18000000, encoded), "180 degrees");

    // DN: DT1 in FN6, DT2 in FN7.
    check(ysf_gps_encode(-3460370, -5838160, encoded), "encode DN");
    ysf_gps_reset();
    check(!ysf_gps_add_vd2(6, 7, encoded, &lat, &lon), "DN DT1 only");
    check(ysf_gps_add_vd2(7, 7, encoded + 10, &lat, &lon), "DN DT2");
    check_near(lat, -3460370, 20, "DN lat");
    check_near(lon, -5838160, 20, "DN lon");

    // V/D mode 1: 20 bytes in FN3, FT=3.
    check(ysf_gps_encode(5150000, -120000, encoded), "encode VD1");
    ysf_gps_reset();
    check(ysf_gps_add_vd1(3, 3, encoded, &lat, &lon), "VD1");
    check_near(lat, 5150000, 20, "VD1 lat");
    check_near(lon, -120000, 20, "VD1 lon");

    if (failures == 0) {
        printf("ysf_gps_test: all checks passed\n");
    }
    return failures ? 1 : 0;
}
