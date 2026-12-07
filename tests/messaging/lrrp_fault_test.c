// LRRP received from other radios (src/services/lrrp.c, #397) under fault injection: every truncation and every value
// of every octet of a few documents (upstream's dmr_soft/c/lrrp_test.c cases) and of the IPv4 / UDP datagram around
// one (dmr_data.c dmr_ip_udp_parse()). Each copy is in a buffer of exactly its length, so the sanitizer build sees a
// read past it. Whatever the octets: no read outside them, and a position decoded is on the Earth (LRRP's coordinates:
// 90 degrees and 180 degrees at the ends of their ranges), the other fields within what their tokens can carry.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dmr_data.h"
#include "lrrp.h"

static int failures;
static long runs;

static int unhex(const char *h, uint8_t *out)
{
    int n = 0;

    while (h[0] && h[1]) {
        if (h[0] == ' ') {
            h++;
            continue;
        }
        unsigned v;
        if (sscanf(h, "%2x", &v) != 1) {
            break;
        }
        out[n++] = (uint8_t)v;
        h += 2;
    }
    return n;
}

static void fail(const char *what, const char *where, int at, int value)
{
    if ((failures < 20) && (value < 0)) {
        printf("FAIL %s: %s cut to %d octets\n", what, where, at);
    } else if (failures < 20) {
        printf("FAIL %s: %s, octet %d = 0x%02X\n", what, where, at, value);
    }
    failures++;
}

// The report's fields within their ranges; a coordinate never past a pole or the date line
static void check_report(bool ok, const lrrp_report_t *r, const char *where, int at, int value)
{
    if (!ok) {
        return;
    }
    if (r->has_position && ((r->latitude_e5 < -9000000) || (r->latitude_e5 > 9000000))) {
        fail("a latitude past a pole", where, at, value);
    }
    if (r->has_position && ((r->longitude_e5 < -18000000) || (r->longitude_e5 > 18000000))) {
        fail("a longitude past the date line", where, at, value);
    }
    if (r->request_id_length > LRRP_REQUEST_ID_MAX) {
        fail("a request ID longer than its buffer", where, at, value);
    }
    if (((r->has & LRRP_HAS_DIRECTION) && (r->direction > 510)) || (r->month > 15) || (r->day > 31) ||
        (r->hour > 31) || (r->minute > 63) || (r->second > 63)) {
        fail("a field past what its token carries", where, at, value);
    }
    if (!r->has_position && !(r->has & LRRP_HAS_RESULT)) {
        fail("taken as a report with neither a position nor a result", where, at, value);
    }
}

static void decode_copy(const uint8_t *data, int n, bool packet, const char *where, int at, int value)
{
    uint8_t *copy = malloc((size_t)(n > 0 ? n : 1));
    lrrp_report_t r;
    bool ok;

    memcpy(copy, data, (size_t)n);
    if (packet) {
        dmr_data_rx_t p = {.dpf = DMR_DPF_UNCONFIRMED, .sap = DMR_SAP_IP, .group = false, .dst = 2140001,
                           .src = 2141234, .data = copy, .length = n};
        ok = lrrp_decode_packet(&p, &r);
    } else {
        ok = lrrp_decode(copy, n, &r);
    }
    check_report(ok, &r, where, at, value);
    free(copy);
    runs++;
}

// Every truncation, then every value of every octet
static void inject(const uint8_t *doc, int n, bool packet, const char *where)
{
    uint8_t mutant[256];

    for (int length = 0; length <= n; length++) {
        decode_copy(doc, length, packet, where, length, -1);
    }
    for (int at = 0; at < n; at++) {
        for (int value = 0; value < 256; value++) {
            memcpy(mutant, doc, (size_t)n);
            mutant[at] = (uint8_t)value;
            decode_copy(mutant, n, packet, where, at, value);
        }
    }
}

int main(void)
{
    // upstream's documents (dmr_soft/c/lrrp_test.c): a triggered report with a request ID, its time, a 2D point,
    // direction and speed; a 3D circle; a response without a fix; the ends of the ranges; a request
    static const char *const DOCS[] = {
        "0D 1A 22 04 00000001 34 1fab08a51e 66 36890faf ffa86fc6 56 87 6C 05 40",
        "0D 12 23 07 54 b136d29b ffa86fc6 0a 00 8100 00 05 00",
        "07 05 22 01 2a 37 10",
        "0D 09 66 7fffffff 80000000",
        "04 06 22 04 00000001",
        "0D 0E 66 36890faf ffa86fc6 7E 01 02 56 87",
    };
    uint8_t doc[64];
    uint8_t ip[256];
    char where[32];

    for (size_t i = 0; i < sizeof(DOCS) / sizeof(DOCS[0]); i++) {
        int n = unhex(DOCS[i], doc);

        snprintf(where, sizeof(where), "document %u", (unsigned)(i + 1));
        inject(doc, n, false, where);
    }
    // the first one in its datagram (IPv4 / UDP to port 4001, from 2141234 to 2140001): the headers too
    int n = unhex(DOCS[0], doc);
    int length = dmr_ip_udp(ip, (int)sizeof(ip), DMR_IP_RADIO(2141234), DMR_IP_RADIO(2140001), 64, LRRP_PORT, doc, n);
    inject(ip, length, true, "the datagram");

    if (failures) {
        printf("%d of %ld decodings failed\n", failures, runs);
        return 1;
    }
    printf("LRRP fault injection: %ld decodings, all within their buffers and ranges\n", runs);
    return 0;
}
