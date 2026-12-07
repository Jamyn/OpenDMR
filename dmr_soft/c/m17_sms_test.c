// M17 packet mode (src/services/m17_core.c) through its own receiver: an SMS packet's frames as dibits back in
//   gcc -I../../src/services -o m17_sms_test m17_sms_test.c ../../src/services/m17_core.c ../../src/services/crc.c
//       (then ./m17_sms_test)
#include <stdio.h>
#include <string.h>

#include "m17_core.h"

static int failures;

static void check(int ok, const char *what)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    failures += !ok;
}

static int run(const char *text, const char *dst, int flip_every)
{
    uint8_t lsf[M17_LSF_BYTES], pkt[M17_PACKET_MAX], f[M17_FRAME_DIBITS];
    static m17_rx r;
    m17_rx_init(&r);
    int n = m17_packet_sms(text, pkt, sizeof(pkt));
    m17_lsf_make_packet(lsf, dst, "VA3BPF", 3);
    int got = 0, frames = 0, count = 0;
    for (int part = 0;; part++) {
        int more = 2;
        if (part == 0) {
            m17_tx_preamble(f);
        } else if (part == 1) {
            m17_tx_lsf(lsf, f);
        } else {
            more = m17_tx_packet_frame(pkt, n, part - 2, f);
            if (!more) {
                m17_tx_eot(f);
            } else {
                frames++;
            }
        }
        for (int i = 0; i < M17_FRAME_DIBITS; i++) {
            uint8_t d = f[i];
            if (flip_every && ((++count % flip_every) == 0) && (i >= 8)) {
                d ^= 2; // a symbol's sign wrong (payload only)
            }
            m17_rx_event_t e = m17_rx_dibit(&r, d);
            if (e == M17_RX_LSF) {
                char s[10], t[10];
                m17_address(r.lsf + 6, s);
                m17_address(r.lsf, t);
                printf("  LSF %s -> %s, packet %d\n", s, t, r.packet_mode);
            }
            if (e == M17_RX_PACKET) {
                got = (r.packet[0] == M17_PACKET_SMS) && !strcmp((const char *)&r.packet[1], text);
                printf("  packet %d octets (sent %d with CRC), %d frames: \"%s\"\n", r.packet_len, n, frames,
                       (const char *)&r.packet[1]);
            }
        }
        if ((part >= 2) && !more) {
            break;
        }
    }
    return got;
}

// after an SMS, a voice call joined late (no LSF heard) into the same receiver: frames 40..69, the end bit on the last
static int late_voice_after_sms(void)
{
    uint8_t lsf[M17_LSF_BYTES], pkt[M17_PACKET_MAX], f[M17_FRAME_DIBITS], data[M17_STREAM_BYTES] = {0};
    static m17_rx r;
    m17_rx_init(&r);
    int n = m17_packet_sms("hello", pkt, sizeof(pkt)), streams = 0, ends = 0, packets = 0;
    m17_lsf_make_packet(lsf, "", "VA3BPF", 0);
    for (int part = 0; part < 4 + 30; part++) {
        if (part == 0) {
            m17_tx_preamble(f);
        } else if (part == 1) {
            m17_tx_lsf(lsf, f);
        } else if (part == 2) {
            m17_tx_packet_frame(pkt, n, 0, f); // "hello": one frame
        } else if (part == 3) {
            m17_tx_eot(f);
            m17_lsf_make(lsf, NULL, "VA3BPF", 0);
        } else {
            m17_tx_stream(lsf, (uint16_t)(36 + part), part == 4 + 29, data, f);
        }
        for (int i = 0; i < M17_FRAME_DIBITS; i++) {
            m17_rx_event_t e = m17_rx_dibit(&r, f[i]);
            packets += (e == M17_RX_PACKET);
            if (e == M17_RX_STREAM) {
                ends += r.eos && (r.fn == 69);
                streams += (r.fn == 40 + streams);
            }
        }
    }
    printf("  after the SMS (%d): %d of 30 voice frames in order, end bit %d\n", packets, streams, ends);
    return (packets == 1) && (streams == 30) && (ends == 1);
}

int main(void)
{
    char longest[500] = "";
    for (int i = 0; i < 140; i++) {
        strcat(longest, "\xe4\xb8\xad");
    }
    check(run("Hello M17", "", 0), "short SMS to ALL");
    check(run("M17 \xe7\x9f\xad\xe4\xbf\xa1 test 25 octets ok!", "BG8AM", 0), "a text of 25 octets and more");
    check(run("exactly 21 chars here", "", 0), "a packet of exactly 25 octets (EOF counter 25)");
    check(run(longest, "", 0), "140 CJK characters (17 frames)");
    check(run("with errors: every 40th symbol's sign wrong", "", 40), "Viterbi puts the errors right");
    check(late_voice_after_sms(), "a voice call joined late after an SMS: every frame and its end");
    printf("%s\n", failures ? "FAILED" : "all passed");
    return failures != 0;
}
