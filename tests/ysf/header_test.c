// Literal HC vector from ysf/facts.md §4.1, derived from Yaesu's format and checked against an FTM-400D capture.
#include <stdio.h>
#include <string.h>

#include "ysf_core.h"

static const uint8_t header[] = {
    0xD4, 0x71, 0xC9, 0x63, 0x4D, 0x21, 0x3D, 0x38, 0xA4, 0xBE,
    0x31, 0x21, 0xFC, 0x31, 0x23, 0xCF, 0x82, 0x80, 0xE0, 0x94,
    0x4B, 0xB3, 0x00, 0x76, 0x7C, 0x4F, 0xDC, 0x23, 0x07, 0x28,
    0xF3, 0xF8, 0xFB, 0x1C, 0x18, 0x53, 0x11, 0x81, 0x34, 0xDF,
    0x23, 0x63, 0xC0, 0x17, 0x60, 0x7F, 0x1C, 0x88, 0xBE, 0xA5,
    0xE0, 0x4F, 0xC2, 0x94, 0x26, 0xFF, 0x9B, 0xB9, 0xA8, 0x5A,
    0xBA, 0x46, 0x92, 0x10, 0x14, 0xBE, 0x11, 0xA9, 0x2C, 0xD3,
    0x7A, 0x89, 0x1B, 0x9C, 0x75, 0x75, 0xA8, 0xF7, 0x7F, 0xB8,
    0x11, 0x10, 0xF2, 0xC6, 0x64, 0xF3, 0x08, 0x3E, 0xE8, 0xA7,
    0xC9, 0x94, 0x8F, 0x3D, 0xEF, 0x0E, 0x84, 0x25, 0x1E, 0x49,
    0x94, 0x64, 0x25, 0xB6, 0x06, 0x3C, 0x57, 0x0E, 0x31, 0x51,
    0xBC, 0x13, 0x73, 0xF6, 0x0D, 0xFB, 0xD5, 0x89, 0x01, 0x93,
};

enum { FICH_BEGIN = 20, FICH_END = 120 };
static int failures;

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static void unpack_dibits(uint8_t dibits[YSF_FRAME_DIBITS])
{
    for (unsigned i = 0; i < sizeof(header); i++) {
        for (int j = 0; j < 4; j++) {
            dibits[i * 4 + j] = (uint8_t)((header[i] >> (6 - 2 * j)) & 3);
        }
    }
}

static bool header_fields_ok(const ysf_rx *rx)
{
    const ysf_fich_t *f = &rx->fich;
    return rx->fich_ok && f->fi == YSF_FI_HC && f->cs == 2 && f->cm == 0 && f->fn == 0 &&
           f->ft == 6 && f->mr == 0 && f->dt == YSF_DT_VD2 && f->sc == 0;
}

static void receive_header(ysf_rx *rx, const uint8_t dibits[YSF_FRAME_DIBITS])
{
    static const char csd1[] = "**********PY2DZA    ";
    static const char csd2[] = "                    ";
    for (int i = 0; i < YSF_FRAME_DIBITS; i++) {
        ysf_rx_event_t event = ysf_rx_dibit(rx, dibits[i]);
        ysf_rx_event_t expected = (i == FICH_END - 1) ? YSF_RX_FICH :
                                  (i == YSF_FRAME_DIBITS - 1) ? YSF_RX_FRAME : YSF_RX_NONE;
        if (event != expected) {
            printf("FAIL event at dibit %d is %d, expected %d\n", i, (int)event, (int)expected);
            failures++;
            return;
        }
    }
    check("header FICH matches the documented fields", header_fields_ok(rx) && rx->locked);
    check("both payload CRCs and unwhitened callsign fields match",
          rx->dch_n == 2 && rx->dch_ok[0] && rx->dch_ok[1] &&
          memcmp(rx->dch[0], csd1, 20) == 0 && memcmp(rx->dch[1], csd2, 20) == 0);
}

static void vector(void)
{
    uint8_t expected[YSF_FRAME_DIBITS], encoded[YSF_FRAME_DIBITS];
    const ysf_fich_t fich = {.cs = 2, .ft = 6, .dt = YSF_DT_VD2};
    ysf_rx rx;
    unpack_dibits(expected);
    ysf_tx_hc_tc(&fich, YSF_FI_HC, "**********", "PY2DZA", encoded);
    check("firmware encodes the independent header vector exactly", memcmp(expected, encoded, sizeof(encoded)) == 0);
    ysf_rx_init(&rx);
    receive_header(&rx, expected);
    check("clean header required no FICH corrections", rx.fich_metric == 0);
}

static void single_bit_errors(void)
{
    uint8_t dibits[YSF_FRAME_DIBITS];
    unpack_dibits(dibits);
    for (int bit = 0; bit < 2 * (FICH_END - FICH_BEGIN); bit++) {
        ysf_rx rx;
        int at = FICH_BEGIN + bit / 2;
        uint8_t mask = (uint8_t)(2 >> (bit % 2));
        dibits[at] ^= mask;
        ysf_rx_init(&rx);
        ysf_rx_event_t event = YSF_RX_NONE;
        for (int i = 0; i < FICH_END; i++) {
            event = ysf_rx_dibit(&rx, dibits[i]);
        }
        if (event != YSF_RX_FICH || !header_fields_ok(&rx) || rx.fich_metric != 1) {
            printf("FAIL single coded FICH bit %d was not corrected\n", bit);
            failures++;
        }
        dibits[at] ^= mask;
    }
}

static void recovery(void)
{
    uint8_t clean[YSF_FRAME_DIBITS], damaged[YSF_FRAME_DIBITS];
    ysf_rx rx;
    unpack_dibits(clean);
    memcpy(damaged, clean, sizeof(damaged));
    memset(damaged + FICH_BEGIN, 0, FICH_END - FICH_BEGIN); // valid sync, zero FICH fails its CRC
    ysf_rx_init(&rx);
    unsigned damaged_events = 0;
    for (int i = 0; i < YSF_FRAME_DIBITS; i++) {
        damaged_events += ysf_rx_dibit(&rx, damaged[i]) != YSF_RX_NONE;
    }
    check("bad FICH was rejected while hunting without an event",
          damaged_events == 0 && rx.fich_bad == 1 && rx.frames == 0 && !rx.locked);
    receive_header(&rx, clean);

    // In lock, four complete frame intervals without usable sync or FICH must produce one loss.
    unsigned lost_events = 0, other_events = 0;
    for (int i = 0; i < 4 * YSF_FRAME_DIBITS; i++) {
        ysf_rx_event_t event = ysf_rx_dibit(&rx, 0);
        lost_events += event == YSF_RX_LOST;
        other_events += event != YSF_RX_NONE && event != YSF_RX_LOST;
    }
    check("missing frames produce exactly one loss and no decoded frames",
          lost_events == 1 && other_events == 0 && rx.lost == 1 && !rx.locked);
    receive_header(&rx, clean);
    check("receiver reacquires after losing lock", rx.frames == 2);
}

int main(int argc, char **argv)
{
    if ((argc == 2) && (strcmp(argv[1], "vector") == 0)) {
        vector();
    } else if ((argc == 2) && (strcmp(argv[1], "single-bit") == 0)) {
        single_bit_errors();
    } else if ((argc == 2) && (strcmp(argv[1], "recovery") == 0)) {
        recovery();
    } else {
        return 2;
    }
    return failures != 0;
}
