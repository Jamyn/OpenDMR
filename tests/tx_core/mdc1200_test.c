// The MDC1200 PTT ID packet (src/services/mdc1200.c), PC test: each packet decoded back as a receiver does it, written
// here from the format: the inversion and the differential coding undone, the preamble and the sync found, the 112
// data bits deinterleaved (bit k sent at k x 16 mod 111), the rate 1/2 code's parity re-derived from the data, the CRC
// (CRC-16 CCITT reflected, init 0, inverted) computed here. The anchor is the packet mdc1200.c quotes from the UV-K5
// encoder: op 01 arg 80 ID 1234 has the CRC bytes 2E 3E (sent low byte first: 0x3E2E) and the parity bytes
// 65 80 A8 62 DD 88 08.
// pytest -k mdc1200, or: ./tx_mdc1200
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "mdc1200.h"

static int failures;

static void fail(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    printf("FAIL ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    failures++;
}

// the format's sizes and fields, not the header's: 3 preamble + 5 sync + 14 coded bytes; PTT ID 01, start 80, end 00
_Static_assert(MDC1200_PACKET_SIZE == 22, "an MDC1200 single packet is 22 bytes");
_Static_assert((MDC1200_OP_PTT_ID == 0x01) && (MDC1200_ARG_PRE == 0x80) && (MDC1200_ARG_POST == 0x00),
               "PTT ID: op 01, arg 80 at the start, 00 at the end");

static const uint8_t SYNC[5] = {0x07, 0x09, 0x2A, 0x44, 0x6F};

static uint16_t crc_mdc(const uint8_t *data, int length)
{
    uint16_t crc = 0;

    for (int i = 0; i < length; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++) {
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0x8408) : (uint16_t)(crc >> 1);
        }
    }
    return (uint16_t)~crc;
}

// The parity of 7 data bytes (bit 0 first): each bit the XOR of data bits n, n-2, n-5, n-6 of the whole stream
static void parity(const uint8_t data[7], uint8_t out[7])
{
    int bits[56];

    for (int n = 0; n < 56; n++) {
        bits[n] = (data[n / 8] >> (n % 8)) & 1;
    }
    memset(out, 0, 7);
    for (int n = 0; n < 56; n++) {
        int p = bits[n] ^ (n >= 2 ? bits[n - 2] : 0) ^ (n >= 5 ? bits[n - 5] : 0) ^ (n >= 6 ? bits[n - 6] : 0);

        out[n / 8] |= (uint8_t)(p << (n % 8));
    }
}

typedef struct {
    uint8_t op, arg;
    uint16_t id, crc;
    uint8_t zero;
    uint8_t parity[7];
} decoded_t;

// The packet as sent: false when the preamble or the sync is not there
static bool decode(const uint8_t packet[MDC1200_PACKET_SIZE], decoded_t *d, const char *name)
{
    uint8_t plain[MDC1200_PACKET_SIZE];
    int previous = 0;

    for (int i = 0; i < MDC1200_PACKET_SIZE; i++) {
        uint8_t byte = 0;

        for (int bit = 7; bit >= 0; bit--) {
            int now = previous ^ !((packet[i] >> bit) & 1); // inverted: a 0 sent is a change
            byte |= (uint8_t)(now << bit);
            previous = now;
        }
        plain[i] = byte;
    }
    if (plain[0] || plain[1] || plain[2]) {
        fail("%s: preamble %02X %02X %02X, expected 00 00 00", name, plain[0], plain[1], plain[2]);
        return false;
    }
    if (memcmp(plain + 3, SYNC, 5) != 0) {
        fail("%s: sync %02X %02X %02X %02X %02X", name, plain[3], plain[4], plain[5], plain[6], plain[7]);
        return false;
    }
    // sent order (most significant bit first) to the coded bit k: bit k went to place k x 16 mod 111 (bit 111 last)
    const uint8_t *coded = plain + 8;
    uint8_t bytes[14] = {0};
    for (int k = 0; k < 112; k++) {
        int place = k == 111 ? 111 : (k * 16) % 111;
        int bit = (coded[place / 8] >> (7 - place % 8)) & 1;

        bytes[k / 8] |= (uint8_t)(bit << (k % 8));
    }
    d->op = bytes[0];
    d->arg = bytes[1];
    d->id = (uint16_t)((bytes[2] << 8) | bytes[3]);
    d->crc = (uint16_t)(bytes[4] | (bytes[5] << 8));
    d->zero = bytes[6];
    memcpy(d->parity, bytes + 7, 7);
    return true;
}

static void check_packet(uint8_t op, uint8_t arg, uint16_t id, const char *name)
{
    uint8_t packet[22 + 4];
    decoded_t d;

    memset(packet, 0xA5, sizeof(packet));
    mdc1200_encode(packet, op, arg, id);
    for (int i = 22; i < (int)sizeof(packet); i++) {
        if (packet[i] != 0xA5) {
            fail("%s: byte %d past the packet written", name, i);
        }
    }
    if (!decode(packet, &d, name)) {
        return;
    }
    uint8_t data[7] = {op, arg, (uint8_t)(id >> 8), (uint8_t)id, 0, 0, 0};
    uint16_t crc = crc_mdc(data, 4);
    data[4] = (uint8_t)crc;
    data[5] = (uint8_t)(crc >> 8);
    uint8_t want[7];
    parity(data, want);
    if ((d.op != op) || (d.arg != arg) || (d.id != id)) {
        fail("%s: decoded op %02X arg %02X ID %04X, sent %02X %02X %04X", name, d.op, d.arg, d.id, op, arg, id);
    }
    if (d.crc != crc) {
        fail("%s: CRC %04X, expected %04X", name, d.crc, crc);
    }
    if (d.zero) {
        fail("%s: the byte after the CRC is %02X, expected 0", name, d.zero);
    }
    if (memcmp(d.parity, want, 7) != 0) {
        fail("%s: parity %02X%02X%02X%02X%02X%02X%02X, expected %02X%02X%02X%02X%02X%02X%02X", name, d.parity[0],
             d.parity[1], d.parity[2], d.parity[3], d.parity[4], d.parity[5], d.parity[6], want[0], want[1], want[2],
             want[3], want[4], want[5], want[6]);
    }
}

int main(void)
{
    // the anchor, from the UV-K5 encoder
    static const uint8_t anchor_data[4] = {0x01, 0x80, 0x12, 0x34};
    static const uint8_t anchor_parity[7] = {0x65, 0x80, 0xA8, 0x62, 0xDD, 0x88, 0x08};
    uint8_t data[7] = {0x01, 0x80, 0x12, 0x34, 0x2E, 0x3E, 0x00}, p[7];
    uint8_t packet[MDC1200_PACKET_SIZE];
    decoded_t d;

    if (crc_mdc(anchor_data, 4) != 0x3E2E) {
        fail("anchor: this test's CRC gives %04X, the UV-K5 encoder 3E2E", crc_mdc(anchor_data, 4));
    }
    parity(data, p);
    if (memcmp(p, anchor_parity, 7) != 0) {
        fail("anchor: this test's parity differs from the UV-K5 encoder's");
    }
    mdc1200_encode(packet, MDC1200_OP_PTT_ID, MDC1200_ARG_PRE, 0x1234);
    if (decode(packet, &d, "anchor") &&
        ((d.crc != 0x3E2E) || (memcmp(d.parity, anchor_parity, 7) != 0) || (d.id != 0x1234))) {
        fail("anchor: 01 80 1234 sent with CRC %04X ID %04X parity %02X%02X%02X%02X%02X%02X%02X, not the UV-K5 "
             "encoder's packet", d.crc, d.id, d.parity[0], d.parity[1], d.parity[2], d.parity[3], d.parity[4],
             d.parity[5], d.parity[6]);
    }

    // what radio_tx.c sends: PTT ID at the start and the end, the unit ID from the DMR ID's last 4 digits
    check_packet(0x01, 0x80, 0x1234, "start 1234");
    check_packet(0x01, 0x00, 0x1234, "end 1234");
    static const uint16_t ids[] = {0x0000, 0x0001, 0x9999, 0x8000, 0xFFFF, 0x0A5A, 0x4321};
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        char name[32];

        snprintf(name, sizeof(name), "ID %04X", ids[i]);
        check_packet(MDC1200_OP_PTT_ID, MDC1200_ARG_PRE, ids[i], name);
        check_packet(MDC1200_OP_PTT_ID, MDC1200_ARG_POST, ids[i], name);
    }
    // every op and arg bit on its own: each lands in its own place
    for (int bit = 0; bit < 8; bit++) {
        check_packet((uint8_t)(1 << bit), 0, 0x5555, "op bit");
        check_packet(0, (uint8_t)(1 << bit), 0xAAAA, "arg bit");
    }
    return failures ? 1 : 0;
}
