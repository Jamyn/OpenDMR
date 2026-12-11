/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * OpenDMR, service: SSB transmit by polar modulation (ssb_tx.h). Fixed point: phases 2^32 a turn, amplitudes Q15,
 * CORDIC for the tones (rotation) and for the signal's phase and magnitude (vectoring). The instantaneous frequency
 * is the step from the phase sent so far to the signal's, limited (at the envelope's nulls it jumps): the phase
 * error that leaves is made up by the next steps, so the phase never drifts off.
 */

#include <stddef.h>
#include "FreeRTOS.h"
#include "task.h"
#include "hw.h"
#include "hal.h"
#include "modem.h"
#include "dmr_compat.h"
#include "ssb_tx.h"
#include "ssb_radio.h"

#define TIMER_BLOCK 3    // TIMER4 of the main firmware (C7000_DRV.h), vector 36: free
#define IRQ_TIMER4  4
// The baseband's own rate: the CPU and the baseband run off one crystal (measured 2026-12-05: 256 ticks every half for
// 10 s), so each tick drives the PA for the sample the baseband plays. 8020 Hz with a resync at each half (before)
// moved the envelope against the frequency by up to a sample, differently in each half
#define TIMER_HZ    8000
#define RATE_HZ     8000
#define STEP_PER_HZ 536871 // 2^32 / RATE_HZ: a phase step of 1 Hz
#define MAX_HZ_TOP  3900   // the limit's step stays an int32
#define HALF        MODEM_FM_RAM_HALF
#define SAMPLES     (2 * HALF)

volatile uint8_t ssb_tx_enabled; // off at every start (ssb_tx.h)
volatile int16_t ssb_tx_env_delay = -24; // with the ticks SYNC_COUNTS into each sample (timer_start())
volatile uint16_t ssb_tx_line_step = 376;  // tau 1.3 ms
volatile uint16_t ssb_tx_line_gain = 2792; // 1 / 0.0917
volatile uint16_t ssb_tx_gate = 1000;
volatile uint16_t ssb_tx_freq_eq = 1;
volatile uint16_t ssb_tx_eq_gain = 5520;  // 1 / (0.7355 + 0.2645 * 0.02482)
volatile uint16_t ssb_tx_eq_fb = 8452;    // 0.2645 * (1 - 0.02482)
volatile uint16_t ssb_tx_eq_alpha = 813;  // 1 - e^(-2 pi 32 / 8000)
volatile uint16_t ssb_tx_unit_scale = 11334; // 0.7058 Hz a unit: one tone at 1000 Hz lands there (11373 put it at 1003)
// The TX RAM's FM pulls the reference crystal, so its Hz a unit follows the 4FSK byte in use x f: one constant over
// byte x f for every frequency (USB, LSB; fitted on one radio)
volatile uint16_t ssb_tx_auto_scale[2] = {37543, 38057};
volatile uint16_t ssb_tx_scale;
// The TX RAM's FM sits one SIG_CENTER bias step above FM's carrier (a ppm-like offset, the same step on both bands):
// one step lower while SSB transmits puts the SSB carrier on FM's
volatile int8_t ssb_tx_center_steps = -1;
volatile uint16_t ssb_tx_max_hz = 3500;
volatile uint16_t ssb_tx_mic_peak = 16384;
volatile uint16_t ssb_tx_agc_max = 2048; // 8 times (64 brought the pauses' noise up to 25 times, 2026-12-06)
volatile uint8_t ssb_tx_hf_eq = 3;
volatile int32_t ssb_tx_mic_debug[8];
volatile uint32_t ssb_tx_tap_left;
volatile uint32_t ssb_tx_stats[5];
volatile uint32_t ssb_tx_sync[3];

// The PA curve: the carrier's amplitude (Q15 of the top) at PA bias DAC values, COM22 at 433.5 MHz (HackRF,
// 2026-12-05): below about 900 nothing comes out, 1204 (its power 1) sits on the knee, 2400 nearly saturated. The
// zero at 0, not 900: no carrier left at the nulls, and the bias line pulled down harder there (two tones 5 dB better)
static const uint16_t PA_AMP[] = {0, 983, 3932, 10322, 15598, 21266, 25854, 29721, 32767};
static const uint16_t PA_DAC[] = {0, 1100, 1204, 1400, 1600, 1800, 2000, 2200, 2400};
#define PA_POINTS ((int)(sizeof(PA_AMP) / sizeof(PA_AMP[0])))
#define DAC_STEPS 32 // dac_of: the curve inverted at every 1024 of the amplitude
#define DAC_TOP   4095
#define GATE_OFF  0x8000 // env[]: the PA switch off for this sample (the drive is 12 bits)
#define GATE_TAPER 2000  // the envelope tapered to 0 over ssb_tx_gate .. + this (Q15): no step at the gate
#define GATE_HOLD  8     // samples below the gate in a row before the PA switch goes off (1 ms)
#define DRIVE     0x0FFF
// ssb_tx_hf_eq's taps c1, c2 (Q14; c0 = 1 - 2 c1 - 2 c2): every tap >= 0, so a word is a weighted mean of its last
// 5 inputs: within int16, and within max_hz's limit while the shelf is off and the limit and scale are not changed
static const int16_t HF_EQ_TAPS[4][2] = {{0, 0}, {0, 2000}, {0, 3000}, {500, 3000}};

// atan(2^-i), 2^32 a turn; in RAM (.data: never written, the compiler would put it in the flash), read by the
// interrupt
static int32_t __attribute__((section(".data.ssb_atan"))) atan_steps[16] = {536870912, 316933406, 167458907, 85004756, 42667331, 21354465, 10679838, 5340245,
                                 2670163,   1335087,   667544,    333772,   166886,   83443,    41722,    20861};

#define CORDIC_K_Q15 19898 // the CORDIC gain's inverse, 0.60725

// The analytic signal (band pass and Hilbert transform in one): positive frequencies only, a Kaiser (6) low pass moved
// up, times 2, Q15; the other side -66 .. -70 dB. Samples in at Q15 >> 1 (the sum of the taps' sizes, 71793 at most,
// times 16383 stays an int32). 300 - 2700 Hz (1250 Hz moved to 1500 Hz), the receiver's (ssb_radio.c) and the mic's:
// with the soft gate, 400 - 2300 Hz on the mic no longer lowers the opposite sideband, and the wider band costs about
// 3 dB of the splatter above it
#define FIR_TAPS   SSB_FIR_TAPS
#define MIC_BLOCK  (WAV_BUFFER_SIZE / 2) // sound_mic_take(): 80 samples, 10 ms
#define MIC_BLOCKS 4
#define HP_POLE    32604 // the DC blocker, 0.995
#define AGC_TOP    29000 // the envelope the AGC holds the peaks at
#define AGC_MIN    16 // Q8
#define MIC_SKIP   1600 // samples (0.2 s): the debug from then on
#define MIC_RAIL   32000

// Two vowels for "ssb wave": one period each, 125 Hz (/a/: 700, 1200, 2500 Hz) and 8000 / 46 Hz (/i/: 400, 2000,
// 2800 Hz), harmonics up to 3.4 kHz in phase (peaky as a voice), the sum's peak 20000 (crest 18 dB)
#define WAVE_A 64
#define WAVE_B 46
static int16_t __attribute__((section(".data.ssb_wave"))) wave_a[WAVE_A] = {
    10000, 4095, -777, -867, -2525, -1882, -688, -289, -410, -270, 172, 101, 631, 535, 122, -275,
    -600, -556, -501, -71, -11, 54, 45, -76, -22, -129, -44, -183, -172, -162, -171, -26,
    -94, -26, -171, -162, -172, -183, -44, -129, -22, -76, 45, 54, -11, -71, -501, -556,
    -600, -275, 122, 535, 631, 101, 172, -270, -410, -289, -688, -1882, -2525, -867, -777, 4095};
static int16_t __attribute__((section(".data.ssb_wave"))) wave_b[WAVE_B] = {
    10000, 2684, -1197, 2057, 761, -131, -1342, -1303, -419, -1341, -1506, -1151, -527, -761, -759, -246,
    -212, 50, -182, 86, 177, 44, 205, 25, 205, 44, 177, 86, -182, 50, -212, -246,
    -759, -761, -527, -1151, -1506, -1341, -419, -1303, -1342, -131, 761, 2057, -1197, 2684};
int16_t __attribute__((section(".data.ssb_fir"))) ssb_fir_re[SSB_FIR_TAPS] = {
    -3, 11, 5, 0, 49, 20, 20, 123, 33, 53, 217, 0, 64, 277, -161, 0,
    224, -542, -175, 0, -1205, -422, -390, -2167, -550, -848, -3519, 0, -1222, -6737, 6619, 20481,
    6619, -6737, -1222, 0, -3519, -848, -550, -2167, -390, -422, -1205, 0, -175, -542, 224, 0,
    -161, 277, 64, 0, 217, 53, 33, 123, 20, 20, 49, 0, 5, 11, -3};
int16_t __attribute__((section(".data.ssb_fir"))) ssb_fir_im[SSB_FIR_TAPS] = {
    -8, -11, 2, -27, -20, 20, -49, 0, 80, -53, 90, 207, -26, 277, 388, 0,
    542, 542, -73, 804, 499, -422, 940, 0, -1328, 848, -1458, -3523, 506, -6737, -15980, 0,
    15980, 6737, -506, 3523, 1458, -848, 1328, 0, -940, 422, -499, -804, 73, -542, -542, 0,
    -388, -277, 26, -207, -90, 53, -80, 0, 49, -20, 20, 27, -2, 11, 8};

static struct {
    volatile bool running;
    int last_half; // FM_ADDR_SW's half the CPU may write, as last seen (-1: not yet)
    int write_half;
    uint16_t write_pos;
    int play_half; // the half the baseband plays, the sample it is at
    uint16_t play_pos;
    uint32_t phase1;
    uint32_t phase2;
    uint32_t step1;
    uint32_t step2;
    bool two;
    bool lsb;
    uint32_t sent; // the phase sent so far
    uint16_t peak;
    uint16_t env_lo;
    uint16_t env_hi;
    uint16_t fm_amp;
    uint32_t pa_pin;
    bool gated;                      // the PA switch off now
    const volatile bool *hold;       // not NULL: the PA switch not turned on while this is false (the PTT released)
    uint16_t gate_below;             // samples below the gate in a row
    int32_t line;                    // the bias line's voltage as modelled (PA drive units, Q4)
    int32_t eq_lp;                   // the FM path's shelf as modelled (TX RAM units, Q4)
    bool hf;                         // ssb_tx_hf_eq on at this start: its taps, its last 5 inputs, the PA's 2 drives
    int32_t hf_c0;
    int32_t hf_c1;
    int32_t hf_c2;
    int32_t hf_line[5];
    uint16_t hf_lag[2];
    bool mic;
    bool wave;
    uint8_t wave_a_at;
    uint8_t wave_b_at;
    bool mic_primed;                 // three blocks waited for, the first dropped, then the samples (the jitter)
    uint8_t mic_head;
    uint8_t mic_count;
    uint8_t fir_at;
    uint16_t mic_at;
    int32_t hp_in;                   // the DC blocker's last input and output
    int32_t hp_out;
    int32_t agc;                     // Q16 (Q8 used)
    uint16_t mic_seen;               // samples since the start, up to MIC_SKIP
    int16_t mic_buf[MIC_BLOCKS][MIC_BLOCK];
    int16_t fir_line[2 * FIR_TAPS];  // twice: fir_line[fir_at + k] is the sample k before the last
    uint16_t env[SAMPLES];           // the PA drive of each TX RAM sample (GATE_OFF: the PA switch off)
    uint16_t dac_of[DAC_STEPS + 1];  // the PA drive at amplitude i * 1024
} s;

// cos and sin of a phase, Q15
static void RAM_CODE cordic_rotate(uint32_t phase, int32_t *cosine, int32_t *sine)
{
    int32_t z = (int32_t)phase;
    bool flip = false;

    if ((z > 0x40000000) || (z < -0x40000000)) { // to within 90 degrees: half a turn, the result negated
        z = (int32_t)(phase + 0x80000000u);
        flip = true;
    }
    int32_t x = CORDIC_K_Q15 << 14; // K * 2^29
    int32_t y = 0;
    for (int i = 0; i < 16; i++) {
        int32_t dx = y >> i;
        int32_t dy = x >> i;
        if (z >= 0) {
            x -= dx;
            y += dy;
            z -= atan_steps[i];
        } else {
            x += dx;
            y -= dy;
            z += atan_steps[i];
        }
    }
    x >>= 14;
    y >>= 14;
    *cosine = flip ? -x : x;
    *sine = flip ? -y : y;
}

// The phase of (x, y) and its magnitude times 1.6468 (the CORDIC gain); |x|, |y| below 2^29
static void RAM_CODE cordic_vector(int32_t x, int32_t y, uint32_t *phase, int32_t *magnitude)
{
    uint32_t a = 0;

    if (x < 0) { // to the right half plane
        int32_t t = x;
        if (y >= 0) {
            x = y; // -90 degrees
            y = -t;
            a = 0x40000000u;
        } else {
            x = -y; // +90 degrees
            y = t;
            a = 0xC0000000u;
        }
    }
    for (int i = 0; i < 16; i++) {
        int32_t dx = y >> i;
        int32_t dy = x >> i;
        if (y > 0) {
            x += dx;
            y -= dy;
            a += (uint32_t)atan_steps[i];
        } else {
            x -= dx;
            y += dy;
            a -= (uint32_t)atan_steps[i];
        }
    }
    *phase = a;
    *magnitude = x;
}

// The next mic sample; 0 while the capture is behind (counted)
static int32_t RAM_CODE mic_next(void)
{
    if ((s.mic_count < MIC_BLOCKS) && sound_mic_take(s.mic_buf[(s.mic_head + s.mic_count) % MIC_BLOCKS])) {
        s.mic_count++;
    }
    if (!s.mic_primed) {
        if (s.mic_count < 3) {
            return 0;
        }
        s.mic_head = (uint8_t)((s.mic_head + 1) % MIC_BLOCKS); // the first block dropped (the capture's start)
        s.mic_count--;
        s.mic_primed = true;
        s.mic_at = 0;
        s.hp_in = s.mic_buf[s.mic_head][0]; // the DC blocker starts on the mic's DC: no step on the air
    }
    if (s.mic_count == 0) {
        ssb_tx_stats[4]++;
        s.mic_primed = false;
        return 0;
    }
    int32_t v = s.mic_buf[s.mic_head][s.mic_at++];
    if (s.mic_at == MIC_BLOCK) {
        s.mic_at = 0;
        s.mic_head = (uint8_t)((s.mic_head + 1) % MIC_BLOCKS);
        s.mic_count--;
    }
    return v;
}

// The mic's analytic signal (Q15, the AGC's gain in)
static void RAM_CODE mic_analytic(int32_t *x, int32_t *y)
{
    int32_t in;
    if (s.wave) {
        in = wave_a[s.wave_a_at] + wave_b[s.wave_b_at];
        s.wave_a_at = (uint8_t)((s.wave_a_at + 1 == WAVE_A) ? 0 : (s.wave_a_at + 1));
        s.wave_b_at = (uint8_t)((s.wave_b_at + 1 == WAVE_B) ? 0 : (s.wave_b_at + 1));
    } else {
        in = mic_next();
    }
    int32_t hp = in - s.hp_in + ((s.hp_out * HP_POLE) >> 15);
    bool limited = (hp > 32767) || (hp < -32768);
    hp = (hp > 32767) ? 32767 : ((hp < -32768) ? -32768 : hp);
    s.hp_in = in;
    s.hp_out = hp;
    if (s.mic_seen < MIC_SKIP) {
        if (s.mic_primed) {
            s.mic_seen++;
        }
    } else {
        int32_t size = (hp < 0) ? -hp : hp;
        if (size > ssb_tx_mic_debug[0]) {
            ssb_tx_mic_debug[0] = size;
        }
        if (in < ssb_tx_mic_debug[4]) {
            ssb_tx_mic_debug[4] = in;
        }
        if (in > ssb_tx_mic_debug[5]) {
            ssb_tx_mic_debug[5] = in;
        }
        if ((in > MIC_RAIL) || (in < -MIC_RAIL)) {
            ssb_tx_mic_debug[6]++;
        }
        if (limited) {
            ssb_tx_mic_debug[7]++;
        }
    }

    s.fir_at = (uint8_t)((s.fir_at == 0) ? (FIR_TAPS - 1) : (s.fir_at - 1));
    s.fir_line[s.fir_at] = s.fir_line[s.fir_at + FIR_TAPS] = (int16_t)(hp >> 1);
    const int16_t *line = &s.fir_line[s.fir_at];
    int32_t re = 0;
    int32_t im = 0;
    for (int k = 0; k < FIR_TAPS; k++) {
        re += ssb_fir_re[k] * line[k];
        im += ssb_fir_im[k] * line[k];
    }
    re = ((re >> 14) * (s.agc >> 8)) >> 8;
    im = ((im >> 14) * (s.agc >> 8)) >> 8;
    *x = (re > 32767) ? 32767 : ((re < -32767) ? -32767 : re);
    *y = (im > 32767) ? 32767 : ((im < -32767) ? -32767 : im);
}

// The AGC from the envelope it gave: down fast at the peaks (1/32 a sample), up slowly to its top (about 4 dB/s)
static void RAM_CODE agc_update(int32_t m)
{
    if (m > AGC_TOP) {
        s.agc -= s.agc >> 5;
        if (s.agc < (AGC_MIN << 8)) {
            s.agc = AGC_MIN << 8;
        }
        ssb_tx_mic_debug[3]++;
    } else if (s.agc < ((int32_t)ssb_tx_agc_max << 8)) {
        s.agc += s.agc >> 14;
    }
    int32_t gain = s.agc >> 8;
    if (s.mic_seen < MIC_SKIP) {
        return;
    }
    if (gain < ssb_tx_mic_debug[1]) {
        ssb_tx_mic_debug[1] = gain;
    }
    if (gain > ssb_tx_mic_debug[2]) {
        ssb_tx_mic_debug[2] = gain;
    }
}

// The gate: the envelope a smoothstep down to 0 over the taper, so the PA drive has no step at the gate; the PA switch
// off (true) only after GATE_HOLD samples below it, so short dips (a two-tone's nulls) don't toggle it
static bool RAM_CODE soft_gate(uint32_t *amplitude)
{
    uint32_t g = ssb_tx_gate;
    uint32_t a = *amplitude;
    if (a < g) {
        if (s.gate_below < 0xFFFF) {
            s.gate_below++;
        }
        *amplitude = 0;
        return s.gate_below > GATE_HOLD;
    }
    s.gate_below = 0;
    if (a < g + GATE_TAPER) {
        uint32_t u = ((a - g) << 15) / GATE_TAPER;                     // 0 .. 32767
        uint32_t k = (((u * u) >> 15) * (3u * 32768u - 2u * u)) >> 15; // 3 u^2 - 2 u^3, Q15
        *amplitude = (a * k) >> 15;
    }
    return false;
}

// The next sample: its TX RAM value (the frequency), its PA drive
static int16_t RAM_CODE next_sample(uint16_t *drive)
{
    int32_t x;
    int32_t y;

    if (s.fm_amp) { // the FM path test: a sine and its two references in the TX RAM, the PA drive fixed
        int32_t c;
        int32_t s1;
        int32_t s2;
        int32_t s3;
        s.phase1 += s.step1;
        s.phase2 += STEP_PER_HZ * 1000;
        s.sent += STEP_PER_HZ * 1250; // its phase (this test sends no SSB)
        cordic_rotate(s.phase1, &c, &s1);
        cordic_rotate(s.phase2, &c, &s2);
        cordic_rotate(s.sent, &c, &s3);
        *drive = s.env_hi;
        return (int16_t)((s1 * s.fm_amp + ((s2 + s3) * s.fm_amp >> 2)) >> 15);
    }
    if (s.env_hi) { // the PA test: the frequency fixed, a square wave on the PA drive
        s.phase1 += s.step1;
        *drive = (s.phase1 < 0x80000000u) ? s.env_hi : s.env_lo;
        return 0;
    }

    if (s.mic) {
        mic_analytic(&x, &y);
    } else {
        s.phase1 += s.step1;
        cordic_rotate(s.phase1, &x, &y);
    }
    if (!s.mic && s.two) {
        int32_t x2;
        int32_t y2;
        s.phase2 += s.step2;
        cordic_rotate(s.phase2, &x2, &y2);
        x = (x + x2) >> 1;
        y = (y + y2) >> 1;
    }
    if (s.lsb) {
        y = -y;
    }

    uint32_t phase;
    int32_t magnitude;
    cordic_vector(x << 14, y << 14, &phase, &magnitude);
    int32_t m = ((magnitude >> 14) * CORDIC_K_Q15) >> 15;
    if (m > 32767) {
        m = 32767;
    }
    if (s.mic) {
        agc_update(m);
    }

    uint32_t top = ssb_tx_max_hz;
    int32_t limit = (int32_t)(((top < MAX_HZ_TOP) ? top : MAX_HZ_TOP) * STEP_PER_HZ);
    int32_t step = (int32_t)(phase - s.sent);
    if (step > limit) {
        step = limit;
    } else if (step < -limit) {
        step = -limit;
    }
    s.sent += (uint32_t)step;
    int32_t value = ((step >> 16) * (int32_t)ssb_tx_scale) >> 16;
    if (ssb_tx_freq_eq) { // the value the FM path's shelf turns into this frequency
        int32_t u = (((value << 4) - ((s.eq_lp * (int32_t)ssb_tx_eq_fb) >> 15)) * (int32_t)ssb_tx_eq_gain) >> 12;
        s.eq_lp += ((u - s.eq_lp) * (int32_t)ssb_tx_eq_alpha) >> 15;
        value = u >> 4;
    }
    if (s.hf) { // 5 symmetric taps: linear phase, 2 samples late (the PA drive delayed to match below)
        int32_t *l = s.hf_line;
        l[4] = l[3];
        l[3] = l[2];
        l[2] = l[1];
        l[1] = l[0];
        l[0] = (value > 32767) ? 32767 : ((value < -32768) ? -32768 : value); // the sum within int32
        value = (s.hf_c0 * l[2] + s.hf_c1 * (l[1] + l[3]) + s.hf_c2 * (l[0] + l[4])) >> 14;
    }

    uint32_t amplitude = ((uint32_t)m * s.peak) >> 15;
    bool off = soft_gate(&amplitude);
    uint32_t i = amplitude >> 10;
    int32_t lower = s.dac_of[i];
    *drive = (uint16_t)(lower + (((s.dac_of[i + 1] - lower) * (int32_t)(amplitude & 1023)) >> 10));
    if (off) {
        *drive |= GATE_OFF;
    }
    if (s.hf) {
        uint16_t d = *drive;
        *drive = s.hf_lag[1];
        s.hf_lag[1] = s.hf_lag[0];
        s.hf_lag[0] = d;
    }
    return (int16_t)((value > 32767) ? 32767 : ((value < -32768) ? -32768 : value));
}

static void RAM_CODE tick(void)
{
    (void)TIMER_EOI(TIMER_BLOCK);
    if (!s.running) {
        return;
    }
    ssb_tx_stats[0]++;

    int half = modem_fm_ram_cpu_half();
    if ((half >= 0) && (half != s.last_half)) { // the baseband starts on the other half
        if (s.last_half >= 0) {
            ssb_tx_stats[1]++;
            if (s.write_pos < HALF) {
                ssb_tx_stats[2]++;
            }
        }
        s.last_half = half;
        s.write_half = half;
        s.write_pos = 0;
        s.play_half = half ^ 1;
        s.play_pos = 0;
    }

    int at_env = (s.play_half * HALF + s.play_pos + ssb_tx_env_delay) & (SAMPLES - 1);
    int32_t pa = s.env[at_env] & DRIVE;
    int32_t step = ssb_tx_line_step;
    if (step) { // the drive that takes the modelled line to the envelope now, as far as the DAC goes
        int32_t target = pa << 4;
        pa = (s.line + (((target - s.line) * (int32_t)ssb_tx_line_gain) >> 8)) >> 4;
        pa = (pa < 0) ? 0 : ((pa > DAC_TOP) ? DAC_TOP : pa);
        s.line += (((pa << 4) - s.line) * step) >> 12;
    }
    modem_pa_drive_now((uint16_t)pa);
    bool off = (s.env[at_env] & GATE_OFF) != 0;
    if (ssb_tx_tap_left) {
        ssb_radio_tap_in[SSB_TX_TAP - ssb_tx_tap_left] = (int16_t)(pa | (off ? 0x8000 : 0));
        ssb_tx_tap_left--;
    }
    if ((off != s.gated) && (off || (s.hold == NULL) || *s.hold)) {
        gpio_output(s.pa_pin, !off);
        s.gated = off;
    }
    if (s.play_pos < (HALF - 1)) {
        s.play_pos++;
    }

    if (s.last_half < 0) {
        return;
    }
    if (s.write_pos >= HALF) {
        ssb_tx_stats[3]++;
        return;
    }
    uint16_t drive;
    int16_t value = next_sample(&drive);
    uint32_t at = (uint32_t)(s.write_half * HALF + s.write_pos);
    modem_fm_ram_put(at, value);
    s.env[at] = drive;
    s.write_pos++;
}

// The PA curve inverted: the drive at every 1024 of the amplitude
static void make_dac_of(void)
{
    for (int i = 0; i <= DAC_STEPS; i++) {
        uint32_t a = (i == DAC_STEPS) ? 32767u : (uint32_t)i * 1024u;
        int k = 0;
        while ((k < (PA_POINTS - 2)) && (a > PA_AMP[k + 1])) {
            k++;
        }
        s.dac_of[i] = (uint16_t)(PA_DAC[k] + ((uint32_t)(PA_DAC[k + 1] - PA_DAC[k]) * (a - PA_AMP[k])) /
                                                 (uint32_t)(PA_AMP[k + 1] - PA_AMP[k]));
    }
}

/* TIMER4 keeps the phase it starts with against the baseband's samples (one crystal): started at once, 0 - 125 us at
   random, and the envelope lands differently against the frequency each PTT. So it first times a turn of FM_ADDR_SW
   (a sample's start) as a stopwatch, its interrupt masked, then starts on that grid, SYNC_COUNTS after a sample */
#define SYNC_COUNTS  1500 // APB counts (-24 as good from 100 to 2500); + the tick's latency and length < a sample
#define SYNC_BRACKET 420  // a turn timed only between two valid reads this close (5 us): else something came between
#define SYNC_COARSE  34   // reads naming a half, a scheduler tick apart, to find a turn in (a turn is 32 ms); after
                          // the changeover FM_ADDR_SW names none for one half, then the first half: a turn after ~64 ms
#define SYNC_TRIES   4    // turns polled for once one is known to a tick, 32 ms apart; none timed: started unsynced
#define SYNC_BURST   32   // FM_ADDR_SW reads in one masked burst
#define SYNC_LEAD    8    // before a narrow window: shorter bursts, which go on masked into it (an interrupt just
                          // before the window would otherwise carry the task past its start)
#define SYNC_NARROW  3360 // a turn known within 40 us (an interrupt hid it last time): that window polled masked whole,
#define SYNC_MARGIN  420  // and this either side (the scheduler's tick keeps its phase against the turns: it would again)
// Masked at most: a burst (~31 us) or a lead and the window to the turn (~55 us), then the wait (18 us), one tick()
// (~33 us)
#define SYNC_LIMIT   170  // ms: no new try after this (the last may take ~75 more: a sleep to its turn, the poll)

static uint32_t watch(void) // the stopwatch: TIMER4 counting down from 2^32 - 1, as APB counts up
{
    return ~TIMER_CURRENT(TIMER_BLOCK);
}

static bool held(const volatile bool *hold)
{
    return (hold == NULL) || *hold;
}

static bool counting(void) // the stopwatch moving now (a stalled TIMER4 would give no tick)
{
    uint32_t at = watch();
    for (int n = 0; n < 16; n++) {
        if (watch() != at) {
            return true;
        }
    }
    return false;
}

static void timer_go(uint32_t period) // interrupts masked: the first tick a period from now
{
    TIMER_CONTROL(TIMER_BLOCK) = 0;
    (void)TIMER_EOI(TIMER_BLOCK); // no stale expiry
    TIMER_LOADCOUNT(TIMER_BLOCK) = period - 1; // the timer counts LOADCOUNT + 1
    s.running = true;
    TIMER_CONTROL(TIMER_BLOCK) = 0x03; // on, reload mode, its interrupt on
}

// The mic's blocks queued during the search, dropped (each would be latency for the whole PTT)
static void mic_drain(void)
{
    if (s.mic && !s.wave) {
        for (int i = 0; (i < 64) && sound_mic_take(s.mic_buf[0]); i++) {
        }
    }
}

// Polls until the turn expected within [*lo, *hi] is past by the guard (or the scheduler's ticks say it should be): 1
// timed and the timer started on it, 0 not timed (*lo, *hi narrowed to the reads around it if seen; or the stopwatch
// stopped: two equal reads), -1 hold false. Masked from the turn's read through the first tick, run here, so every
// half gets all its samples; a narrow window's reads masked together, from a short burst before it
static int sync_poll(uint32_t *lo, uint32_t *hi, uint32_t guard, const volatile bool *hold, uint32_t period)
{
    uint32_t end = *hi + guard;
    uint32_t left = (end - watch()) / (clock_apb_hz / 1000u); // ms
    TickType_t until = xTaskGetTickCount() + pdMS_TO_TICKS(((left < 40) ? left : 40) + 2);
    bool narrow = (*hi - *lo) <= SYNC_NARROW;
    uint32_t from = *lo - SYNC_MARGIN;
    uint32_t span = (*hi - *lo) + 2 * SYNC_MARGIN;
    int was = -1;
    uint32_t was_at = 0;
    uint32_t last = watch();

    for (;;) {
        uint32_t psr = irq_save();
        for (int k = 0;; k++) {
            int half = modem_fm_ram_cpu_half();
            uint32_t at = watch();
            if (at == last) { // TIMER4 stopped
                irq_restore(psr);
                return 0;
            }
            last = at;
            if ((half >= 0) && (was >= 0) && (half != was)) {
                if ((at - was_at) > SYNC_BRACKET) { // too far apart: something came between
                    *lo = was_at;
                    *hi = at;
                    irq_restore(psr);
                    return 0;
                }
                uint32_t now = at;
                for (uint32_t next; (now - at) < SYNC_COUNTS; now = next) { // masked to the start
                    next = watch();
                    if (next == now) {
                        break;
                    }
                }
                int r = 0; // the stopwatch stopped: not timed
                if ((now - at) >= SYNC_COUNTS) {
                    r = -1;
                    if (held(hold)) {
                        timer_go(period);
                        tick(); // position 0 now, the half's first sample; the timer's first tick is position 1
                        ssb_tx_sync[2] = at - was_at;
                        r = 1;
                    }
                }
                irq_restore(psr);
                return r;
            }
            if (half >= 0) { // else no half: no news
                was = half;
                was_at = at;
            }
            if (narrow ? (((at - from) >= span) && (k >= SYNC_LEAD)) : (k >= SYNC_BURST)) {
                break;
            }
        }
        irq_restore(psr);
        if (((int32_t)(watch() - end) > 0) || ((int32_t)(xTaskGetTickCount() - until) > 0)) {
            return 0; // none: woken after it
        }
        if (!held(hold)) {
            return -1;
        }
    }
}

// TIMER4 started on the baseband's sample grid; the caller blocked meanwhile (about 100 ms, 250 at most), busy
// only around the expected turn. No turn timed: started at once (counted). false: hold went false or TIMER4 doesn't
// count, nothing started
static bool timer_start(const volatile bool *hold)
{
    uint32_t period = clock_apb_hz / TIMER_HZ;
    uint32_t turn = period * HALF; // from one turn to the next, exactly
    uint32_t ms = clock_apb_hz / 1000u;
    uint32_t guard = ms / 4;
    uint32_t lo = 0;
    uint32_t hi = 0;
    bool known = false;

    TIMER_CONTROL(TIMER_BLOCK) = 0;
    (void)TIMER_EOI(TIMER_BLOCK);
    TIMER_LOADCOUNT(TIMER_BLOCK) = 0xFFFFFFFFu;
    TIMER_CONTROL(TIMER_BLOCK) = 0x07; // on, reload mode, its interrupt masked: the stopwatch
    TickType_t begun = xTaskGetTickCount();
    TickType_t limit = pdMS_TO_TICKS(SYNC_LIMIT);
    int was = modem_fm_ram_cpu_half();
    uint32_t was_at = watch();
    int named = 0;
    while ((named < SYNC_COARSE) && !known && held(hold) && ((xTaskGetTickCount() - begun) < limit)) {
        vTaskDelay(1); // a turn to within a tick, blocked between reads
        int half = modem_fm_ram_cpu_half();
        uint32_t at = watch();
        if (half >= 0) {
            named++;
            known = (was >= 0) && (half != was);
            lo = was_at;
            hi = at;
            was = half;
            was_at = at;
        }
    }
    for (int k = 0; known && (k < SYNC_TRIES) && held(hold) && ((xTaskGetTickCount() - begun) < limit); k++) {
        uint32_t now = watch(); // the next turn: blocked until just before it, then polled
        uint32_t n = (now - lo) / turn + 1;
        lo += n * turn;
        hi += n * turn;
        if ((lo - now) > (guard + ms)) {
            vTaskDelay(pdMS_TO_TICKS((lo - now - guard) / ms));
        }
        mic_drain();
        int r = sync_poll(&lo, &hi, guard, hold, period);
        if (r > 0) {
            ssb_tx_sync[0]++;
            return true;
        }
        if (r < 0) {
            break;
        }
    }
    mic_drain();
    uint32_t psr = irq_save();
    bool go = held(hold) && counting(); // else no tick would come
    if (go) {
        timer_go(period);
        ssb_tx_sync[1]++;
    } else {
        TIMER_CONTROL(TIMER_BLOCK) = 0;
    }
    irq_restore(psr);
    return go;
}

#define AUTO_SCALE_MIN 8000  // the factory bytes give 11200 .. 12100: outside these the byte is not one the
#define AUTO_SCALE_MAX 16000 // constants fit (and the shelf's integer range, to about 36000, stays far off)

static uint16_t unit_scale(const ssb_tx_test_t *test)
{
    uint64_t k = ssb_tx_auto_scale[test->lsb ? 1 : 0];
    uint64_t d = (uint64_t)test->mod_byte * test->freq;
    if ((k != 0) && (d != 0)) {
        uint64_t scale = (k * 1000000000u + d / 2) / d;
        if ((scale >= AUTO_SCALE_MIN) && (scale <= AUTO_SCALE_MAX)) {
            return (uint16_t)scale;
        }
    }
    uint16_t fixed = ssb_tx_unit_scale; // the cable may set any value: capped, the interrupt's integer range holds
    return (fixed < AUTO_SCALE_MAX) ? fixed : AUTO_SCALE_MAX;
}

bool ssb_tx_start(const ssb_tx_test_t *test)
{
    if (s.running) {
        return false;
    }
    s.step1 = (uint32_t)test->tone1_hz * STEP_PER_HZ;
    s.step2 = (uint32_t)test->tone2_hz * STEP_PER_HZ;
    s.two = (test->tone2_hz != 0);
    s.lsb = test->lsb;
    s.peak = test->peak;
    s.env_lo = test->env_lo;
    s.env_hi = test->env_hi;
    s.fm_amp = test->fm_amp;
    ssb_tx_scale = unit_scale(test);
    s.pa_pin = test->pa_pin;
    s.gated = true; // the caller turned the PA switch off: on at the first sample above the gate, not held on before it
    s.hold = test->hold;
    s.gate_below = 0xFFFF;
    s.mic = test->mic;
    s.wave = test->wave;
    s.wave_a_at = 0;
    s.wave_b_at = 0;
    s.mic_primed = false;
    s.mic_head = 0;
    s.mic_count = 0;
    s.mic_at = 0;
    s.fir_at = 0;
    s.hp_in = 0;
    s.hp_out = 0;
    if (s.agc == 0) { // the AGC goes on from the last transmission; the first starts at its top (ssb_tx_agc_max's
        s.agc = 2048 << 8; // default), as a later PTT after a pause would: higher, the first syllable is limited hard
    }
    s.mic_seen = 0;
    for (int i = 0; i < 8; i++) {
        ssb_tx_mic_debug[i] = 0;
    }
    ssb_tx_mic_debug[1] = 0x7FFFFFFF;
    ssb_tx_mic_debug[4] = 0x7FFFFFFF;
    ssb_tx_mic_debug[5] = -0x7FFFFFFF;
    for (int i = 0; i < 2 * FIR_TAPS; i++) {
        s.fir_line[i] = 0;
    }
    s.phase1 = 0;
    s.phase2 = 0;
    s.sent = 0;
    s.last_half = -1;
    s.play_half = 0;
    s.play_pos = 0;
    make_dac_of();
    for (int i = 0; i < SAMPLES; i++) {
        s.env[i] = (uint16_t)(s.dac_of[0] | GATE_OFF);
    }
    s.line = s.dac_of[0] << 4;
    s.eq_lp = 0;
    uint32_t hf = ssb_tx_hf_eq;
    s.hf = (hf >= 1) && (hf <= 3);
    s.hf_c1 = HF_EQ_TAPS[s.hf ? hf : 0][0];
    s.hf_c2 = HF_EQ_TAPS[s.hf ? hf : 0][1];
    s.hf_c0 = 16384 - 2 * s.hf_c1 - 2 * s.hf_c2;
    for (int i = 0; i < 5; i++) {
        s.hf_line[i] = 0;
    }
    s.hf_lag[0] = s.hf_lag[1] = (uint16_t)(s.dac_of[0] | GATE_OFF);
    for (int i = 0; i < 5; i++) {
        ssb_tx_stats[i] = 0;
    }

    irq_register(IRQ_TIMER4, tick);
    return timer_start(test->hold);
}

void ssb_tx_stop(void)
{
    TIMER_CONTROL(TIMER_BLOCK) = 0;
    s.running = false;
    modem_pa_drive(0);
}

bool ssb_tx_running(void)
{
    return s.running;
}
