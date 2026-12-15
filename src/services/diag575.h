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

// DIAGNOSTIC BUILD for issue 575, not for a release: what takes the CPU during each DMR transmission, into the debug log
#ifndef DIAG575_H
#define DIAG575_H

#include <stdbool.h>
#include <stdint.h>

extern volatile uint32_t diag575_off;        // set over the cable: nothing measured, to compare the build with itself
extern volatile bool diag575_on;             // what diag575_tick() made of it
extern volatile uint32_t diag575_irq_all;    // in interrupts so far, in timer counts
extern volatile uint32_t diag575_irq_of[64]; // ... of each (vector - 32)
extern volatile uint32_t diag575_total[2];   // voice frames encoded and their us, counted when off too
uint32_t diag575_counts(void);               // the 1 ms timer as a running count; the interrupts off
void diag575_tick(void);                     // the input task, every 10 ms
void diag575_release_seen(void);             // the PTT let go, as the input task sees it
void diag575_release_posted(void);           // the PTT's release in the UI's queue
void diag575_release_taken(void);            // ... taken by the UI task
void diag575_begin(bool repeater);           // the software transmitter begins
void diag575_encoded(uint32_t us, uint32_t backlog); // a voice frame encoded, the mic blocks waiting

#endif
