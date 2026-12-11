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

#ifndef DM32_SSB_TX_H
#define DM32_SSB_TX_H

#include <stdbool.h>
#include <stdint.h>

/* SSB transmit by polar modulation (the FD6818 modulates FM only): the instantaneous frequency of the SSB signal
   through the baseband's FM path from its TX RAM (modem_fm_ram_*: DC coupled, about 0.70 Hz a unit), its envelope
   through the PA bias DAC. One 8 kHz interrupt (TIMER4) does both: each tick one sample into the half of the TX RAM
   the CPU may write, and the envelope of the sample the baseband plays now to the PA. FM_ADDR_SW turning over puts
   both back in step, so the two clocks never drift apart. Sources: one or two tones (cable "ssb tone"), the PA test
   (cable "ssb env"), the mic (a USB / LSB channel's PTT: 300 - 2700 Hz through a complex FIR, an AGC), two synthetic
   vowels through the mic's path (cable "ssb wave": known lines, so what else comes out is the distortion). */

typedef struct ssb_tx_test {
    uint16_t tone1_hz; // audio tones of the test signal: two tones of half amplitude each, or tone2_hz 0: one tone
    uint16_t tone2_hz;
    bool lsb;          // lower sideband (else upper)
    uint16_t peak;     // the envelope's peak, Q15 of the PA curve's top (ssb_tx.c PA_CURVE)
    uint16_t env_lo;   // env_hi not 0: the PA test, the frequency fixed and the PA drive a square wave between these
    uint16_t env_hi;   // at tone1_hz (the bias line's step response)
    uint32_t pa_pin;   // the PA switch on (the radio fills it in): ssb_tx_gate turns it off at the envelope's nulls
    bool mic;          // the mic (sound_mic_start() by the caller) instead of the tones
    bool wave;         // with mic: two synthetic vowels (125 and 173.9 Hz) through the mic's path instead of the mic
    uint16_t fm_amp;   // not 0: the FM path test, the PA drive env_hi, the TX RAM a sine of fm_amp units at tone1_hz
                       // plus 1000 and 1250 Hz at a quarter of it (the references: a pure delay there)
    const volatile bool *hold; // not NULL: the start goes on, and the PA switch comes on, only while this is true
    uint32_t freq;             // the TX frequency (10 Hz) and RF_MOD_BIAS_CTRL's 4FSK byte in use (the radio fills
    uint8_t mod_byte;          // them in): the unit scale from them (ssb_tx_auto_scale); 0: ssb_tx_unit_scale
} ssb_tx_test_t;

// The mic's complex FIR (300 - 2700 Hz, positive frequencies only, Q15, times 2; the receiver uses it too)
#define SSB_FIR_TAPS 63
extern int16_t ssb_fir_re[SSB_FIR_TAPS];
extern int16_t ssb_fir_im[SSB_FIR_TAPS];

// The menu's SSB TX (Radio options): USB / LSB channels transmit only while it is on. In RAM only: off at every
// start (the transmitter is a test, its other sideband not far enough down yet)
extern volatile uint8_t ssb_tx_enabled;

// Starts the interrupt; the radio and the baseband set up first, the PA switch off and its drive 0 (radio_ssb_test()):
// the interrupt turns the switch on at the signal's first sample above the gate. Blocks while it finds the baseband's
// sample grid (ssb_tx.c timer_start(), about 100 ms, 250 at most). false: already running, hold went false or TIMER4
// doesn't count (nothing started)
bool ssb_tx_start(const ssb_tx_test_t *test);
void ssb_tx_stop(void); // the interrupt off, the PA drive 0, the PA switch left for the caller (any task, any time)
bool ssb_tx_running(void);

// Tuning over the cable (dm32dbg.py mwb): the envelope of the sample this many after the one the baseband plays now
// (its FM path is about 2.2 ms slower than the PA, 1 ms of it the bias line: -24 with the line's model on, -17
// without; measured 2026-12-05 with two tones); the bias line's model, a low pass of 1.3 ms (fitted 2026-12-05 to the
// PA's envelope with vowels; 1 ms left the opposite sideband 3 - 4 dB higher): its step a sample
// (1 - e^(-T / tau), Q12; 0: no model, the drive as the curve gives it) and that step's inverse (Q8): the drive that
// brings the line to the envelope in one sample, within 0 .. 4095; TX RAM units a frequency step of 1/65536 cycle a
// sample gives, << 16 (11334: 8000 / 2^16 Hz a step at 0.7058 Hz a unit); the instantaneous frequency's limit (Hz)
extern volatile int16_t ssb_tx_env_delay;
extern volatile uint16_t ssb_tx_line_step;
extern volatile uint16_t ssb_tx_line_gain;
// the PA switched off while the envelope is below this (Q15 of the PA curve's top; 0: never) for over 1 ms, the
// envelope tapered to 0 just above it (ssb_tx.c soft_gate()): deep nulls the bias line can't make (it turns the PA
// off in about 50 us); 1000 at a 50 % peak best for two tones (2026-12-05)
extern volatile uint16_t ssb_tx_gate;
extern volatile uint16_t ssb_tx_unit_scale;
extern volatile uint16_t ssb_tx_max_hz;
// The unit scale each start takes (ssb_tx_scale, read by the interrupt): ssb_tx_auto_scale[lsb] x 1e9 / (the 4FSK
// byte in use x the TX frequency in 10 Hz); ssb_tx_unit_scale (at most 16000) if that is 0, has no byte or frequency,
// or gives a scale outside 8000 .. 16000
extern volatile uint16_t ssb_tx_auto_scale[2];
extern volatile uint16_t ssb_tx_scale;
// SIG_CENTER's TX bias bytes this many steps from the calibration while SSB transmits (radio_tx.c), put back as it ends
extern volatile int8_t ssb_tx_center_steps;

// the mic's envelope peak (Q15 of the PA curve's top) a USB / LSB transmission uses; the AGC's top gain (Q8)
extern volatile uint16_t ssb_tx_mic_peak;
extern volatile uint16_t ssb_tx_agc_max;
// the last mic transmission from 0.2 s on, read over the cable after (the cable's plug switches the mic off): the
// largest mic sample DC blocked, the AGC's lowest and highest gain (Q8), the samples it pulled down, the smallest and
// largest raw sample, raw samples beyond +-32000 (the ADC clipping), DC blocked samples limited
extern volatile int32_t ssb_tx_mic_debug[8];
// A recording for tools over the cable: set ssb_tx_tap_left to SSB_TX_TAP, the next ticks' PA drives (bit 15: the PA
// switched off) go into ssb_radio_tap_in (the receiver doesn't run while transmitting), it counts down to 0
#define SSB_TX_TAP 4000
extern volatile uint32_t ssb_tx_tap_left;


// The FM path's shelf made up: measured 2026-12-05 with streamed sines 1 - 2000 Hz, 0.707 Hz a unit at DC, 0.52 above
// 200 Hz, between as 0.52 + 0.187 / (1 + j f / 32 Hz). On / off, then the inverse u = (v - fb lp) gain,
// lp += alpha (u - lp): gain = 1 / (a + b alpha) Q12, fb = b (1 - alpha) Q15, alpha = 1 - e^(-2 pi fc T) Q15 with
// a = 0.52 / 0.707, b = 1 - a (DC stays 1, so the frequencies stay where they are)
extern volatile uint16_t ssb_tx_freq_eq;
extern volatile uint16_t ssb_tx_eq_gain;
extern volatile uint16_t ssb_tx_eq_fb;
extern volatile uint16_t ssb_tx_eq_alpha;
// The TX RAM word's fast swings smoothed (a dip near 2 kHz in its modulation), taken at each start: 0 (or above 3)
// off, 1 - 3 deeper (ssb_tx.c HF_EQ_TAPS), the PA drive 2 samples later with the word; the FM and PA tests bypass it.
// Measured: less distortion on most tone pairs and less splatter, broadband audio a little less faithful
extern volatile uint8_t ssb_tx_hf_eq;

// ticks, halves begun, halves begun before the last was full (late), ticks with the half full (waiting), mic
// samples missing (the capture behind)
extern volatile uint32_t ssb_tx_stats[5];
// starts on the baseband's sample grid, starts without it (no turn of FM_ADDR_SW timed), the last grid start's
// uncertainty (APB counts between the reads around the turn)
extern volatile uint32_t ssb_tx_sync[3];

#endif
