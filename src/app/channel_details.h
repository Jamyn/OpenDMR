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

#ifndef DM32_CHANNEL_DETAILS_H
#define DM32_CHANNEL_DETAILS_H

#include "ui.h"
#include "widgets.h"
#include "lockouts.h"

#include <stddef.h>
#include <stdint.h>

// The channel details (menuChannelDetails.c): every item of the channel (or VFO) of the home screen, changed in
// place, written to the codeplug when the screen is left. Pushed with ui_push(&channel_details_screen, arg): arg NULL
// on its first item, else 1 + an item of channel_details_grid_items() on it.
extern const ui_screen_t channel_details_screen;

// The same editing for the channel grid (channel_grid.c), on the home screen's channel or VFO:
void channel_details_open(void);  // its enter(): from now on the changes are kept
void channel_details_close(void); // its leave(): written to the codeplug (a VFO saved) when it changed
// The grid's items for the channel's mode, in their order, then channel_actions.c's (its items: those functions
// below take them too); returns how many (at most max)
int channel_details_grid_items(uint8_t *items, int max);
// An item's label and value as the details show them
void channel_details_format(int item, char *label, size_t label_size, char *value, size_t value_size);
void channel_details_change(int item, int direction); // LEFT (-1) / RIGHT (+1), the knob
// The value the item would show after steps changes (+ / -), nothing changed (the value editor's list of values)
void channel_details_preview(int item, int steps, char *value, size_t value_size);
// The channel as it is now kept aside, and put back (the value editor's undo)
void channel_details_mark(void);
void channel_details_back_to_mark(void);
// The Lockout tile's change (lockouts_set_current()), kept by the edit when the screen is left; false: not done
bool channel_details_set_lockout(lockout_t state);
bool channel_details_is_bool(int item);                 // a switch
// The channel's name (a VFO's: VFO A / B), its receive frequency and its mode
void channel_details_heading(char *title, size_t title_size, char *frequency, size_t frequency_size, char *mode,
                             size_t mode_size);

// The frequency cards over the grid: RX and TX (the grid keeps their items as it keeps its tiles')
#define CHANNEL_DETAILS_RX 1
#define CHANNEL_DETAILS_TX 2
// The frequency ("462.66250") and, for TX, its offset from RX ("-5M", "+0.600M"; "" when the same)
void channel_details_frequency(bool tx, char *frequency, size_t frequency_size, char *offset, size_t offset_size);
// The knob: RX a step (the channel's) up or down, TX along with it; TX the next repeater shift
void channel_details_step_frequency(bool tx, int direction);
// A key on a frequency card: a digit (1 - 9) or the menu key starts typing it, then every key goes to the typing
// (LEFT a digit back, the menu key or the 8th digit sets it, the back key ends it); true: taken. RX typed moves TX
// along (the same offset)
bool channel_details_frequency_key(bool tx, const ui_event_t *ev);
// The typing on that card, NULL when none
const digit_entry_t *channel_details_frequency_entry(bool tx);

// What the home screen shows, as the dual watch paths: a channel number (1 ..), -1 VFO A, -2 VFO B; 0: no channel
int channel_details_current_ref(void);

#endif
