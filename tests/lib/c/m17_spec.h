// The M17 specification's CRC and three addresses, written from the specification and not from m17_core.c; shared
// by the M17 tests. spec_crc() is checked against the specification's test vectors in tests/m17/sms_test.c.
#ifndef M17_SPEC_H
#define M17_SPEC_H

#include <stdint.h>

// polynomial 0x5935, initial 0xFFFF, MSB first
static inline unsigned spec_crc(const uint8_t *d, int n)
{
    unsigned c = 0xFFFF;
    for (int i = 0; i < n; i++) {
        c ^= (unsigned)d[i] << 8;
        for (int b = 0; b < 8; b++) {
            c = ((c & 0x8000) ? ((c << 1) ^ 0x5935) : (c << 1)) & 0xFFFF;
        }
    }
    return c;
}

// addresses in base 40, the first character the lowest digit, 6 octets big endian; FF..FF the broadcast
static const uint8_t VA3BPF[6] = {0x00, 0x00, 0x27, 0x12, 0xAF, 0xBE};
static const uint8_t BG8AM[6] = {0x00, 0x00, 0x01, 0xFD, 0xA5, 0xDA};
static const uint8_t ALL[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

#endif
