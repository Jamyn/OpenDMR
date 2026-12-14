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
 * OpenDMR, widget: auto layout (layout_fit.h). No drawing here: the host test (tools/layout/test_layout_fit.c) builds
 * this file alone.
 */

#include "layout_fit.h"

static bool in(const layout_item_t *item)
{
    return layout_item_shown(item);
}

static int32_t total(const layout_item_t *items, int count)
{
    int32_t sum = 0;

    for (int i = 0; i < count; i++) {
        if (in(&items[i])) {
            sum += items[i].min[items[i].level];
        }
    }
    return sum;
}

// Items i and j move together (the same group, or the same item)
static bool together(const layout_item_t *items, int i, int j)
{
    return (i == j) || ((items[i].group != 0) && (items[i].group == items[j].group));
}

// The height item i's group gains (+) or loses (-) with each of its items step levels down (+1) or up (-1)
static int32_t group_change(const layout_item_t *items, int count, int i, int step)
{
    int32_t change = 0;

    for (int j = 0; j < count; j++) {
        const layout_item_t *it = &items[j];
        int next = it->level + step;

        if (in(it) && together(items, i, j) && (next >= 0) && (next < it->levels)) {
            change += it->min[next] - it->min[it->level];
        }
    }
    return change;
}

static void group_step(layout_item_t *items, int count, int i, int step)
{
    for (int j = 0; j < count; j++) {
        layout_item_t *it = &items[j];
        int next = it->level + step;

        if (in(it) && together(items, i, j) && (next >= 0) && (next < it->levels)) {
            it->level = (uint8_t)next;
        }
    }
}

// The size compared (x 16 for the importance's fraction)
static int32_t rank(const layout_item_t *item)
{
    return ((int32_t)item->size[item->level] * 16) / ((item->importance > 0) ? item->importance : 1);
}

// Each item at its largest font, then down a font at a time; false: all at their smallest and still too high
static bool shrink(layout_item_t *items, int count, int32_t room)
{
    for (int i = 0; i < count; i++) {
        items[i].level = 0;
    }
    while (total(items, count) > room) {
        int best = -1;

        for (int i = 0; i < count; i++) {
            const layout_item_t *it = &items[i];

            if (!in(it) || ((it->level + 1) >= it->levels)) {
                continue;
            }
            // the largest for its importance; the same: the one with less weight
            if ((best < 0) || (rank(it) > rank(&items[best])) ||
                ((rank(it) == rank(&items[best])) && (it->weight < items[best].weight))) {
                best = i;
            }
        }
        if (best < 0) {
            return false;
        }
        group_step(items, count, best, 1);
    }
    return true;
}

// An item shrunk more than needed: its font back while it fits, the largest at first first
static void grow_back(layout_item_t *items, int count, int32_t room)
{
    for (;;) {
        int best = -1;
        int32_t used = total(items, count);

        for (int i = 0; i < count; i++) {
            const layout_item_t *it = &items[i];

            if (!in(it) || (it->level == 0) || ((used + group_change(items, count, i, -1)) > room)) {
                continue;
            }
            if ((best < 0) || (it->size[0] > items[best].size[0])) {
                best = i;
            }
        }
        if (best < 0) {
            return;
        }
        group_step(items, count, best, -1);
    }
}

// The room left by weight, each up to its usual height (rounds until nothing more is taken)
static void share(layout_item_t *items, int count, int32_t room)
{
    int32_t spare = room;

    for (int i = 0; i < count; i++) {
        layout_item_t *it = &items[i];

        it->height = in(it) ? it->min[it->level] : 0;
        spare -= it->height;
    }
    while (spare > 0) {
        int32_t weights = 0;
        int32_t given = 0;

        for (int i = 0; i < count; i++) {
            const layout_item_t *it = &items[i];

            if (in(it) && (it->weight > 0) && (it->height < it->pref[it->level])) {
                weights += it->weight;
            }
        }
        if (weights == 0) {
            return;
        }
        for (int i = 0; (i < count) && (given < spare); i++) {
            layout_item_t *it = &items[i];
            int32_t want = in(it) ? (it->pref[it->level] - it->height) : 0;
            int32_t part = (spare * it->weight) / weights;

            if ((it->weight == 0) || (want <= 0)) {
                continue;
            }
            part = (part < 1) ? 1 : part;
            part = (part > want) ? want : part;
            part = (part > (spare - given)) ? (spare - given) : part;
            it->height = (int16_t)(it->height + part);
            given += part;
        }
        spare -= given;
    }
}

void layout_fit(layout_item_t *items, int count, int32_t top, int32_t bottom)
{
    int32_t room = bottom - top;

    for (int i = 0; i < count; i++) {
        items[i].dropped = false;
    }
    while (!shrink(items, count, room)) {
        int out = -1;

        for (int i = 0; i < count; i++) {
            const layout_item_t *it = &items[i];

            if (in(it) && (it->drop > 0) && ((out < 0) || (it->drop < items[out].drop))) {
                out = i;
            }
        }
        if (out < 0) {
            break; // nothing left to drop: all at their smallest, the last ones past bottom
        }
        items[out].dropped = true;
    }
    grow_back(items, count, room);
    share(items, count, room);

    int32_t y = top;

    for (int i = 0; i < count; i++) {
        items[i].y = (int16_t)y;
        y += items[i].height;
    }
}
