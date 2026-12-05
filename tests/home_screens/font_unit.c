// src/graphics/font.c with its font_draw_text() logged: the texts of each frame, to check what the screens show.
#include <stdio.h>
#include <string.h>
#define font_draw_text font_draw_text_real
#include "../../src/graphics/font.c"
#undef font_draw_text
#include "home_fakes.h"

shown_t shown[SHOWN_MAX];
int shown_count;
int frames;
static shown_t drawing[SHOWN_MAX];
static int drawing_count;

// ui.c draws a frame once to hash it, then again per window of what changed (framebuffer.h): the first draw has every
// text; a text drawn again at the same place is the same text, once
static bool drawing_has(int32_t x, int32_t y, const char *text)
{
    for (int i = 0; i < drawing_count; i++) {
        if ((drawing[i].x == x) && (drawing[i].y == y) &&
            (strncmp(drawing[i].text, text, sizeof(drawing[i].text) - 1) == 0)) {
            return true;
        }
    }
    return false;
}

// A frame drawn whole (ui_unit.c check_whole()): each text of its hashing pass must be drawn again in a window, else
// a widget skips it in the windows and the LCD never shows it
static bool whole;
static shown_t hashed[SHOWN_MAX], painted[SHOWN_MAX];
static int hashed_count, painted_count;

static bool listed(const shown_t *list, int count, int32_t x, int32_t y, const char *text)
{
    for (int i = 0; i < count; i++) {
        if ((list[i].x == x) && (list[i].y == y) && (strncmp(list[i].text, text, sizeof(list[i].text) - 1) == 0)) {
            return true;
        }
    }
    return false;
}

static void whole_note(int32_t x, int32_t y, const char *text)
{
    shown_t *list = fb_hashing() ? hashed : painted;
    int *count = fb_hashing() ? &hashed_count : &painted_count;

    if ((*count < SHOWN_MAX) && !listed(list, *count, x, y, text)) {
        list[*count].x = x;
        list[*count].y = y;
        snprintf(list[*count].text, sizeof(list[*count].text), "%s", text);
        (*count)++;
    }
}

void shown_whole_begin(void)
{
    whole = true;
    hashed_count = painted_count = 0;
}

int shown_whole_end(void)
{
    static bool told; // the first one only
    int missing = 0;

    whole = false;
    for (int i = 0; i < hashed_count; i++) {
        if (!listed(painted, painted_count, hashed[i].x, hashed[i].y, hashed[i].text)) {
            if ((missing++ == 0) && !told) {
                told = true;
                printf("\"%s\" at %d,%d hashed but drawn in no window\n", hashed[i].text, (int)hashed[i].x,
                       (int)hashed[i].y);
            }
        }
    }
    return missing;
}

int32_t font_draw_text(int32_t x, int32_t y, const char *text, const font_t *font, font_align_t align, uint16_t colour)
{
    int32_t end = font_draw_text_real(x, y, text, font, align, colour);

    if (whole && (y < FB_HEIGHT) && (y + font->line_height > 0)) {
        whole_note(x, y, text);
    }

    if ((drawing_count < SHOWN_MAX) && !drawing_has(x, y, text)) {
        drawing[drawing_count].x = x;
        drawing[drawing_count].y = y;
        drawing[drawing_count].end = end;
        drawing[drawing_count].bottom = y + font->line_height;
        snprintf(drawing[drawing_count].text, sizeof(drawing[drawing_count].text), "%s", text);
        drawing_count++;
    }
    return end;
}

// the end of a frame (ui_unit.c, after draw())
void shown_frame_done(void)
{
    memcpy(shown, drawing, sizeof(shown));
    shown_count = drawing_count;
    drawing_count = 0;
    frames++;
}

const shown_t *shown_find(const char *text)
{
    for (int i = 0; i < shown_count; i++) {
        if (strcmp(shown[i].text, text) == 0) {
            return &shown[i];
        }
    }
    return NULL;
}

bool shown_contains(const char *part)
{
    for (int i = 0; i < shown_count; i++) {
        if (strstr(shown[i].text, part)) {
            return true;
        }
    }
    return false;
}

void shown_row(int32_t y, char *out, size_t size)
{
    int32_t last = -100000;

    out[0] = '\0';
    for (;;) { // left to right: the next x after the last one taken
        int next = -1;

        for (int i = 0; i < shown_count; i++) {
            if ((shown[i].y == y) && (shown[i].x > last) && ((next < 0) || (shown[i].x < shown[next].x))) {
                next = i;
            }
        }
        if (next < 0) {
            return;
        }
        last = shown[next].x;
        strncat(out, shown[next].text, size - strlen(out) - 1);
    }
}

// The text drawn on from at's end, on rows of its own
static const shown_t *shown_next(const shown_t *at)
{
    for (int i = 0; i < shown_count; i++) {
        if ((shown[i].x == at->end) && (shown[i].y < at->bottom) && (shown[i].bottom > at->y) && (&shown[i] != at)) {
            return &shown[i];
        }
    }
    return NULL;
}

void shown_run(const shown_t *first, char *out, size_t size)
{
    out[0] = '\0';
    for (const shown_t *at = first; at; at = shown_next(at)) {
        strncat(out, at->text, size - strlen(out) - 1);
    }
}

bool shown_joined(const char *text)
{
    for (int i = 0; i < shown_count; i++) {
        size_t length = 0;

        for (const shown_t *at = &shown[i]; at && (strncmp(&text[length], at->text, strlen(at->text)) == 0);
             at = shown_next(at)) {
            length += strlen(at->text);
            if (text[length] == '\0') {
                return true;
            }
        }
    }
    return false;
}
