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

#ifndef DM32_FREQ_CAL_H
#define DM32_FREQ_CAL_H

#include <stdbool.h>
#include <stdint.h>

/* The frequency correction (freq_cal.c): the reference crystal's error, in ppb, taken off every frequency the
   transceiver is tuned to (trx_set_correction(), 10 Hz steps), receive and transmit alike. Measured against another
   station's FM carrier (freq_cal_screen.c), stored in a block of ours in the window; the factory calibration is not
   changed. */

#define FREQ_CAL_PPB_MAX 20000 // +-20 ppm: more is not a crystal's error

void freq_cal_load(void);  // at start: the correction to the transceiver
int32_t freq_cal_ppb(void); // the correction now; positive: our frequencies were low, raised
// A new correction, stored and in use from the next retune (radio_retune() retunes at once); false: not stored
bool freq_cal_set_ppb(int32_t ppb);
void freq_cal_keep_block(uint32_t sector_address, uint8_t *sector); // a CPS sector write keeps the block

// The other station's carrier in a recording of the CPU's USB receiver (8 kHz, ssb_radio.h), FREQ_CAL_TONE_HZ when
// both are on frequency: its offset in 0.01 Hz (positive: the other is above our frequency). false: no carrier
// strong enough over the recording's noise (only the receiver's own spurs). Uses the SSB receiver's RAM: only while
// it runs (and its recording is done).
#define FREQ_CAL_TONE_HZ 1500 // the receiver tuned 1.5 kHz under the other: +-1.2 kHz measured (300 - 2700 Hz)
bool freq_cal_estimate(const int16_t *samples, uint32_t count, int32_t *offset_centihz);

#endif
