// APRS packets received (src/services/aprs_parse.c, #381): what it keeps from frames it was not made for. Frames from
// tools/aprs/aprs_parse_check.py (APRS 1.0.1: uncompressed with and without time, compressed, Mic-E, status, message).
// - injection: every cut and every value of every octet, each copy in a buffer of exactly its length (the sanitizer
//   build sees a read past it): the call and the text end within their arrays
// - past_the_ends: a position past a pole or the date line (APRS 1.0.1 ch. 6: latitude 0 - 90 degrees, longitude
//   0 - 180, minutes under 60; ch. 9: the compressed values that decode past them) is not kept as one, nor one with
//   60 minutes or more
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aprs_parse.h"
#include "scenario.h"

static int unhex(const char *h, uint8_t *out, int max)
{
    int n = 0;
    unsigned v;

    while ((n < max) && h[0] && h[1] && (sscanf(h, "%2x", &v) == 1)) {
        out[n++] = (uint8_t)v;
        h += 2;
    }
    return n;
}

static bool parse_copy(const uint8_t *frame, int n, aprs_packet_t *a)
{
    uint8_t *copy = malloc((size_t)((n > 0) ? n : 1));
    bool ok;

    memcpy(copy, frame, (size_t)n);
    ok = aprs_parse(copy, n, a);
    free(copy);
    return ok;
}

static long bad_strings;
static long runs;

static void parsed(const uint8_t *frame, int n)
{
    aprs_packet_t a;

    memset(&a, 0x55, sizeof(a)); // no 0 left by chance
    if (parse_copy(frame, n, &a) &&
        ((memchr(a.call, 0, sizeof(a.call)) == NULL) || (memchr(a.text, 0, sizeof(a.text)) == NULL))) {
        bad_strings++;
    }
    runs++;
}

static const char *const FRAMES[] = {
    // BG8AM-9 uncompressed, course / speed; VK2ABC with time, south / east, PHG; N0CALL compressed
    "82a09e8e6e6e60848e70829a407303f021343334392e37374e2f30373933332e3235573e3132332f3034354f70656e444d522074657374",
    "82a0a4a6404060ac966482848660ae92888a62406303f0403039323334357a333335312e3530535c31353131322e3235452350484735313332"
    "205379646e65792064696769",
    "82a0a4a64040609c60868298986103f0212f354c21213c2a65373e37505b636f6d70726573736564",
    // Mic-E north / west, Kenwood marks; south / east, Yaesu suffix
    "a866a8b26eae60849066b0b2b46f03f0606b3d351c1c1c3e2f3e4f70656e444d52206d6f62696c653d",
    "a666aa62aa6060849066b0b2b46f03f0604f28351c1c1c3e2f602234547d48656c6c6f5f25",
    // a status; a message
    "82a0a4a6404060848e70829a406103f03e4f6e20616972203433382e353030",
    "82a0a4a6404060848e70829a406103f03a5641334250462020203a48656c6c6f2074686572657b3132",
};

static void injection(void)
{
    uint8_t frame[256];
    uint8_t mutant[256];

    for (size_t i = 0; i < sizeof(FRAMES) / sizeof(FRAMES[0]); i++) {
        int n = unhex(FRAMES[i], frame, (int)sizeof(frame));

        for (int length = 0; length <= n; length++) {
            parsed(frame, length);
        }
        for (int at = 0; at < n; at++) {
            for (int value = 0; value < 256; value++) {
                memcpy(mutant, frame, (size_t)n);
                mutant[at] = (uint8_t)value;
                parsed(mutant, n);
            }
        }
    }
    check("the call or the text not ended within its array", bad_strings == 0);
    check("frames parsed", runs > 10000);
}

// A frame's position, if one was kept: within the Earth's ranges
static void on_earth(const char *what, const char *hex)
{
    uint8_t frame[256];
    int n = unhex(hex, frame, (int)sizeof(frame));
    aprs_packet_t a;
    bool ok = parse_copy(frame, n, &a) && a.has_position;

    if (ok && ((a.lat_e6 < -90000000) || (a.lat_e6 > 90000000) || (a.lon_e6 < -180000000) ||
               (a.lon_e6 > 180000000))) {
        printf("FAIL %s: kept at %.6f %.6f\n", what, a.lat_e6 / 1e6, a.lon_e6 / 1e6);
        failures++;
    }
}

// A frame whose position is not one: not kept as a position
static void no_position(const char *what, const char *hex)
{
    uint8_t frame[256];
    int n = unhex(hex, frame, (int)sizeof(frame));
    aprs_packet_t a;

    if (parse_copy(frame, n, &a) && a.has_position) {
        printf("FAIL %s: kept at %.6f %.6f\n", what, a.lat_e6 / 1e6, a.lon_e6 / 1e6);
        failures++;
    }
}

static void past_the_ends(void)
{
    // N0CALL>APRS "!9130.00N/07500.00W>past the pole", "!4500.00N/18130.00W>past the date line"
    on_earth("uncompressed 91 30' N",
             "82a0a4a64040609c60868298986103f021393133302e30304e2f30373530302e3030573e706173742074686520706f6c65");
    on_earth("uncompressed 181 30' W", "82a0a4a64040609c60868298986103f021343530302e30304e2f31383133302e3030573e7061737420"
                                      "7468652064617465206c696e65");
    // Mic-E 91 30' N 75 W (destination Y1SP0P)
    on_earth("Mic-E 91 30' N", "b262a6a060a0609c60868298986103f06067581c1c1c1c3e2f3e78");
    // compressed "!/{{{{{{{{>  x": the largest base 91 values, 90.02 S 180.04 E
    on_earth("compressed past the ends", "82a0a4a64040609c60868298986103f0212f7b7b7b7b7b7b7b7b3e202078");
    // "!4575.00N/07500.00W>minutes past 60": 75 minutes
    no_position("uncompressed 45 75' N", "82a0a4a64040609c60868298986103f021343537352e30304e2f30373530302e3030573e6d696e"
                                       "757465732070617374203630");
}

static const scenario_t scenarios[] = {
    {"injection", injection},
    {"past_the_ends", past_the_ends},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, NULL);
}
