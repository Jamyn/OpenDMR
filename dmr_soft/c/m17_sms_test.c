// M17 packet mode (src/services/m17_core.c) through its own receiver: an SMS packet's frames as dibits back in
//   gcc -I../../src/services -o m17_sms_test m17_sms_test.c ../../src/services/m17_core.c
//       ../../src/services/crc.c && ./m17_sms_test
// Expected octets come from the M17 specification (CRC, address encoding, packet and LSF layout), not from m17_core.c.
#include <stdio.h>
#include <string.h>

#include "m17_core.h"

static int failures;

static void check(int ok, const char *what)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    failures += !ok;
}

static void checkf(int ok, const char *what, const char *detail)
{
    char line[200];
    snprintf(line, sizeof(line), "%s: %s", what, detail);
    check(ok, line);
}

// the specification's CRC: polynomial 0x5935, initial 0xFFFF, MSB first; checked against its test vectors in main()
static unsigned spec_crc(const uint8_t *d, int n)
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

#define MAX_PARTS (2 + M17_PACKET_MAX / 25 + 2) // preamble, LSF, the most frames a packet may have, EoT, one spare

typedef struct {
    m17_rx r;
    int lsfs, packets, frames;
    uint8_t lsf[M17_LSF_BYTES];
    uint16_t len;
    uint8_t packet[M17_PACKET_MAX];
} heard_t;

// a packet of n octets (with its CRC) sent from VA3BPF to dst, every flip_every-th payload symbol's sign wrong
static void send(const uint8_t *pkt, int n, const char *dst, int flip_every, heard_t *h)
{
    uint8_t lsf[M17_LSF_BYTES], f[M17_FRAME_DIBITS];
    memset(h, 0, sizeof(*h));
    m17_rx_init(&h->r);
    m17_lsf_make_packet(lsf, dst, "VA3BPF", 3);
    int count = 0, ended = 0;
    for (int part = 0; (part < MAX_PARTS) && !ended; part++) {
        if (part == 0) {
            m17_tx_preamble(f);
        } else if (part == 1) {
            m17_tx_lsf(lsf, f);
        } else if (m17_tx_packet_frame(pkt, n, part - 2, f)) {
            h->frames++;
        } else {
            m17_tx_eot(f);
            ended = 1;
        }
        for (int i = 0; i < M17_FRAME_DIBITS; i++) {
            uint8_t d = f[i];
            if (flip_every && ((++count % flip_every) == 0) && (i >= 8)) {
                d ^= 2; // a symbol's sign wrong (payload only)
            }
            m17_rx_event_t e = m17_rx_dibit(&h->r, d);
            if (e == M17_RX_LSF) {
                h->lsfs++;
                memcpy(h->lsf, h->r.lsf, sizeof(h->lsf));
            }
            if (e == M17_RX_PACKET) {
                h->packets++;
                h->len = h->r.packet_len;
                memcpy(h->packet, h->r.packet, h->r.packet_len);
            }
        }
    }
    if (!ended) {
        h->frames = -1; // the transmitter never ended the packet
    }
}

// an SMS to dst (want_dst its address) sent and heard: one LSF from VA3BPF, one packet of type, text and NUL
static void sms(const char *what, const char *text, const char *dst, const uint8_t want_dst[6], int flip_every)
{
    static heard_t h;
    uint8_t pkt[M17_PACKET_MAX];
    int len = (int)strlen(text), n = m17_packet_sms(text, pkt, sizeof(pkt));
    if (n != len + 4) {
        char detail[60];
        snprintf(detail, sizeof(detail), "%d octets built, expected %d", n, len + 4);
        checkf(0, what, detail);
        return;
    }
    send(pkt, n, dst, flip_every, &h);
    printf("  %s: %d frames, %d LSF, %d packets of %d octets\n", what, h.frames, h.lsfs, h.packets, h.len);
    checkf(h.frames == (n + 24) / 25, what, "frames of 25 octets sent, the transmission ended");
    checkf((h.lsfs == 1) && !memcmp(h.lsf, want_dst, 6), what, "the LSF heard once, to the destination");
    checkf(!memcmp(h.lsf + 6, VA3BPF, 6), what, "the LSF from VA3BPF");
    checkf(((h.lsf[13] & 1) == 0) && (spec_crc(h.lsf, M17_LSF_BYTES) == 0), what, "the LSF's TYPE packet, its CRC");
    checkf((h.packets == 1) && (h.len == len + 2), what, "one packet: type, text, NUL (CRC left out)");
    checkf((h.packet[0] == M17_PACKET_SMS) && !memcmp(&h.packet[1], text, (size_t)len + 1), what, "type 05, the text");
}

int main(void)
{
    // the specification's CRC test vectors
    uint8_t bytes[256];
    for (int i = 0; i < 256; i++) {
        bytes[i] = (uint8_t)i;
    }
    check((spec_crc(bytes, 0) == 0xFFFF) && (spec_crc((const uint8_t *)"A", 1) == 0x206E) &&
          (spec_crc((const uint8_t *)"123456789", 9) == 0x772B) && (spec_crc(bytes, 256) == 0x1C31),
          "the test's CRC against the specification's vectors");

    // an SMS packet as the specification lays it out: type 05, UTF-8 text, NUL, CRC big endian over all of them
    static const uint8_t hello[] = {0x05, 'H', 'e', 'l', 'l', 'o', ' ', 'M', '1', '7', 0x00, 0xDF, 0xA5};
    uint8_t pkt[M17_PACKET_MAX];
    int n = m17_packet_sms("Hello M17", pkt, sizeof(pkt));
    check((n == (int)sizeof(hello)) && !memcmp(pkt, hello, sizeof(hello)) && (spec_crc(hello, 11) == 0xDFA5),
          "\"Hello M17\" built as 05 'Hello M17' 00 DF A5");

    char longest[500] = "";
    for (int i = 0; i < 140; i++) {
        strcat(longest, "\xe4\xb8\xad");
    }
    sms("short SMS to ALL", "Hello M17", "", ALL, 0);
    sms("a text of 25 octets and more to BG8AM", "M17 \xe7\x9f\xad\xe4\xbf\xa1 test 25 octets ok!", "BG8AM", BG8AM, 0);
    sms("a packet of exactly 25 octets (EOF counter 25)", "exactly 21 chars here", "", ALL, 0);
    sms("140 CJK characters (17 frames)", longest, "", ALL, 0);
    sms("Viterbi puts every 40th symbol's sign right", "with errors: every 40th symbol's sign wrong", "", ALL, 40);

    // "Hello M17" again with one CRC bit wrong: not passed on, counted bad
    static heard_t h;
    if (n == (int)sizeof(hello)) {
        pkt[n - 1] ^= 0x01;
        send(pkt, n, "", 0, &h);
    }
    check((h.lsfs == 1) && (h.packets == 0) && (h.r.packets_bad == 1), "a packet with a bad CRC refused and counted");

    printf("%s\n", failures ? "FAILED" : "all passed");
    return failures != 0;
}
