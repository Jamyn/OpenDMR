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
 * Host test of src/ui/widgets/layout_fit.c (tests/firmware/test_layout_fit.py): the channel and VFO screens' cases of
 * the design note (ai repo OpenDM32/notes/auto_layout.html, A - G), the heights its simulation gave.
 */

#include <stdio.h>
#include <string.h>

#include "layout_fit.c"

static int failures, checks;
#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(cond)) {                                                                                                 \
            failures++;                                                                                                \
            printf("  FAIL: ");                                                                                        \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

enum {
    ZONE,
    NAME,
    RX,
    TX,
    CHIPS,
    RECENT1,
    RECENT2,
    CHANNEL_ITEMS
};

static void one(layout_item_t *it, uint8_t size, int16_t min, int16_t pref)
{
    memset(it, 0, sizeof(*it));
    it->levels = 1;
    it->size[0] = size;
    it->min[0] = min;
    it->pref[0] = pref;
    it->importance = 1;
}

static void add(layout_item_t *it, uint8_t size, int16_t min, int16_t pref)
{
    it->size[it->levels] = size;
    it->min[it->levels] = min;
    it->pref[it->levels] = pref;
    it->levels++;
}

// The channel screen (y 38 - 250) as channel_panel.c fills it
static void channel(layout_item_t *items, int recent, int chip_lines)
{
    one(&items[ZONE], 17, 24, 24);
    items[ZONE].drop = 3;
    one(&items[NAME], 32, 42, 48);
    add(&items[NAME], 24, 33, 33);
    items[NAME].weight = 1;
    items[NAME].importance = 2;
    for (int i = RX; i <= TX; i++) {
        one(&items[i], 30, 38, 52);
        add(&items[i], 20, 30, 30);
        items[i].weight = 2;
        items[i].group = 1;
    }
    one(&items[CHIPS], 17, (int16_t)(32 + (28 * (chip_lines - 1))), (int16_t)(32 + (28 * (chip_lines - 1))));
    one(&items[RECENT1], 17, 22, 22);
    items[RECENT1].drop = 2;
    items[RECENT1].removed = (recent < 1);
    one(&items[RECENT2], 17, 22, 22);
    items[RECENT2].drop = 1;
    items[RECENT2].removed = (recent < 2);
    layout_fit(items, CHANNEL_ITEMS, 38, 250);
}

static void expect(const char *name, const layout_item_t *items, int item, int level, int height)
{
    CHECK(layout_item_shown(&items[item]) && (items[item].level == level) && (items[item].height == height),
          "%s item %d: level %d height %d shown %d, expected level %d height %d", name, item, items[item].level,
          items[item].height, layout_item_shown(&items[item]), level, height);
}

static void expect_out(const char *name, const layout_item_t *items, int item)
{
    CHECK(!layout_item_shown(&items[item]) && (items[item].height == 0), "%s item %d: shown, height %d", name, item,
          items[item].height);
}

static void stacked(const char *name, const layout_item_t *items, int count, int top, int bottom)
{
    int y = top;

    for (int i = 0; i < count; i++) {
        CHECK(items[i].y == y, "%s item %d: y %d, expected %d", name, i, items[i].y, y);
        y += items[i].height;
    }
    CHECK(y <= bottom, "%s: ends at %d, past %d", name, y, bottom);
}

int main(void)
{
    layout_item_t c[CHANNEL_ITEMS];

    // A: no recent callers, one line of chips: today's (name 32 on 48, RX / TX tall 52, 4 left)
    channel(c, 0, 1);
    expect("A", c, NAME, 0, 48);
    expect("A", c, RX, 0, 52);
    expect("A", c, TX, 0, 52);
    expect("A", c, CHIPS, 0, 32);
    stacked("A", c, CHANNEL_ITEMS, 38, 250);
    CHECK(c[CHIPS].y + c[CHIPS].height == 246, "A: ends at %d", c[CHIPS].y + c[CHIPS].height);

    // B: #551, two lines of chips: still name 32 and RX / TX tall, lower
    channel(c, 0, 2);
    expect("B", c, NAME, 0, 44);
    expect("B", c, RX, 0, 42);
    expect("B", c, TX, 0, 42);
    expect("B", c, CHIPS, 0, 60);
    stacked("B", c, CHANNEL_ITEMS, 38, 250);

    // C: two recent callers, one line: today's (RX / TX slim, name 32 on 48)
    channel(c, 2, 1);
    expect("C", c, NAME, 0, 48);
    expect("C", c, RX, 1, 30);
    expect("C", c, TX, 1, 30);
    expect("C", c, RECENT1, 0, 22);
    expect("C", c, RECENT2, 0, 22);
    stacked("C", c, CHANNEL_ITEMS, 38, 250);

    // D: two recent callers, two lines: the second caller left out, name 32, slim
    channel(c, 2, 2);
    expect("D", c, NAME, 0, 46);
    expect("D", c, RX, 1, 30);
    expect("D", c, CHIPS, 0, 60);
    expect("D", c, RECENT1, 0, 22);
    expect_out("D", c, RECENT2);
    stacked("D", c, CHANNEL_ITEMS, 38, 250);

    // E: three lines: both callers out, name 24
    channel(c, 2, 3);
    expect("E", c, NAME, 1, 33);
    expect("E", c, RX, 1, 30);
    expect("E", c, CHIPS, 0, 88);
    expect_out("E", c, RECENT1);
    expect_out("E", c, RECENT2);
    expect("E", c, ZONE, 0, 24);
    stacked("E", c, CHANNEL_ITEMS, 38, 250);

    // The frequencies hidden (an option): the name takes the room, with 44 px when it fits
    channel(c, 0, 1);
    one(&c[NAME], 44, 56, 999);
    add(&c[NAME], 32, 42, 999);
    add(&c[NAME], 24, 33, 999);
    c[NAME].weight = 1;
    c[NAME].importance = 2;
    c[RX].removed = c[TX].removed = true;
    layout_fit(c, CHANNEL_ITEMS, 38, 250);
    expect("hidden", c, NAME, 0, 212 - 24 - 32);
    stacked("hidden", c, CHANNEL_ITEMS, 38, 250);

    // F, G: the VFO screen (header 22, RX / TX 62 + 70, chips at 192): two lines fit below
    enum {
        HEADER,
        VRX,
        VTX,
        VCHIPS,
        VFO_ITEMS
    };
    layout_item_t v[VFO_ITEMS];

    for (int lines = 1; lines <= 2; lines++) {
        one(&v[HEADER], 17, 22, 22);
        one(&v[VRX], 40, 62, 62);
        one(&v[VTX], 40, 70, 70);
        one(&v[VCHIPS], 17, (int16_t)(24 + (28 * (lines - 1))), (int16_t)(24 + (28 * (lines - 1))));
        layout_fit(v, VFO_ITEMS, 38, 250);
        CHECK((v[VRX].y == 60) && (v[VTX].y == 122) && (v[VCHIPS].y == 192), "VFO %d lines: RX %d TX %d chips %d",
              lines, v[VRX].y, v[VTX].y, v[VCHIPS].y);
        stacked("VFO", v, VFO_ITEMS, 38, 250);
    }

    printf("%d checks, %d failures\n", checks, failures);
    return (failures == 0) ? 0 : 1;
}
