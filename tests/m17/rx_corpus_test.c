// src/services/m17_core.c's stream receiver on a small fixed set of damaged inputs, each followed by a good call:
// a clean call, a late entry, a corrupted LSF, a call cut off (then another, after noise and at once), noise alone,
// and an erased stretch inside a call. Frame numbers, the end bit, the LICH and the LSF's addresses and CRC are the
// M17 specification's; what the receiver recovers from is m17_core.c's own contract (its header comment).
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "m17_core.h"

static int failures;

static void check(int ok, const char *scenario, const char *what)
{
    printf("%s  %s: %s\n", ok ? "ok  " : "FAIL", scenario, what);
    failures += !ok;
}

// the specification's CRC (polynomial 0x5935, initial 0xFFFF); its vectors are checked in dmr_soft/c/m17_sms_test.c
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

// base 40, the first character the lowest digit, 6 octets big endian
static const uint8_t VA3BPF[6] = {0x00, 0x00, 0x27, 0x12, 0xAF, 0xBE};
static const uint8_t BG8AM[6] = {0x00, 0x00, 0x01, 0xFD, 0xA5, 0xDA};
static const uint8_t ALL[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

#define FRAMES 12 // two LICH cycles
#define MAXD   (80 * M17_FRAME_DIBITS)

static uint8_t air[MAXD]; // the dibits a scenario sends
static int air_n;

static void put(const uint8_t *d, int n)
{
    memcpy(&air[air_n], d, (size_t)n);
    air_n += n;
}

static uint32_t seed;

static void noise(int n) // a fixed pseudo-random dibit sequence (LCG), the same on every run
{
    for (int i = 0; i < n; i++) {
        seed = seed * 1103515245u + 12345u;
        air[air_n++] = (uint8_t)((seed >> 16) & 3);
    }
}

static void payload(int call, int fn, uint8_t out[M17_STREAM_BYTES])
{
    for (int i = 0; i < M17_STREAM_BYTES; i++) {
        out[i] = (uint8_t)(call * 64 + fn * 16 + i);
    }
}

// a voice call from VA3BPF to dst: preamble, LSF, stream frames from..FRAMES-1 (the last with the end bit), EoT;
// from > 0: a late entry, no preamble nor LSF; returns where frame `from` starts in air[]
static int call(int id, const char *dst, int from, int frames)
{
    uint8_t lsf[M17_LSF_BYTES], f[M17_FRAME_DIBITS], data[M17_STREAM_BYTES];
    m17_lsf_make(lsf, dst, "VA3BPF", 0);
    if (from == 0) {
        m17_tx_preamble(f);
        put(f, M17_FRAME_DIBITS);
        m17_tx_lsf(lsf, f);
        put(f, M17_FRAME_DIBITS);
    }
    int start = air_n;
    for (int fn = from; fn < frames; fn++) {
        payload(id, fn, data);
        m17_tx_stream(lsf, (uint16_t)fn, fn == frames - 1, data, f);
        put(f, M17_FRAME_DIBITS);
    }
    m17_tx_eot(f);
    put(f, M17_FRAME_DIBITS);
    return start;
}

typedef struct {
    int lsfs, eots, streams;
    uint8_t lsf[M17_LSF_BYTES]; // the last LSF event's
    struct {
        uint16_t fn;
        bool eos;
        uint8_t data[M17_STREAM_BYTES];
    } s[64];
    bool lich_lsf; // the LSF valid at the last stream frame (from the LSF or the LICH)
    uint8_t lsf_at_end[M17_LSF_BYTES];
    uint32_t lsf_bad;
} heard_t;

static void listen(heard_t *h)
{
    static m17_rx r;
    memset(h, 0, sizeof(*h));
    m17_rx_init(&r);
    for (int i = 0; i < air_n; i++) {
        m17_rx_event_t e = m17_rx_dibit(&r, air[i]);
        if (e == M17_RX_LSF) {
            h->lsfs++;
            memcpy(h->lsf, r.lsf, M17_LSF_BYTES);
        } else if (e == M17_RX_EOT) {
            h->eots++;
        } else if ((e == M17_RX_STREAM) && (h->streams < 64)) {
            h->s[h->streams].fn = r.fn;
            h->s[h->streams].eos = r.eos;
            memcpy(h->s[h->streams].data, r.stream, M17_STREAM_BYTES);
            h->streams++;
            h->lich_lsf = r.lsf_valid;
            memcpy(h->lsf_at_end, r.lsf, M17_LSF_BYTES);
        }
    }
    h->lsf_bad = r.lsf_bad;
}

// an LSF as sent: dst, from VA3BPF, TYPE voice stream (P/S 1, data type 3200 voice), its CRC
static bool lsf_ok(const uint8_t lsf[M17_LSF_BYTES], const uint8_t dst[6])
{
    return !memcmp(lsf, dst, 6) && !memcmp(lsf + 6, VA3BPF, 6) && ((lsf[13] & 0x07) == 0x05) &&
           (spec_crc(lsf, M17_LSF_BYTES) == 0);
}

// call `id`'s frames from..FRAMES-1, in order, whole, the end bit on the last only, as the last frames heard
static bool tail_ok(const heard_t *h, int id, int from)
{
    int n = FRAMES - from, at = h->streams - n;
    if (at < 0) {
        return false;
    }
    for (int k = 0; k < n; k++) {
        uint8_t want[M17_STREAM_BYTES];
        payload(id, from + k, want);
        if ((h->s[at + k].fn != from + k) || (h->s[at + k].eos != (from + k == FRAMES - 1)) ||
            memcmp(h->s[at + k].data, want, M17_STREAM_BYTES)) {
            return false;
        }
    }
    return true;
}

static void report(const char *scenario, const heard_t *h)
{
    printf("  %s: %d LSF, %d stream frames (first fn %d), %d EoT, %u bad LSF, LSF %s at the end\n", scenario, h->lsfs,
           h->streams, h->streams ? h->s[0].fn : -1, h->eots, (unsigned)h->lsf_bad, h->lich_lsf ? "valid" : "none");
}

int main(void)
{
    static heard_t h;
    const char *sc;

    sc = "a clean call";
    air_n = 0;
    call(1, "BG8AM", 0, FRAMES);
    listen(&h);
    report(sc, &h);
    check((h.lsfs == 1) && lsf_ok(h.lsf, BG8AM), sc, "one LSF, to BG8AM from VA3BPF, voice, its CRC");
    check((h.streams == FRAMES) && tail_ok(&h, 1, 0), sc, "frames 0-11 whole, in order, the end bit on 11 only");
    // the EoT frame is its sync 24 times over (spec): unlocked by the end bit, the receiver may report each
    check((h.eots >= 1) && (h.eots <= 24), sc, "the EoT reported, by its own frame only");

    sc = "a late entry at frame 3";
    air_n = 0;
    call(1, "BG8AM", 3, FRAMES);
    listen(&h);
    report(sc, &h);
    check(h.lsfs == 0, sc, "no LSF event (none sent)");
    check((h.streams == FRAMES - 3) && tail_ok(&h, 1, 3), sc, "frames 3-11 whole, in order");
    check(h.lich_lsf && lsf_ok(h.lsf_at_end, BG8AM), sc, "the LSF rebuilt from 6 LICH chunks");

    sc = "a corrupted LSF";
    air_n = 0;
    call(1, "", 0, FRAMES);
    for (int i = M17_FRAME_DIBITS + 8; i < 2 * M17_FRAME_DIBITS; i += 3) {
        air[i] ^= 2; // every third payload symbol's sign wrong: beyond the code
    }
    listen(&h);
    report(sc, &h);
    check((h.lsfs == 0) && (h.lsf_bad >= 1), sc, "no LSF event, counted bad");
    check((h.streams == FRAMES) && tail_ok(&h, 1, 0), sc, "frames 0-11 whole all the same");
    check(h.lich_lsf && lsf_ok(h.lsf_at_end, ALL), sc, "the LSF (to ALL) rebuilt from the LICH");

    sc = "a call cut off in frame 5, noise, another call";
    air_n = 0;
    seed = 1;
    int at = call(1, "BG8AM", 0, FRAMES);
    air_n = at + 5 * M17_FRAME_DIBITS + 96; // the signal gone halfway through frame 5
    noise(25 * M17_FRAME_DIBITS);           // 1 s
    call(2, "", 0, FRAMES);
    listen(&h);
    report(sc, &h);
    check((h.lsfs == 2) && lsf_ok(h.lsf, ALL), sc, "the second call's LSF (to ALL)");
    check(tail_ok(&h, 2, 0), sc, "the second call's frames 0-11 whole, the last heard");
    check((h.s[4].fn == 4) && (h.streams >= 5), sc, "the first call heard up to frame 4");
    // after the cut the lock decodes on for the half frame and MAX_MISSES (3) frames without a sync, then gives up
    check(h.streams <= 5 + 1 + 3 + FRAMES, sc, "at most 4 frames decoded from the noise after the cut");

    sc = "a call cut off in frame 5, another at once";
    air_n = 0;
    at = call(1, "BG8AM", 0, FRAMES);
    air_n = at + 5 * M17_FRAME_DIBITS + 96;
    call(2, "", 0, FRAMES);
    listen(&h);
    report(sc, &h);
    // locked on the first call, the receiver keeps its frame timing for up to 3 frames without a sync (MAX_MISSES),
    // so the second call's LSF may go by; it hunts again, joins the stream and rebuilds the LSF from the LICH
    check(tail_ok(&h, 2, FRAMES - 6), sc, "the second call's last 6 frames whole, the last heard");
    check(h.lich_lsf && lsf_ok(h.lsf_at_end, ALL), sc, "the second call's LSF (to ALL) by its end");

    sc = "10 s of noise, then a call";
    seed = 2;
    {
        // 8 s of noise on its own (the buffer holds 80 frames), then 2 s more before the call
        static m17_rx r;
        int lsfs = 0, streams = 0;
        m17_rx_init(&r);
        for (int k = 0; k < 4; k++) {
            air_n = 0;
            noise(50 * M17_FRAME_DIBITS);
            for (int i = 0; i < air_n; i++) {
                m17_rx_event_t e = m17_rx_dibit(&r, air[i]);
                lsfs += (e == M17_RX_LSF);
                streams += (e == M17_RX_STREAM);
            }
        }
        printf("  %s: 8 s of noise alone: %d LSF, %d stream frames, %u bad stream frames\n", sc, lsfs, streams,
               (unsigned)r.stream_bad);
        check((lsfs == 0) && (streams == 0), sc, "no LSF nor stream frame from 8 s of noise alone");
    }
    air_n = 0;
    noise(50 * M17_FRAME_DIBITS);
    call(1, "BG8AM", 0, FRAMES);
    listen(&h);
    report(sc, &h);
    check((h.lsfs == 1) && lsf_ok(h.lsf, BG8AM), sc, "the call's LSF only");
    check((h.streams == FRAMES) && tail_ok(&h, 1, 0), sc, "the call's frames 0-11 only, whole");

    sc = "a third of frame 6 erased";
    air_n = 0;
    at = call(1, "BG8AM", 0, FRAMES);
    memset(&air[at + 6 * M17_FRAME_DIBITS + 48], M17_DIBIT_ERASED, 60); // erased: no weight for the Viterbi
    listen(&h);
    report(sc, &h);
    check((h.streams == FRAMES) && tail_ok(&h, 1, 0), sc, "all 12 frames whole, frame 6 put right");

    sc = "exact syncs before random symbols, then a call";
    air_n = 0;
    seed = 3;
    {
        // the stream sync 0xFF5D and the LSF sync 0x55F7 as dibits, each followed by a frame's worth of noise: hunting
        // takes them, the Viterbi metric (stream) and the CRC (LSF) must turn them down
        static const uint8_t stream_sync[8] = {3, 3, 3, 3, 1, 1, 3, 1}, lsf_sync[8] = {1, 1, 1, 1, 3, 3, 1, 3};
        for (int k = 0; k < 4; k++) {
            noise(M17_FRAME_DIBITS);
            put(stream_sync, 8);
            noise(M17_FRAME_DIBITS - 8);
            put(lsf_sync, 8);
            noise(M17_FRAME_DIBITS - 8);
        }
    }
    call(1, "BG8AM", 0, FRAMES);
    listen(&h);
    report(sc, &h);
    check((h.lsfs == 1) && lsf_ok(h.lsf, BG8AM), sc, "the call's LSF only");
    check((h.streams == FRAMES) && tail_ok(&h, 1, 0), sc, "the call's frames 0-11 only, whole");

    sc = "100 symbols erased in frame 6";
    air_n = 0;
    at = call(1, "BG8AM", 0, FRAMES);
    memset(&air[at + 6 * M17_FRAME_DIBITS + 40], M17_DIBIT_ERASED, 100);
    listen(&h);
    report(sc, &h);
    check((h.lsfs == 1) && lsf_ok(h.lsf, BG8AM), sc, "the LSF");
    check((h.streams >= FRAMES - 1) && tail_ok(&h, 1, 7), sc, "frames 7-11 whole after it, the call not ended");
    bool before = h.streams >= 6;
    for (int k = 0; before && (k < 6); k++) {
        uint8_t want[M17_STREAM_BYTES];
        payload(1, k, want);
        before = (h.s[k].fn == k) && !memcmp(h.s[k].data, want, M17_STREAM_BYTES);
    }
    check(before, sc, "frames 0-5 whole before it");
    check((h.eots >= 1) && (h.eots <= 24), sc, "the EoT reported, by its own frame only");

    printf("%s\n", failures ? "FAILED" : "all passed");
    return failures != 0;
}
