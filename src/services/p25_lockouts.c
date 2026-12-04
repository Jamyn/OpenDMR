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

#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "custom_data.h"
#include "p25_lockouts.h"

typedef struct {
    uint32_t count;
    uint16_t tg[P25_LOCKOUTS_MAX];
} list_t; // the saved one is stored as it is

static list_t lists[2]; // [false] for now, [true] for good

static int find(const list_t *list, uint16_t tg)
{
    for (uint32_t i = 0; i < list->count; i++) {
        if (list->tg[i] == tg) {
            return (int)i;
        }
    }
    return -1;
}

static void take_out(list_t *list, int index)
{
    memmove(&list->tg[index], &list->tg[index + 1], (list->count - (uint32_t)index - 1) * sizeof(list->tg[0]));
    list->tg[--list->count] = 0;
}

// The lists become these: the saved one written first when it changes, then both taken at once (the receive task)
static bool apply(const list_t *now, const list_t *saved)
{
    if ((memcmp(saved, &lists[true], sizeof(*saved)) != 0) &&
        !custom_data_write(CUSTOM_DATA_TYPE_P25_LOCKOUTS, (const uint8_t *)saved, sizeof(*saved))) {
        return false;
    }
    taskENTER_CRITICAL();
    lists[false] = *now;
    lists[true] = *saved;
    taskEXIT_CRITICAL();
    return true;
}

void p25_lockouts_load(void)
{
    uint32_t length = 0;

    memset(lists, 0, sizeof(lists));
    if (!custom_data_find(CUSTOM_DATA_TYPE_P25_LOCKOUTS, &length) || (length != sizeof(list_t)) ||
        !custom_data_read(CUSTOM_DATA_TYPE_P25_LOCKOUTS, (uint8_t *)&lists[true], sizeof(list_t)) ||
        (lists[true].count > P25_LOCKOUTS_MAX)) {
        memset(&lists[true], 0, sizeof(list_t)); // none saved, or not readable: none
    }
}

bool p25_lockouts_has(uint16_t tg)
{
    bool has;

    taskENTER_CRITICAL();
    has = (tg != 0) && ((find(&lists[false], tg) >= 0) || (find(&lists[true], tg) >= 0));
    taskEXIT_CRITICAL();
    return has;
}

bool p25_lockouts_add(uint16_t tg, bool saved)
{
    list_t next[2] = {lists[false], lists[true]};
    int at = find(&next[!saved], tg);

    if (tg == 0) {
        return false;
    }
    if (find(&next[saved], tg) >= 0) {
        return true;
    }
    if (next[saved].count >= P25_LOCKOUTS_MAX) {
        return false;
    }
    next[saved].tg[next[saved].count++] = tg;
    if (at >= 0) {
        take_out(&next[!saved], at);
    }
    return apply(&next[false], &next[true]);
}

int p25_lockouts_count(bool saved)
{
    return (int)lists[saved].count;
}

uint16_t p25_lockouts_get(bool saved, int index)
{
    return ((index >= 0) && ((uint32_t)index < lists[saved].count)) ? lists[saved].tg[index] : 0;
}

bool p25_lockouts_remove(bool saved, int index)
{
    list_t next[2] = {lists[false], lists[true]};

    if ((index < 0) || ((uint32_t)index >= next[saved].count)) {
        return true;
    }
    take_out(&next[saved], index);
    return apply(&next[false], &next[true]);
}

bool p25_lockouts_clear(void)
{
    static const list_t none;

    return apply(&none, &none);
}
