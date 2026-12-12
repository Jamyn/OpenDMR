/*
 * When the NXDN receiver believes a call is on the air (src/services/nxdn_core.c nxdn_evidence_add(), used by
 * nxdn_radio.c to begin a call): two traffic frames in step, LICH and SACCH holding in both, of one RAN. Noise passes
 * one frame's checks (LICH parity, a traffic type, CRC-6) about 1 time in 256, and an empty channel gives hundreds of
 * tries a minute, so one frame must not be enough.
 *
 * Expected:
 *   1. the rule on frames made here: every way a pair can fail (out of step, another RAN, a bad LICH, a control
 *      channel, a bad SACCH) gives no evidence
 *   2. the receiver's in_step on a clean call (the frame it hunted not in step, the next ones in step) and on a call
 *      whose one frame lost its sync word (the frame after the gap not in step, so no evidence from it)
 *   3. ten minutes of noise at the radio's level: single frames the old rule began a call on, never any evidence
 */
#include <stdio.h>
#include <string.h>
#include "nxdn_core.h"

#define SCALE    3000 // sample units per deviation unit: +3 is 9000 (the loopback test's level)
#define FRAMES   8
#define FRAME_SAMPLES 640

static int failures;

#define CHECK(cond, ...)               \
    do {                               \
        if (!(cond)) {                 \
            printf("FAIL: " __VA_ARGS__); \
            printf("\n");              \
            failures++;                \
        }                              \
    } while (0)

/* ---- 1. the rule ---- */

static nxdn_frame_t frame(uint8_t lich, bool lich_ok, bool sacch_ok, uint8_t ran, bool in_step)
{
    nxdn_frame_t f;
    memset(&f, 0, sizeof(f));
    f.lich = lich;
    f.lich_ok = lich_ok;
    f.sacch_ok = sacch_ok;
    f.sacch_sr = ran;
    f.in_step = in_step;
    return f;
}

static bool pair(nxdn_frame_t a, nxdn_frame_t b)
{
    nxdn_evidence e;
    memset(&e, 0, sizeof(e));
    bool first = nxdn_evidence_add(&e, &a);
    CHECK(!first, "one frame alone gave evidence");
    return nxdn_evidence_add(&e, &b);
}

static void rule(void)
{
    nxdn_frame_t good = frame(NXDN_LICH_VOICE, true, true, 5, true);
    CHECK(pair(good, good), "two good frames in step, one RAN: no evidence");
    CHECK(pair(frame(0x36, true, true, 5, true), frame(0x36, true, true, 5, true)), "RTCH (trunked traffic): none");
    CHECK(!pair(good, frame(NXDN_LICH_VOICE, true, true, 5, false)), "the second out of step: evidence");
    CHECK(!pair(good, frame(NXDN_LICH_VOICE, true, true, 6, true)), "another RAN: evidence");
    CHECK(!pair(frame(NXDN_LICH_VOICE, false, true, 5, true), good), "the first's LICH bad: evidence");
    CHECK(!pair(good, frame(NXDN_LICH_VOICE, false, true, 5, true)), "the second's LICH bad: evidence");
    CHECK(!pair(frame(0x16, true, true, 5, true), good), "the first a control channel (RF 0): evidence");
    CHECK(!pair(good, frame(0x76, true, true, 5, true)), "the second RF 3: evidence");
    CHECK(!pair(frame(NXDN_LICH_VOICE, true, false, 5, true), good), "the first's SACCH bad: evidence");
    CHECK(!pair(good, frame(NXDN_LICH_VOICE, true, false, 5, true)), "the second's SACCH bad: evidence");

    nxdn_evidence e; // a run: each frame from the second on, until one fails, then from the one after it again
    memset(&e, 0, sizeof(e));
    bool got[5];
    nxdn_frame_t run[5] = {good, good, frame(NXDN_LICH_VOICE, true, false, 5, true), good, good};
    for (int i = 0; i < 5; i++) {
        got[i] = nxdn_evidence_add(&e, &run[i]);
    }
    CHECK(!got[0] && got[1] && !got[2] && !got[3] && got[4], "a run with a bad SACCH: %d %d %d %d %d", got[0], got[1],
          got[2], got[3], got[4]);
}

/* ---- the channel (the loopback test's modulator) ---- */

static int16_t audio[5000000];
static int n_audio;
static uint32_t noise_state = 12345;
static int noise_amp = 150;

static int16_t noise(void)
{
    noise_state = noise_state * 1103515245u + 12345u;
    return (int16_t)((int)((noise_state >> 16) % (uint32_t)(2 * noise_amp + 1)) - noise_amp);
}

static void modulate(const uint8_t *dibits, int count)
{
    static const int level[4] = {1, 3, -1, -3};
    static int prev[2];
    int samples = (count * 10 + 2) / 3;
    for (int i = 0; i < samples; i++) {
        int sym = (i * 3) / 10;
        int v = level[dibits[(sym < count) ? sym : (count - 1)] & 3] * SCALE;
        audio[n_audio++] = (int16_t)((v + prev[0] + prev[1]) / 3 + noise());
        prev[1] = prev[0];
        prev[0] = v;
    }
}

static int frame_at[FRAMES + 2]; // where each frame of the call begins (its FSW), samples

static void call(void)
{
    static uint8_t out[NXDN_PREAMBLE_SYMS + NXDN_FRAME_SYMS];
    nxdn_tx t;
    int n = nxdn_tx_begin(&t, 1234, 100, 5, NXDN_CALL_GROUP, out);
    frame_at[0] = n_audio + (NXDN_PREAMBLE_SYMS * 10 + 2) / 3;
    modulate(out, n);
    for (int s = 0; s < FRAMES; s++) {
        uint8_t a[4][9];
        for (int j = 0; j < 4; j++) {
            for (int b = 0; b < 9; b++) {
                a[j][b] = (uint8_t)(11 * (4 * s + j) + 5 * b);
            }
        }
        frame_at[s + 1] = n_audio;
        modulate(out, nxdn_tx_voice(&t, (const uint8_t(*)[9])a, out));
    }
    frame_at[FRAMES + 1] = n_audio;
    modulate(out, nxdn_tx_end(&t, out));
}

/* ---- the receiver's frames ---- */

#define MAXF 4000
static struct {
    bool in_step, evident, old_start;
    int at;
} got[MAXF];
static int n_got, pos;
static nxdn_evidence ev;

static void on_frame(void *ctx, const nxdn_frame_t *f)
{
    (void)ctx;
    int rf = NXDN_LICH_RF(f->lich);
    if (n_got < MAXF) {
        got[n_got].in_step = f->in_step;
        got[n_got].evident = nxdn_evidence_add(&ev, f);
        got[n_got].old_start = f->lich_ok && ((rf == 1) || (rf == 2)) && f->sacch_ok; // nxdn_radio.c before
        got[n_got].at = pos;
        n_got++;
    }
}

static void receive(void)
{
    static nxdn_rx rx;
    nxdn_rx_init(&rx, on_frame, NULL, false);
    memset(&ev, 0, sizeof(ev));
    n_got = 0;
    for (int i = 0; i < n_audio; i += 160) {
        pos = i;
        nxdn_rx_samples(&rx, &audio[i], (n_audio - i < 160) ? (n_audio - i) : 160);
    }
}

static void quiet(int samples)
{
    for (int i = 0; i < samples; i++) {
        audio[n_audio++] = noise();
    }
}

/* ---- 2. in step ---- */

static void clean_call(void)
{
    n_audio = 0;
    noise_amp = 150;
    quiet(1600);
    call();
    quiet(1600);
    receive();
    CHECK(n_got == FRAMES + 2, "clean call: %d frames, expected %d", n_got, FRAMES + 2);
    CHECK(n_got > 2 && !got[0].in_step && !got[0].evident, "clean call: the hunted frame in step / evident");
    for (int i = 1; i < n_got; i++) {
        CHECK(got[i].in_step && got[i].evident, "clean call: frame %d in step %d, evident %d (expected both)", i,
              got[i].in_step, got[i].evident);
    }
}

static void lost_sync_word(void)
{
    n_audio = 0;
    noise_amp = 150;
    quiet(1600);
    call();
    quiet(1600);
    int gap = 4; // a voice frame's FSW (its first 10 symbols) gone: the receiver misses it while locked
    for (int i = frame_at[gap]; i < frame_at[gap] + 34; i++) {
        audio[i] = noise();
    }
    receive();
    int at_slot[FRAMES + 2]; // the frame delivered for each of the call's frame slots (-1: none)
    for (int k = 0; k < FRAMES + 2; k++) {
        at_slot[k] = -1;
        for (int i = 0; i < n_got; i++) {
            if (got[i].at >= frame_at[k] && got[i].at < frame_at[k] + FRAME_SAMPLES) {
                at_slot[k] = i;
            }
        }
    }
    int a = at_slot[gap + 1], b = at_slot[gap + 2];
    CHECK(at_slot[gap] < 0, "lost FSW: the frame without its FSW delivered");
    CHECK(a >= 0 && !got[a].in_step && !got[a].evident, "lost FSW: the frame after the gap in step / evident");
    CHECK(b >= 0 && got[b].in_step && got[b].evident, "lost FSW: the frame after that not in step / evident");
    for (int k = 0; k < FRAMES + 2; k++) {
        CHECK(k == gap || at_slot[k] >= 0, "lost FSW: frame %d not delivered", k);
    }
}

/* ---- 3. noise ---- */

static void noise_only(void)
{
    n_audio = 0;
    noise_amp = 8000; // uniform: rms 4620, the radio's discriminator on an empty channel (4587 - 4739)
    noise_state = 777;
    quiet(600 * 8000);
    receive();
    int old = 0, evident = 0;
    for (int i = 0; i < n_got; i++) {
        old += got[i].old_start;
        evident += got[i].evident;
    }
    printf("10 minutes of noise: %d frames, %d the old rule began a call on, %d evidence\n", n_got, old, evident);
    CHECK(old >= 10, "noise: only %d frames the old rule took (the test no longer sees what it guards)", old);
    CHECK(evident == 0, "noise: %d frames of evidence", evident);
}

int main(void)
{
    rule();
    clean_call();
    lost_sync_word();
    noise_only();
    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
