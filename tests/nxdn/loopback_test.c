/*
 * An NXDN48 call sent and received again on the PC: src/services/nxdn_core.c's transmitter (nxdn_tx_begin, _voice,
 * _end) to symbols, a plain modulator here, then its receiver from discriminator samples (nxdn_rx_samples()).
 *
 * Expected: what went in comes out. The call's source, destination and RAN (in the first frame's VCALL, the voice
 * frames' SACCH superframe and the last frame's TX_REL), every voice frame bit for bit and in order, the call's end,
 * and a second call after it found as well. The modulator takes its levels from NXDN TS 1-A Table 3.3-1 (dibit 01 +3,
 * 00 +1, 10 -1, 11 -3) and the symbol rate from 4.1 (2400 symbols/s for NXDN48), not from the receiver.
 *
 * "nxdn96": the same frames at NXDN96's 4800 symbols/s into a receiver started for NXDN96 (#510); "nxdn96_on_48": that
 * signal into an NXDN48 receiver, which must find no call in it.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "nxdn_core.h"

#define SCALE   3000 // sample units per deviation unit: +3 is 9000, near the radio's recordings (rms ~11000)
#define CALLS   2
#define FRAMES  8    // NXDN frames of voice per call (4 VCHs each); a SACCH superframe is 4 of them
#define MAXVOX  (CALLS * FRAMES * 4)

static int failures;

static void fail(const char *what, unsigned got, unsigned want)
{
    printf("FAIL %s is %u, expected %u\n", what, got, want);
    failures++;
}

/* ---- the channel: symbols to 8 kHz discriminator samples ---- */

static int16_t audio[200000];
static int n_audio;
static uint32_t noise_state = 12345;

static int16_t noise(void) // a little, so the receiver never sees an exact zero (+-150)
{
    noise_state = noise_state * 1103515245u + 12345u;
    return (int16_t)((int)((noise_state >> 16) % 301) - 150);
}

static void shape_burst(void);

static void quiet(int samples)
{
    shape_burst();
    for (int i = 0; i < samples; i++) {
        audio[n_audio++] = noise();
    }
}

// Each symbol held for its share of the 8000 samples a second (10 / 3 samples at 2400 symbols/s, 5 / 3 at 4800), then
// a 3-tap moving average (an FM receiver's band limit, roughly)
static int sps_num = 10; // samples per symbol, sps_num / 3

// NXDN96: at 1 2/3 samples a symbol a held level is no signal a discriminator gives, so a call's symbols are kept, then
// shaped as TS 1-A 4.1's transmit filter (impulses, root raised cosine alpha 0.2, a one-symbol hold) at 48 kHz and
// every 6th sample taken (its band ends at 2880 Hz, under the 4 kHz of 8000 samples a second)
#define HI_SPS  10 // 48 kHz / 4800
#define RRC_SYM 8  // the filter's length in symbols
static uint8_t burst[4000];
static int n_burst;

static void shape_burst(void)
{
    static const int level[4] = {1, 3, -1, -3};
    static double h[RRC_SYM * HI_SPS + 1], x[(4000 + RRC_SYM + 2) * HI_SPS];
    const double a = 0.2;
    const int taps = RRC_SYM * HI_SPS + 1, len = (n_burst + RRC_SYM + 1) * HI_SPS;
    double gain = 0;

    if (n_burst == 0) {
        return;
    }
    for (int i = 0; i < taps; i++) {
        double t = (double)(i - taps / 2) / HI_SPS;
        if (t == 0) {
            h[i] = 1 - a + 4 * a / M_PI;
        } else if (fabs(fabs(t) - 1 / (4 * a)) < 1e-9) {
            h[i] = a / sqrt(2) * ((1 + 2 / M_PI) * sin(M_PI / (4 * a)) + (1 - 2 / M_PI) * cos(M_PI / (4 * a)));
        } else {
            h[i] = (sin(M_PI * t * (1 - a)) + 4 * a * t * cos(M_PI * t * (1 + a))) / (M_PI * t * (1 - pow(4 * a * t, 2)));
        }
        gain += h[i]; // a level held: the hold's sum of the filtered impulses is the sum of the taps
    }
    for (int n = 0; n < len; n++) {
        double v = 0;
        for (int k = n - HI_SPS + 1; k <= n; k++) { // the one-symbol hold over the filtered impulses
            for (int j = 0; j < taps; j++) {
                int at = k - j;
                if ((at >= 0) && ((at % HI_SPS) == 0) && ((at / HI_SPS) < n_burst)) {
                    v += h[j] * level[burst[at / HI_SPS] & 3];
                }
            }
        }
        x[n] = v / gain;
    }
    for (int n = 0; n < len; n += 6) {
        audio[n_audio++] = (int16_t)(lrint(x[n] * SCALE) + noise());
    }
    n_burst = 0;
}

static void modulate(const uint8_t *dibits, int count)
{
    if (sps_num == 5) {
        memcpy(&burst[n_burst], dibits, (size_t)count);
        n_burst += count;
        return;
    }
    static const int level[4] = {1, 3, -1, -3}; // TS 1-A Table 3.3-1: dibit 00 +1, 01 +3, 10 -1, 11 -3
    static int prev[2];
    int samples = (count * sps_num + 2) / 3;

    for (int i = 0; i < samples; i++) {
        int sym = (i * 3) / sps_num;
        int v = level[dibits[(sym < count) ? sym : (count - 1)] & 3] * SCALE;
        audio[n_audio++] = (int16_t)((v + prev[0] + prev[1]) / 3 + noise());
        prev[1] = prev[0];
        prev[0] = v;
    }
}

/* ---- what the receiver reports ---- */

typedef struct {
    int frames, vcalls, rels, supers;
    uint16_t src, dst;
    uint8_t ran;
    int other_ran;   // frames whose SACCH has another RAN than the call's first
    int other_super; // SACCH superframes whose VCALL names another source or destination than the FACCH1's
    uint8_t vox[MAXVOX][9];
    int n_vox, voice_after_release;
} heard_t;

static heard_t heard[CALLS + 1]; // [0] before any VCALL, then per call
static int call_no;              // the call the receiver is in (0: none yet)
static nxdn_sacch_super super;

static void on_frame(void *ctx, const nxdn_frame_t *f)
{
    (void)ctx;
    uint8_t type, msg[9];
    uint16_t src, dst;

    for (int h = 0; h < 2; h++) {
        if (!(f->halves & (1 << h)) && (f->facch_ok & (1 << h)) && nxdn_msg_call(f->facch[h], 10, &type, &src, &dst)) {
            int kind = f->facch[h][0] & 0x3F;
            if ((kind == NXDN_MSG_VCALL) && ((call_no == 0) || heard[call_no].rels)) {
                call_no = (call_no < CALLS) ? (call_no + 1) : call_no;
            }
            heard_t *c = &heard[call_no];
            if (kind == NXDN_MSG_VCALL) {
                c->vcalls++;
            } else {
                c->rels++;
            }
            c->src = src;
            c->dst = dst;
        }
    }
    heard_t *c = &heard[call_no];
    c->frames++;
    if (f->sacch_ok) {
        if (c->frames == 1) {
            c->ran = f->sacch_sr & 0x3F;
        } else if ((f->sacch_sr & 0x3F) != c->ran) {
            c->other_ran++;
        }
    }
    if (nxdn_sacch_add(&super, f, msg) && nxdn_msg_call(msg, 9, &type, &src, &dst)) {
        c->supers++;
        if ((src != c->src) || (dst != c->dst)) {
            c->other_super++;
        }
    }
    for (int h = 0; h < 2; h++) {
        if (f->halves & (1 << h)) {
            for (int v = 0; v < 2; v++) {
                if (c->rels) {
                    c->voice_after_release++;
                } else if (c->n_vox < MAXVOX) {
                    memcpy(c->vox[c->n_vox++], f->vch[2 * h + v], 9);
                }
            }
        }
    }
}

/* ---- the calls ---- */

static const struct {
    uint16_t src, dst;
    uint8_t ran;
} call[CALLS] = {{1234, 100, 5}, {4321, 200, 61}};

static uint8_t sent[CALLS][FRAMES * 4][9];

static void send_call(int k)
{
    static uint8_t out[NXDN_PREAMBLE_SYMS + NXDN_FRAME_SYMS];
    nxdn_tx t;
    int n = nxdn_tx_begin(&t, call[k].src, call[k].dst, call[k].ran, NXDN_CALL_GROUP, out);

    modulate(out, n);
    for (int s = 0; s < FRAMES; s++) {
        uint8_t a[4][9];
        for (int j = 0; j < 4; j++) {
            for (int b = 0; b < 9; b++) { // a different pattern in every voice frame
                a[j][b] = sent[k][4 * s + j][b] = (uint8_t)(37 * (k + 1) + 11 * (4 * s + j) + 5 * b);
            }
        }
        modulate(out, nxdn_tx_voice(&t, (const uint8_t(*)[9])a, out));
    }
    modulate(out, nxdn_tx_end(&t, out));
}

// Feed an incomplete or invalid call header, then leave enough samples for the receiver to reject it.
static void send_damaged_header(const char *scenario)
{
    uint8_t out[NXDN_PREAMBLE_SYMS + NXDN_FRAME_SYMS];
    nxdn_tx t;
    int n = nxdn_tx_begin(&t, 999, 888, 17, NXDN_CALL_GROUP, out);

    if (strcmp(scenario, "truncated") == 0) {
        n -= NXDN_FRAME_SYMS / 2;
    } else {
        // Preserve the frame sync and replace all following symbols with one level.
        memset(out + n - NXDN_FRAME_SYMS + 10, 0, NXDN_FRAME_SYMS - 10);
    }
    modulate(out, n);
    quiet(4000);
}

static void receive(nxdn_rx *rx, int start, int end)
{
    for (int i = start; i < end; i += 160) { // 20 ms at a time, as on the radio
        nxdn_rx_samples(rx, &audio[i], (end - i < 160) ? (end - i) : 160);
    }
}

int main(int argc, char **argv)
{
    static nxdn_rx rx;
    char what[96];

    bool nxdn96 = (argc == 2) && (strcmp(argv[1], "nxdn96") == 0);
    bool on_48 = (argc == 2) && (strcmp(argv[1], "nxdn96_on_48") == 0);
    bool damaged = (argc == 2) && !nxdn96 && !on_48;

    if (nxdn96 || on_48) {
        sps_num = 5; // TS 1-A 4.1: 4800 symbols/s
    }
    nxdn_rx_init(&rx, on_frame, NULL, nxdn96);
    quiet(1600); // 200 ms before the first call
    int prefix = 0;
    if (argc > 2) {
        printf("one scenario at most\n");
        return 2;
    }
    if (damaged) {
        if (strcmp(argv[1], "truncated") && strcmp(argv[1], "corrupt")) {
            printf("no scenario %s\n", argv[1]);
            return 2;
        }
        send_damaged_header(argv[1]);
        prefix = n_audio;
        receive(&rx, 0, prefix);
        if (call_no || heard[0].rels) {
            printf("FAIL %s header delivered a call event before the clean call\n", argv[1]);
            return 1;
        }
    }
    send_call(0);
    int calls = 1;
    if (!damaged) {
        quiet(4000); // half a second between the calls
        send_call(1);
        calls = CALLS;
    }
    quiet(1600);
    receive(&rx, prefix, n_audio);
    if (on_48) {
        if (call_no || heard[0].vcalls || heard[0].rels || heard[0].n_vox) {
            printf("FAIL an NXDN96 call heard by an NXDN48 receiver: %d calls, %d voice frames\n", call_no,
                   heard[0].n_vox);
            return 1;
        }
        printf("NXDN loopback: no call found at the other rate\n");
        return 0;
    }

    for (int k = 0; k < calls; k++) {
        heard_t *c = &heard[k + 1];
        snprintf(what, sizeof(what), "call %d: the VCALLs received", k + 1);
        if (c->vcalls < 1) {
            fail(what, (unsigned)c->vcalls, 1);
        }
        snprintf(what, sizeof(what), "call %d: the source", k + 1);
        if (c->src != call[k].src) {
            fail(what, c->src, call[k].src);
        }
        snprintf(what, sizeof(what), "call %d: the destination", k + 1);
        if (c->dst != call[k].dst) {
            fail(what, c->dst, call[k].dst);
        }
        snprintf(what, sizeof(what), "call %d: the RAN", k + 1);
        if (c->ran != call[k].ran) {
            fail(what, c->ran, call[k].ran);
        }
        snprintf(what, sizeof(what), "call %d: the frames with another RAN", k + 1);
        if (c->other_ran != 0) {
            fail(what, (unsigned)c->other_ran, 0);
        }
        snprintf(what, sizeof(what), "call %d: the superframes naming another source or destination", k + 1);
        if (c->other_super != 0) {
            fail(what, (unsigned)c->other_super, 0);
        }
        snprintf(what, sizeof(what), "call %d: the SACCH superframes with its VCALL", k + 1);
        if (c->supers != FRAMES / 4) {
            fail(what, (unsigned)c->supers, FRAMES / 4);
        }
        snprintf(what, sizeof(what), "call %d: the voice frames received", k + 1);
        if (c->n_vox != FRAMES * 4) {
            fail(what, (unsigned)c->n_vox, FRAMES * 4);
        }
        for (int v = 0; (v < c->n_vox) && (v < FRAMES * 4); v++) {
            if (memcmp(c->vox[v], sent[k][v], 9) != 0) {
                snprintf(what, sizeof(what), "call %d: voice frame %d differs; its first byte", k + 1, v + 1);
                fail(what, c->vox[v][0], sent[k][v][0]);
                break;
            }
        }
        if (!damaged && c->voice_after_release) {
            fail("voice frames after call release", (unsigned)c->voice_after_release, 0);
        }
        snprintf(what, sizeof(what), "call %d: the TX_RELs received (its end)", k + 1);
        if (c->rels < 1) {
            fail(what, (unsigned)c->rels, 1);
        }
    }
    // The recovery cases check call events, since invalid input can still produce raw frame callbacks.
    if (!damaged && (heard[0].frames != 0)) {
        fail("frames before the first call's VCALL", (unsigned)heard[0].frames, 0);
    }
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("NXDN loopback: %d calls, all checks passed\n", calls);
    return 0;
}
