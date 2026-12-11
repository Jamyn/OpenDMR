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
 * OpenDMR, screen: the channel grid (the menu key held on the channel or VFO screen): the home screen made editable.
 * The name over the receive and transmit frequencies on cards, then the channel's (or VFO's) usual settings as
 * tiles, GRID_VIEW_COLUMNS a row, the rows scrolling. The arrows move between the cards and the tiles, the knob
 * changes the one selected (in use at once, written when the screen is left: channel_details.c, which it shares).
 * After them the radio's settings that go with it and the actions (channel_actions.c: were the quick menus). On a
 * tile the menu key opens its value editor (channel_value.c), on an action's (a chevron) does it (asking first when it
 * overwrites a channel); on a frequency card it, or a digit, starts typing the frequency. The back key goes back
 * (held: home). Only the tiles of use now (the channel's mode).
 */

#include <stdio.h>
#include <string.h>
#include "widgets.h"
#include "text.h"
#include "fonts.h"
#include "draw.h"
#include "paint.h"
#include "list_screen.h"
#include "codeplug.h"
#include "channel_details.h"
#include "channel_actions.h"
#include "channel_grid.h"
#include "channel_value.h"

#define CARDS      2 // RX and TX: the first two items, the tiles after them
#define ITEMS_MAX  (CARDS + 48)
#define LABEL_SIZE 32
#define VALUE_SIZE 64
#define NAME_Y     (WIDGET_STATUS_BAR_HEIGHT + 4)
#define GRID_TOP   66
#define PAD        4
#define TAG_PAD    5

// The frequencies a size under the channel screen's: "462.662" 22 px, "50" 17 px
static const freq_style_t FREQ_STYLE_GRID = {&font_saira22_semibold, &font_saira17_semibold, 2};

static int first_row; // the first row shown
static int confirming; // an action asking first (channel_actions_run()), 0: none
static uint8_t items[ITEMS_MAX]; // CHANNEL_DETAILS_RX, CHANNEL_DETAILS_TX, then the tiles

typedef struct {
    int row;
    int column;
    int span;
} place_t;

// The cards and the tiles for the channel as it is now (a mode change changes the tiles); returns how many
static int load_items(void)
{
    items[0] = CHANNEL_DETAILS_RX;
    items[1] = CHANNEL_DETAILS_TX;
    return CARDS + channel_details_grid_items(items + CARDS, ITEMS_MAX - CARDS);
}

// RX and TX a row each, the whole width; the tiles GRID_VIEW_COLUMNS a row under them
static place_t place_of(int index)
{
    int tile = index - CARDS;

    if (tile < 0) {
        return (place_t){index, 0, GRID_VIEW_COLUMNS};
    }
    return (place_t){CARDS + (tile / GRID_VIEW_COLUMNS), tile % GRID_VIEW_COLUMNS, 1};
}

static int rows_of(int count)
{
    return place_of(count - 1).row + 1;
}

// The selected item: the screen's state keeps it, found again when the tiles change
static int selected_index(int count)
{
    for (int i = 0; i < count; i++) {
        if (items[i] == (uint8_t)*ui_state()) {
            return i;
        }
    }
    return CARDS; // the first tile
}

static void select_index(int index)
{
    *ui_state() = items[index];
}

static void enter(void *arg)
{
    confirming = 0;
    channel_details_open();
    if (arg || (*ui_state() == 0)) {
        first_row = 0;
        if (load_items() > CARDS) {
            select_index(CARDS);
        }
    }
}

static void leave(void)
{
    channel_details_close();
}

// The item at row and column (one over it when it spans), or the row's last when the row is short; -1: none there
static int item_at(int count, int row, int column)
{
    int last = -1;

    for (int i = 0; i < count; i++) {
        place_t place = place_of(i);

        if (place.row != row) {
            continue;
        }
        if ((column >= place.column) && (column < (place.column + place.span))) {
            return i;
        }
        if ((last < 0) || (place.column > place_of(last).column)) {
            last = i;
        }
    }
    return last;
}

// LEFT / RIGHT: the item before or after as they are read (row by row), wrapping. UP / DOWN: the row up or down in
// the same column, wrapping
static int move(int index, int count, uint8_t key)
{
    place_t place = place_of(index);
    int rows = rows_of(count);
    int row = place.row;
    int column = place.column;

    switch (key) {
        case UI_KEY_LEFT:
        case UI_KEY_RIGHT: { // the next column, onto the next row after the last; the columns a card spans skipped
            int cells = rows * GRID_VIEW_COLUMNS;
            int at = (row * GRID_VIEW_COLUMNS) + column;

            for (int n = 1; n < cells; n++) {
                int next = (at + ((key == UI_KEY_RIGHT) ? n : (cells - n))) % cells;
                int found = item_at(count, next / GRID_VIEW_COLUMNS, next % GRID_VIEW_COLUMNS);

                if ((found >= 0) && (found != index) && (place_of(found).column == (next % GRID_VIEW_COLUMNS))) {
                    return found;
                }
            }
            return index;
        }
        case UI_KEY_UP:
            row = (row + rows - 1) % rows;
            break;
        case UI_KEY_DOWN:
            row = (row + 1) % rows;
            break;
        default:
            return index;
    }
    int found = item_at(count, row, column);

    return (found >= 0) ? found : index;
}

static bool handle(const ui_event_t *ev)
{
    int count = load_items();
    int index = selected_index(count);
    bool card = (index < CARDS);
    bool tx = (index == 1);

    if (confirming) { // yes: the menu key; no: the back key
        if ((ev->type == UI_EVENT_KEY_PRESS) && (ev->key == UI_KEY_GREEN)) {
            int item = confirming;

            confirming = 0;
            (void)channel_actions_run(item, true);
            return false;
        }
        if ((ev->type == UI_EVENT_KEY_RELEASE) && (ev->key == UI_KEY_RED)) {
            confirming = 0;
        }
        return true;
    }
    if (card && channel_details_frequency_key(tx, ev)) {
        return true;
    }
    if (card && (channel_details_frequency_entry(tx) != NULL)) {
        return true; // typing: nothing else
    }
    if (ev->type == UI_EVENT_ROTARY) {
        for (int n = 0; n < ((ev->steps < 0) ? -ev->steps : ev->steps); n++) {
            if (card) {
                channel_details_step_frequency(tx, (ev->steps > 0) ? 1 : -1);
            } else {
                channel_details_change(items[index], (ev->steps > 0) ? 1 : -1);
            }
        }
        return true;
    }
    if ((ev->type == UI_EVENT_KEY_PRESS) || (ev->type == UI_EVENT_KEY_REPEAT)) {
        if ((ev->key == UI_KEY_LEFT) || (ev->key == UI_KEY_RIGHT) || (ev->key == UI_KEY_UP) ||
            (ev->key == UI_KEY_DOWN)) {
            select_index(move(index, count, ev->key));
            return true;
        }
        if ((ev->key == UI_KEY_GREEN) && (ev->type == UI_EVENT_KEY_PRESS) && !card) {
            if (!channel_actions_is_action(items[index])) {
                ui_push(&channel_value_screen, (void *)(uintptr_t)(items[index] + 1));
            } else if (!channel_actions_run(items[index], false)) {
                confirming = items[index]; // it asks first
                return true;
            }
            return false;
        }
    }
    list_handle_back(ev);
    return false;
}

// The name, the mode after it (dim), the "Edit" tag on the right: the home screen being edited
static void draw_name(void)
{
    const font_t *name_font = &font_roboto24_bold;
    const font_t *tag_font = &font_roboto17;
    const char *tag = text(TEXT_UI_EDIT);
    int32_t tag_w = font_text_width(tag_font, tag) + (2 * TAG_PAD);
    int32_t tag_h = tag_font->line_height + 2;
    int32_t tag_x = GRID_VIEW_LEFT + GRID_VIEW_WIDTH - tag_w;
    int32_t tag_y = GRID_TOP - 4 - tag_h;
    char title[LABEL_SIZE];
    char frequency[LABEL_SIZE];
    char mode[LABEL_SIZE];

    if (!fb_window_rows(NAME_Y, GRID_TOP)) {
        return;
    }
    channel_details_heading(title, sizeof(title), frequency, sizeof(frequency), mode, sizeof(mode));
    int32_t room = tag_x - 8 - (GRID_VIEW_LEFT + 3);
    int32_t name_w = font_text_width(name_font, title);
    int32_t mode_x = GRID_VIEW_LEFT + 3 + ((name_w < room) ? name_w : room) + 8;

    draw_text_fitted(GRID_VIEW_LEFT + 3, NAME_Y, title, name_font, room, THEME_COLOUR_TEXT);

    if ((mode_x + font_text_width(&font_roboto17, mode)) < (tag_x - 6)) {
        draw_text(mode_x, NAME_Y + name_font->ascent - font_roboto17.ascent, mode, &font_roboto17, FONT_ALIGN_LEFT,
                  THEME_COLOUR_TEXT_DIM);
    }
    paint_round_rect(tag_x, tag_y, tag_w, tag_h, WIDGET_CORNER, theme_colour(THEME_COLOUR_ACCENT), FB_ALPHA_OPAQUE);
    paint_round_rect(tag_x + 1, tag_y + 1, tag_w - 2, tag_h - 2, WIDGET_CORNER - 1,
                     theme_colour(THEME_COLOUR_BACKGROUND), FB_ALPHA_OPAQUE);
    draw_text(tag_x + TAG_PAD, tag_y + 1, tag, tag_font, FONT_ALIGN_LEFT, THEME_COLOUR_ACCENT);
}

// A frequency card, a tile the grid's width: the colour edge, "RX" / "TX" as a tile's label, "MHz" or TX's offset on
// the right of it, the frequency under it in the channel screen's digits a size smaller (being typed: the digits so far)
static void draw_frequency(int32_t x, int32_t y, int32_t w, bool tx, bool selected)
{
    const freq_style_t *style = &FREQ_STYLE_GRID;
    const font_t *label_font = &font_roboto17; // as Chinese (17 px, the smallest)
    const digit_entry_t *entry = channel_details_frequency_entry(tx);
    const int32_t h = GRID_VIEW_TILE_HEIGHT;
    theme_colour_t colour = tx ? THEME_COLOUR_TX : THEME_COLOUR_RX;
    int32_t inset = selected ? 2 : 1; // inside the frame
    int32_t in_x = x + CARD_EDGE + 2;
    int32_t baseline = y + h - PAD - 3;
    char frequency[LABEL_SIZE];
    char offset[LABEL_SIZE];

    if (!fb_window_rows(y, y + h)) {
        return;
    }
    channel_details_frequency(tx, frequency, sizeof(frequency), offset, sizeof(offset));
    grid_view_draw_box(x, y, w, h, selected);
    paint_round_rect_cols(x + inset, y + inset, w - (2 * inset), h - (2 * inset), WIDGET_CORNER - 1,
                          theme_colour(colour), FB_ALPHA_OPAQUE, 0, x + inset + CARD_EDGE - 2);
    draw_text(in_x, y + PAD, text(tx ? TEXT_UI_TX : TEXT_UI_RX), label_font, FONT_ALIGN_LEFT,
              selected ? THEME_COLOUR_ACCENT : colour);
    draw_text(x + w - PAD - 2, y + PAD, (offset[0] != '\0') ? offset : "MHz", label_font, FONT_ALIGN_RIGHT,
              THEME_COLOUR_TEXT_DIM);
    if (entry) {
        (void)digit_entry_draw_freq(entry, in_x, baseline - style->large->ascent, style);
    } else {
        (void)freq_text_draw(in_x, baseline - style->large->ascent, frequency, style, THEME_COLOUR_TEXT);
    }
}

// An action asking first: what it does, yes / no on the keys
static void draw_confirm(void)
{
    char label[LABEL_SIZE];
    char value[VALUE_SIZE];

    channel_details_format(confirming, label, sizeof(label), value, sizeof(value));
    bars_draw_title(label, NULL);
    list_view_draw_text(channel_actions_confirm_text(confirming), text(TEXT_PLEASE_CONFIRM), THEME_COLOUR_TEXT);
    bars_draw_keys(text(TEXT_YES), text(TEXT_NO));
}

static void draw(void)
{
    if (confirming) {
        draw_confirm();
        return;
    }
    int count = load_items();
    int index = selected_index(count);
    int rows = rows_of(count);
    int first = grid_view_first_row(first_row, place_of(index).row, rows);

    first_row = first;
    bars_status_t status = {0};
    bool typing = (index < CARDS) && (channel_details_frequency_entry(index == 1) != NULL);

    bars_draw_status(&status);
    draw_name();

    for (int i = 0; i < count; i++) {
        place_t place = place_of(i);
        int32_t x;
        int32_t y;
        int32_t w;

        if ((place.row < first) || (place.row >= (first + GRID_VIEW_ROWS))) {
            continue;
        }
        grid_view_place(GRID_TOP, place.row - first, place.column, place.span, &x, &y, &w);
        if (i < CARDS) {
            draw_frequency(x, y, w, (i == 1), (i == index));
            continue;
        }
        char label[LABEL_SIZE];
        char value[VALUE_SIZE];

        channel_details_format(items[i], label, sizeof(label), value, sizeof(value));

        grid_view_cell_t cell = {
            .label = label,
            .value = value,
            .selected = (i == index),
            .is_bool = channel_details_is_bool(items[i]),
            .is_action = channel_actions_is_action(items[i]),
        };

        grid_view_draw_cell(x, y, w, &cell);
    }
    grid_view_draw_scroll(GRID_TOP, first, rows);

    if (typing) {
        bars_hint_t ok = {BARS_KEY_MENU, text(TEXT_UI_OK)};
        bars_hint_t cancel = {BARS_KEY_BACK, text(TEXT_UI_CANCEL)};

        bars_draw_hints(&ok, NULL, &cancel);
        return;
    }
    bars_hint_t arrows = {BARS_KEY_ARROWS, text(TEXT_UI_MOVE)};
    bars_hint_t knob = {BARS_KEY_KNOB, text(TEXT_UI_CHANGE)};
    bars_hint_t details = {BARS_KEY_MENU, text(TEXT_UI_EDIT)};

    bars_draw_hints(&details, &arrows, &knob);
}

const ui_screen_t channel_grid_screen = {
    .enter = enter,
    .leave = leave,
    .handle = handle,
    .draw = draw,
};

bool channel_grid_describe(char *out, size_t size)
{
    int count;
    int index;
    char label[LABEL_SIZE];
    char value[VALUE_SIZE];

    if (ui_top_screen() != &channel_grid_screen) {
        return false;
    }
    count = load_items();
    index = selected_index(count);
    label[0] = '\0';
    value[0] = '\0';
    if (index < CARDS) {
        snprintf(label, sizeof(label), "%s", (index == 1) ? "TX" : "RX");
        channel_details_frequency(index == 1, value, sizeof(value), label + strlen(label),
                                  sizeof(label) - strlen(label));
    } else {
        channel_details_format(items[index], label, sizeof(label), value, sizeof(value));
    }
    snprintf(out, size, "sel=%d\ncount=%d\nrow=%s\nvalue=%s\n", index, count, label, value);
    return true;
}
