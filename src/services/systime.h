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

#ifndef DM32_TICKS_H
#define DM32_TICKS_H

#include <stdint.h>

extern volatile uint32_t systime_ms;         // milliseconds since start (1 ms timer, not the FreeRTOS tick)
extern volatile uint32_t systime_app_passes; // incremented by the main task: the monitor checks that it runs

void systime_init(void);
uint32_t systime_get_ms(void);
uint32_t systime_get_us(void); // microseconds (wraps after 71 minutes)

// The watchdog (systime.c): a stall of the tick or the main task resets the radio from systime_watchdog_start() on
extern volatile uint32_t systime_last_reset[7];      // the reset record found at the start (0: none)
extern volatile uint32_t systime_watchdog_resets;    // watchdog resets after a stall or exception since the power on
extern volatile uint32_t systime_watchdog_hold;      // not 0: never reset (set with dm32dbg.py)
void systime_watchdog_start(void);
void systime_watchdog_stop(void); // off for good, not started again (Auto Power Off with the knob on)
void systime_record_exception(uint32_t number, uint32_t epc, uint32_t epsr, uint32_t lr);

// Why the radio started (systime_init()): no count kept through the reset (a power on, as far as RAM can tell), a
// restart asked for (systime_mark_restart() before it), a stall or an exception (systime_last_reset), another reset
enum {
    SYSTIME_START_POWER_ON,
    SYSTIME_START_SOFTWARE,
    SYSTIME_START_STALL,
    SYSTIME_START_EXCEPTION,
    SYSTIME_START_OTHER
};
extern volatile uint8_t systime_start;
void systime_mark_restart(void);

#endif
