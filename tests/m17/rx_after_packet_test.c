// src/services/m17_core.c's receiver: a voice call joined late (no LSF heard, frames 40..69, the last with the end
// bit), into a fresh receiver and into one that has just received an SMS packet. A listener hears the same call
// either way: every frame in order, its voice intact, the end bit on the last.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "m17_core.h"
#include "scenario.h"

#define FIRST  40
#define FRAMES 30

static uint8_t air[60 * M17_FRAME_DIBITS];
static int air_n;
static m17_rx r;

static void put(const uint8_t f[M17_FRAME_DIBITS])
{
    memcpy(&air[air_n], f, M17_FRAME_DIBITS);
    air_n += M17_FRAME_DIBITS;
}

static void payload(int fn, uint8_t out[M17_STREAM_BYTES])
{
    for (int i = 0; i < M17_STREAM_BYTES; i++) {
        out[i] = (uint8_t)(fn * 16 + i);
    }
}

// an SMS to ALL: preamble, packet LSF, its frames, EoT
static void sms(const char *text)
{
    uint8_t lsf[M17_LSF_BYTES], pkt[M17_PACKET_MAX], f[M17_FRAME_DIBITS];
    int n = m17_packet_sms(text, pkt, sizeof(pkt));
    m17_lsf_make_packet(lsf, "", "VA3BPF", 0);
    m17_tx_preamble(f);
    put(f);
    m17_tx_lsf(lsf, f);
    put(f);
    for (int k = 0; m17_tx_packet_frame(pkt, n, k, f); k++) {
        put(f);
    }
    m17_tx_eot(f);
    put(f);
}

// a voice call joined late: no preamble nor LSF, frames FIRST.., the last with the end bit, then the EoT
static void late_voice(void)
{
    uint8_t lsf[M17_LSF_BYTES], f[M17_FRAME_DIBITS], data[M17_STREAM_BYTES];
    m17_lsf_make(lsf, NULL, "VA3BPF", 0);
    for (int fn = FIRST; fn < FIRST + FRAMES; fn++) {
        payload(fn, data);
        m17_tx_stream(lsf, (uint16_t)fn, fn == FIRST + FRAMES - 1, data, f);
        put(f);
    }
    m17_tx_eot(f);
    put(f);
}

// the air into the receiver: the voice frames checked as they come
static void listen(const char *text)
{
    int streams = 0, in_order = 0, intact = 0, ends = 0, end_last = 0, packets = 0;
    for (int i = 0; i < air_n; i++) {
        m17_rx_event_t e = m17_rx_dibit(&r, air[i]);
        if ((e == M17_RX_PACKET) && text) {
            packets += (r.packet[0] == M17_PACKET_SMS) && !strcmp((const char *)&r.packet[1], text);
        } else if (e == M17_RX_STREAM) {
            uint8_t want[M17_STREAM_BYTES];
            payload(FIRST + streams, want);
            in_order += (r.fn == FIRST + streams);
            intact += !memcmp(r.stream, want, M17_STREAM_BYTES);
            ends += r.eos;
            end_last += r.eos && (r.fn == FIRST + FRAMES - 1);
            streams++;
        }
    }
    if (text) {
        check_int("the SMS received", packets, 1);
    }
    check_int("every voice frame heard", streams, FRAMES);
    check_int("the frames in order, 40 to 69", in_order, FRAMES);
    check_int("the voice intact", intact, FRAMES);
    check_int("the end bit on the last frame only", ends == 1 && end_last == 1, 1);
}

static void late_voice_fresh(void)
{
    late_voice();
    listen(NULL);
}

static void late_voice_after_sms(void)
{
    sms("hello");
    late_voice();
    listen("hello");
}

static void setup(void)
{
    air_n = 0;
    m17_rx_init(&r);
}

static const scenario_t scenarios[] = {
    {"late_voice_fresh", late_voice_fresh},
    {"late_voice_after_sms", late_voice_after_sms},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, setup);
}
