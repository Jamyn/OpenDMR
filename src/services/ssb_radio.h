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

#ifndef DM32_SSB_RADIO_H
#define DM32_SSB_RADIO_H

#include <stdbool.h>
#include <stdint.h>

/* USB / LSB received through the CPU (a test, ssb_radio.c): the FD6818 with the DMR settings and its SSB
   demodulator's audio to the baseband, its oscillator 3 kHz beside the carrier (above for USB, below for LSB) so the
   wanted sideband comes out as 300 - 2700 Hz turned over and the other one above 3 kHz, where the 3 kHz filter and
   the complex FIR leave it out; the modem's recording (afrx) turned back over, an AGC, the voice playback. */

extern volatile uint8_t ssb_radio_soft;      // not 0: USB / LSB channels received so (else the FD6818's audio as before)
// The RF gain (ssb_radio.c): fixed at this step (0 .. 13, the least to the most, about 5 dB apart; at the next
// start of the receiver) or set from here (> 13). A half peaking over rf_high: a step down; a step
// up when a step louder (the recording's noise, about rf_floor at the peaks, not louder) stays under rf_up for
// rf_hang halves (then rf_space halves between steps). rf_delay_down / up: the samples into the next half the audio
// AGC takes a step down / up over (the recording shows it 36 - 88 later). rf_force: a step (0 .. 13) taken
// once, for tests. rf_debug: the tap's sample at the last change and where the envelope was scaled, the changes,
// the step (16 bits up) and the last half's peak
extern volatile uint8_t ssb_radio_rf_fix;
extern volatile uint16_t ssb_radio_rf_high;
extern volatile uint16_t ssb_radio_rf_up;
extern volatile uint16_t ssb_radio_rf_hang;
extern volatile uint16_t ssb_radio_rf_space;
extern volatile uint16_t ssb_radio_rf_floor;
extern volatile uint16_t ssb_radio_rf_delay_down;
extern volatile uint16_t ssb_radio_rf_delay_up;
extern volatile uint8_t ssb_radio_rf_force;
extern volatile uint32_t ssb_radio_rf_debug[4];
// The AGC (a hang AGC, tuned over the cable): its top gain (Q8), the peaks' level, the samples the gain is held after
// a peak, how fast a peak is followed and the gain comes back up (shifts: 1 / 2^n of the gap a sample)
extern volatile uint16_t ssb_radio_agc_max;
extern volatile uint16_t ssb_radio_agc_target;
extern volatile uint16_t ssb_radio_agc_hang;
extern volatile uint8_t ssb_radio_agc_attack;
extern volatile uint8_t ssb_radio_agc_release;
// the playback's delay: a frame finding this many samples queued is dropped (what queued while the speaker started
// would stay for good); the frames dropped so
extern volatile uint16_t ssb_radio_queue_max;
extern volatile uint32_t ssb_radio_dropped;
extern volatile uint32_t ssb_radio_stats[4]; // halves, playback underruns, frames written, the AGC's gain now (Q8)
// A recording for tools over the cable: set ssb_radio_tap_left to SSB_RADIO_TAP, the next samples go into
// ssb_radio_tap_in (the FD6818's audio as recorded) and ssb_radio_tap_out (what is played), it counts down to 0
#define SSB_RADIO_TAP 4000 // 0.5 s
extern volatile uint32_t ssb_radio_tap_left;
extern int16_t ssb_radio_tap_in[SSB_RADIO_TAP];
extern int16_t ssb_radio_tap_out[SSB_RADIO_TAP];

bool ssb_radio_wanted(uint8_t mode); // a USB / LSB channel received through the CPU
void ssb_radio_start(uint32_t rx_freq, bool lsb);
void ssb_radio_stop(void);
void ssb_radio_retune(uint32_t rx_freq); // the VFO tuned: only the oscillator moved

#endif
