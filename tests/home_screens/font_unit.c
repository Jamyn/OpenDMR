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

int32_t font_draw_text(int32_t x, int32_t y, const char *text, const font_t *font, font_align_t align, uint16_t colour)
{
    if (drawing_count < SHOWN_MAX) {
        drawing[drawing_count].x = x;
        drawing[drawing_count].y = y;
        snprintf(drawing[drawing_count].text, sizeof(drawing[drawing_count].text), "%s", text);
        drawing_count++;
    }
    return font_draw_text_real(x, y, text, font, align, colour);
}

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
