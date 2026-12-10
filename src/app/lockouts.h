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
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#ifndef DM32_LOCKOUTS_H
#define DM32_LOCKOUTS_H

#include "list_screen.h"

#include <stdbool.h>

// What the scans leave out (lockouts.c). The main menu: all of them, unlocked one by one (ui_push(&pick_list_screen,
// &lockouts_list)). The quick menu: the current channel or VFO frequency, off, temp or permanent.
extern const ui_pick_list_t lockouts_list;

typedef enum { LOCKOUT_OFF, LOCKOUT_TEMP, LOCKOUT_PERMANENT } lockout_t; // temp: until power off

lockout_t lockouts_current(void);
bool lockouts_set_current(lockout_t state); // false: not done (the list full, a write failed)
// The P25 talk group followed (trunk following) locked out with the key of the timeslot (*): short (saved false) for
// now, held (saved true) for good (keymap.c: a key with a long action does its short one at the release); the call
// ends. False: none followed, the key does what it did
bool lockouts_followed_group(bool saved);
// P25 trunking (#402): the talk group of the call followed held (only its calls followed), or the hold released;
// false: no hold and no call followed (an error beep)
bool lockouts_hold_followed_group(void);

#endif
