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

#ifndef DM32_CHANNEL_ACTIONS_H
#define DM32_CHANNEL_ACTIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ui.h"

// The channel grid's tiles after the channel's own settings (channel_grid.c), for the home screen's channel or VFO:
// the radio's settings that go with it (filters, CC scan, dual watch ...) and what can be done with it (to the VFO,
// to a zone ...). Their items from CHANNEL_ACTIONS_FIRST on, apart from channel_details.c's
#define CHANNEL_ACTIONS_FIRST 64

bool channel_actions_owns(int item);
// The items for the channel or VFO now; those of no use now (N/A) left out; returns how many (at most max)
int channel_actions_items(uint8_t *items, int max);
void channel_actions_format(int item, char *label, size_t label_size, char *value, size_t value_size);
void channel_actions_change(int item, int direction); // the knob: in use at once
bool channel_actions_is_bool(int item);                // a switch
bool channel_actions_is_action(int item);              // the menu key does it (a chevron on its tile)
// Does it: false when it asks first (it overwrites a channel): channel_actions_confirm_text() asked, then
// channel_actions_run(item, true). Those that leave the grid pop it first (it writes what was changed)
bool channel_actions_run(int item, bool confirmed);
const char *channel_actions_confirm_text(int item);
// The value after steps changes, nothing changed (the value editor's list of values)
void channel_actions_preview(int item, int steps, char *value, size_t value_size);
void channel_actions_mark(void); // the settings kept aside, and put back (the value editor's undo)
void channel_actions_back_to_mark(void);
void channel_actions_close(void); // the grid left: the settings saved when they changed

// Talkaround of the channel screen (not kept over power off, as the main firmware's uiDataGlobal.talkaround)
bool channel_actions_talkaround(void);

#endif
