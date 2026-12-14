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
 * OpenDMR, widget: auto layout (docs: the ai repo's OpenDM32/notes/auto_layout.html, #551). Items one under the other
 * in a room; each has fonts from large to small, a height for each (its least margins) and a height it is drawn at when
 * there is room (its usual margins). All start with their largest font; while they don't fit, the item with the
 * largest font for its importance goes down a font (a group together: RX and TX). All at their smallest and still too
 * many: the one to drop first is left out and it starts again. Then an item shrunk more than needed gets its font back
 * if that fits, and the room left goes by weight up to the usual heights. Fonts only from those the item lists.
 */

#ifndef DM32_LAYOUT_FIT_H
#define DM32_LAYOUT_FIT_H

#include <stdbool.h>
#include <stdint.h>

#define LAYOUT_LEVELS 3 // fonts per item

typedef struct {
    // in
    uint8_t levels;              // 1 .. LAYOUT_LEVELS, largest font first
    uint8_t size[LAYOUT_LEVELS]; // each level's font size (px)
    int16_t min[LAYOUT_LEVELS];  // each level's height with its least margins
    int16_t pref[LAYOUT_LEVELS]; // and the height it grows to when there is room (>= min)
    uint8_t weight;              // its share of the room left (0: none)
    uint8_t importance;          // size / importance: the largest goes down first (1: as its size)
    uint8_t group;               // 0: alone; items of a group go down and up together
    uint8_t drop;                // 0: always there; else left out when all are at their smallest, 1 first
    bool removed;                // not shown (an option, nothing to show): no room
    // out (layout_fit())
    uint8_t level; // the font used
    bool dropped;  // left out for room
    int16_t y;
    int16_t height;
} layout_item_t;

// From top down to bottom (exclusive). An item removed or dropped has height 0 at the y where it would be
void layout_fit(layout_item_t *items, int count, int32_t top, int32_t bottom);
// An item that is drawn (not removed or dropped)
static inline bool layout_item_shown(const layout_item_t *item)
{
    return !item->removed && !item->dropped;
}

#endif
