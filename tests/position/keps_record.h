// The keps as the CPS writes them (tools/satellite/write_keps.py record(): the TLE fields, 4 bits a character), and
// the settings' location: shared by the satellite predictions' tests and the satellite screen's
#ifndef KEPS_RECORD_H
#define KEPS_RECORD_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define KEPS_RECORD 100 // codeplugSatelliteData_t, packed

typedef struct {
    const char *name;
    const char *line1;
    const char *line2;
} tle_t;

static void compress(const char *text, int length, uint8_t *out)
{
    static const char chars[] = "0123456789. +-*";

    for (int i = 0; i < length; i++) {
        const char *a = strchr(chars, text[2 * i]);
        const char *b = strchr(chars, text[2 * i + 1]);

        out[i] = (uint8_t)(((a ? a - chars : 11) << 4) | (b ? b - chars : 11));
    }
}

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

// write_keps.py record(): name (8), line 1 columns 19-32 and 34-43 (24 characters), line 2 columns 9-16, 18-25,
// 27-33, 35-42, 44-51, 53-68 (56), then Rx1, Tx1, CTCSS, arm CTCSS, Rx2, Tx2, Rx3, Tx3 (Hz, tenths of Hz)
static void keps_record(uint8_t *r, const tle_t *t, uint32_t rx1, uint32_t tx1, uint16_t ctcss, uint32_t rx2,
                       uint32_t tx2)
{
    char l1[25];
    char l2[58];

    memset(r, 0, KEPS_RECORD);
    memset(r, ' ', 8);
    memcpy(r, t->name, strlen(t->name) < 8 ? strlen(t->name) : 8);
    snprintf(l1, sizeof(l1), "%.14s%.10s", t->line1 + 18, t->line1 + 33);
    snprintf(l2, sizeof(l2), "%.8s%.8s%.7s%.8s%.8s%.16s ", t->line2 + 8, t->line2 + 17, t->line2 + 26, t->line2 + 34,
             t->line2 + 43, t->line2 + 52);
    compress(l1, 12, &r[8]);
    compress(l2, 28, &r[20]);
    put32(&r[48], rx1);
    put32(&r[52], tx1);
    r[56] = (uint8_t)ctcss;
    r[57] = (uint8_t)(ctcss >> 8);
    r[58] = 0x34;
    r[59] = 0x12;
    put32(&r[60], rx2);
    put32(&r[64], tx2);
    put32(&r[68], 435000000);
    put32(&r[72], 0);
}

// The settings' fixed point location: sign bit 31, degrees in bits 30..23, 1/100000 below
static uint32_t location_fixed(double degrees)
{
    uint32_t e5 = (uint32_t)llround(fabs(degrees) * 1E5);

    return ((e5 / 100000) << 23) | (e5 % 100000) | ((degrees < 0) ? 0x80000000UL : 0);
}

#endif
