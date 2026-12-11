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
 * OpenDMR, screen: the value editor of a channel grid tile (the menu key on a tile, channel_grid.c; after Ferrite's
 * value editor). A box framed in the accent colour: the tile's number and name, whose it is (the channel or the VFO),
 * the value large between arrows, the values before and after it with the current one marked; under the box the next
 * tiles of the grid. The knob or LEFT / RIGHT change the value at once, the menu key keeps it, the back key puts back
 * the value it had when the editor opened (held: home, kept). Written as the grid's changes are (channel_details.c).
 */

#include <stdio.h>
#include <string.h>
#include "widgets.h"
#include "draw.h"
#include "fonts.h"
#include "paint.h"
#include "text.h"
#include "list_screen.h"
#include "channel_details.h"
#include "channel_value.h"

#define ITEMS_MAX   48
#define LABEL_SIZE  32
#define VALUE_SIZE  64
#define BOX_X       6
#define BOX_Y       36
#define BOX_W       228
#define BOX_H       188
#define LIST_ROWS   5  // the values around the current one
#define LIST_ROW_H  20
#define LIST_W      160
#define LIST_TINT   36 // of 256: the current value's face toward the accent colour
#define NEXT_ROWS   2  // the next tiles under the box
#define ARROW       7  // the arrows' half height

static uint8_t items[ITEMS_MAX];

// The tile's item (the screen's state), its place among the grid's tiles and how many there are
static int item(void)
{
    return (int)*ui_state();
}

static int place(int *count)
{
    *count = channel_details_grid_items(items, ITEMS_MAX);
    for (int i = 0; i < *count; i++) {
        if (items[i] == item()) {
            return i;
        }
    }
    return 0;
}

static void enter(void *arg)
{
    if (arg) {
        *ui_state() = (int32_t)(uintptr_t)arg - 1;
    }
    channel_details_open();
    if (arg) {
        channel_details_mark(); // what the back key puts back
    }
}

static void leave(void)
{
    channel_details_close();
}

static bool handle(const ui_event_t *ev)
{
    if (ev->type == UI_EVENT_ROTARY) {
        for (int n = 0; n < ((ev->steps < 0) ? -ev->steps : ev->steps); n++) {
            channel_details_change(item(), (ev->steps > 0) ? 1 : -1);
        }
        return true;
    }
    if ((ev->type == UI_EVENT_KEY_PRESS) || (ev->type == UI_EVENT_KEY_REPEAT)) {
        if ((ev->key == UI_KEY_LEFT) || (ev->key == UI_KEY_RIGHT)) {
            channel_details_change(item(), (ev->key == UI_KEY_RIGHT) ? 1 : -1);
            return true;
        }
        if ((ev->key == UI_KEY_GREEN) && (ev->type == UI_EVENT_KEY_PRESS)) { // kept
            ui_pop();
            return false;
        }
    }
    if ((ev->type == UI_EVENT_KEY_RELEASE) && (ev->key == UI_KEY_RED) && !ev->long_press) { // undo
        channel_details_back_to_mark();
        ui_pop();
        return false;
    }
    list_handle_back(ev); // held: home, kept
    return false;
}

// An arrow pointing left or right, its tip at x, centred on cy
static void draw_arrow(int32_t x, int32_t cy, bool left, theme_colour_t colour)
{
    for (int32_t d = 0; d <= ARROW; d++) {
        int32_t column = left ? (x + d) : (x - d);

        draw_fill_rect(column, cy - d, 1, (2 * d) + 1, colour);
    }
}

// The value large: the digits' font when it fits, else smaller ones
static const font_t *value_font(const char *value)
{
    static const font_t *const fonts[] = {&font_roboto44_bold, &font_roboto32_bold, &font_roboto24_bold};

    for (size_t i = 0; i < (sizeof(fonts) / sizeof(fonts[0])); i++) {
        if (font_text_width(fonts[i], value) <= (BOX_W - 80)) {
            return fonts[i];
        }
    }
    return &font_roboto17_bold;
}

static void draw_box(int index, const char *label, const char *value)
{
    char title[LABEL_SIZE];
    char frequency[LABEL_SIZE];
    char mode[LABEL_SIZE];
    char heading[LABEL_SIZE + 8];
    uint16_t background = theme_colour(THEME_COLOUR_BACKGROUND);
    uint16_t accent = theme_colour(THEME_COLOUR_ACCENT);

    channel_details_heading(title, sizeof(title), frequency, sizeof(frequency), mode, sizeof(mode));
    if (fb_window_rows(BOX_Y, BOX_Y + BOX_H)) {
        paint_round_rect(BOX_X, BOX_Y, BOX_W, BOX_H, WIDGET_CORNER, accent, FB_ALPHA_OPAQUE);
        paint_round_rect(BOX_X + 1, BOX_Y + 1, BOX_W - 2, BOX_H - 2, WIDGET_CORNER - 1, background, FB_ALPHA_OPAQUE);
    }
    // the heading: the tile's number and name bold, whose it is on the right
    snprintf(heading, sizeof(heading), "%d  %s", (int)list_row_number(index), label);
    int32_t title_w = font_text_width(&font_roboto17, title);

    draw_text(BOX_X + BOX_W - 8, BOX_Y + 6, title, &font_roboto17, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_DIM);
    draw_text_fitted(BOX_X + 8, BOX_Y + 6, heading, &font_roboto17_bold, BOX_W - 24 - title_w, THEME_COLOUR_TEXT);

    // the value large between the arrows
    const font_t *font = value_font(value);
    int32_t width = font_text_width(font, value);
    int32_t value_top = BOX_Y + 30;
    int32_t cy = value_top + (font_roboto44_bold.line_height / 2);
    int32_t arrows = (width / 2) + 16;

    draw_text(FB_WIDTH / 2, value_top + ((font_roboto44_bold.line_height - font->line_height) / 2), value, font,
              FONT_ALIGN_CENTER, THEME_COLOUR_TEXT);
    draw_arrow((FB_WIDTH / 2) - arrows - ARROW, cy, true, THEME_COLOUR_TEXT_DIM);
    draw_arrow((FB_WIDTH / 2) + arrows + ARROW, cy, false, THEME_COLOUR_TEXT_DIM);

    // the values around it: up to two before and two after (none past the ends)
    int32_t list_y = BOX_Y + BOX_H - 6 - (LIST_ROWS * LIST_ROW_H);
    int32_t list_x = (FB_WIDTH - LIST_W) / 2;
    char around[VALUE_SIZE];
    char previous[VALUE_SIZE];

    for (int side = -1; side <= 1; side += 2) {
        snprintf(previous, sizeof(previous), "%s", value);
        for (int k = 1; k <= (LIST_ROWS / 2); k++) {
            channel_details_preview(item(), side * k, around, sizeof(around));
            if (strcmp(around, previous) == 0) {
                break; // the end of the values
            }
            snprintf(previous, sizeof(previous), "%s", around);
            draw_text(FB_WIDTH / 2, list_y + ((LIST_ROWS / 2) + (side * k)) * LIST_ROW_H + 1, around, &font_roboto17,
                      FONT_ALIGN_CENTER, THEME_COLOUR_TEXT_DIM);
        }
    }
    int32_t current_y = list_y + ((LIST_ROWS / 2) * LIST_ROW_H);

    if (fb_window_rows(current_y, current_y + LIST_ROW_H)) {
        paint_round_rect(list_x, current_y, LIST_W, LIST_ROW_H, WIDGET_CORNER, accent, FB_ALPHA_OPAQUE);
        paint_round_rect(list_x + 1, current_y + 1, LIST_W - 2, LIST_ROW_H - 2, WIDGET_CORNER - 1,
                         paint_mix(background, accent, LIST_TINT), FB_ALPHA_OPAQUE);
    }
    draw_text(FB_WIDTH / 2, current_y + 1, value, &font_roboto17_bold, FONT_ALIGN_CENTER, THEME_COLOUR_ACCENT);
}

static void draw(void)
{
    int count;
    int index = place(&count);
    char label[LABEL_SIZE];
    char value[VALUE_SIZE];
    char position[16];

    channel_details_format(item(), label, sizeof(label), value, sizeof(value));
    snprintf(position, sizeof(position), "%d/%d", index + 1, count);
    bars_draw_title(label, position);
    draw_box(index, label, value);

    // the next tiles under the box
    for (int k = 0; k < NEXT_ROWS; k++) {
        int next = index + 1 + k;

        if (next >= count) {
            break;
        }
        char next_label[LABEL_SIZE];
        char next_value[VALUE_SIZE];

        channel_details_format(items[next], next_label, sizeof(next_label), next_value, sizeof(next_value));

        list_view_row_t row = {
            .icon = ICONS_COUNT,
            .name = next_label,
            .value = next_value,
            .is_bool = channel_details_is_bool(items[next]),
            .number = list_row_number(next),
        };

        list_view_draw_row_at(BOX_Y + BOX_H + 2 + (k * LIST_VIEW_ROW_HEIGHT), &row, k < (NEXT_ROWS - 1));
    }

    bars_hint_t knob = {BARS_KEY_KNOB, text(TEXT_UI_CHANGE)};
    bars_hint_t ok = {BARS_KEY_MENU, text(TEXT_UI_OK)};
    bars_hint_t undo = {BARS_KEY_BACK, text(TEXT_UI_UNDO)};

    bars_draw_hints(&ok, &knob, &undo);
}

const ui_screen_t channel_value_screen = {
    .enter = enter,
    .leave = leave,
    .handle = handle,
    .draw = draw,
};
