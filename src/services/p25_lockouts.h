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

#ifndef DM32_P25_LOCKOUTS_H
#define DM32_P25_LOCKOUTS_H

#include <stdbool.h>
#include <stdint.h>

// P25 talk groups locked out of trunk following (p25_radio.c grant_wanted()), from the idea and the code of #276: for
// now (until power off) or for good (a custom data block), up to P25_LOCKOUTS_MAX each. A talk group is in one of the
// two at most. Changed by the UI task only; p25_lockouts_has() is read by the receive task too.
#define P25_LOCKOUTS_MAX 32

void p25_lockouts_load(void); // at power on: the saved ones
bool p25_lockouts_has(uint16_t tg);
bool p25_lockouts_add(uint16_t tg, bool saved);        // into that list, out of the other; false: full, a write failed
int p25_lockouts_count(bool saved);
uint16_t p25_lockouts_get(bool saved, int index);       // 0: none
bool p25_lockouts_remove(bool saved, int index);       // false: a write failed
bool p25_lockouts_clear(void);                         // both lists; false: a write failed

#endif
