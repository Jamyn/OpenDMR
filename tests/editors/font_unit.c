// The real fonts (src/graphics/font.c) in this unit, with every text drawn also written down with its place: the
// tests read the screen from that list (harness.c screen_x()), the pixels still go to the frame buffer.
#define font_draw_text real_font_draw_text
#include "font.c"
#undef font_draw_text

#include "harness.h"
#include "ui.h"

shown_t shown[SHOWN_MAX];
int shown_count;

int32_t font_draw_text(int32_t x, int32_t y, const char *text, const font_t *font, font_align_t align, uint16_t colour);

// ui.c draws a frame once to hash it, then again per window of what changed (framebuffer.h): the first draw has every
// text; a text drawn again at the same place in the same frame is the same text, written down once
static bool drawn_this_frame(int32_t x, int32_t y, const char *text)
{
    static uint32_t frame;
    static int first; // shown[] from here: this frame's

    if ((frame != ui_frame()) || (first > shown_count)) {
        frame = ui_frame();
        first = shown_count;
    }
    for (int i = first; i < shown_count; i++) {
        if ((shown[i].x == x) && (shown[i].y == y) && (strncmp(shown[i].text, text, sizeof(shown[i].text) - 1) == 0)) {
            return true;
        }
    }
    return false;
}

static uint16_t colour_next; // font_draw_text()'s colour for shown_add()
static int32_t width_next;

void shown_add(int32_t x, int32_t y, const char *text, font_align_t align)
{
    if ((shown_count < SHOWN_MAX) && !drawn_this_frame(x, y, text)) {
        shown_t *s = &shown[shown_count++];

        s->x = x;
        s->y = y;
        s->align = align;
        s->colour = colour_next;
        s->width = width_next;
        snprintf(s->text, sizeof(s->text), "%s", text);
    }
    colour_next = 0;
    width_next = 0;
}

int32_t font_draw_text(int32_t x, int32_t y, const char *text, const font_t *font, font_align_t align, uint16_t colour)
{
    colour_next = colour;
    width_next = font_text_width(font, text);
    shown_add(x, y, text, align);
    return real_font_draw_text(x, y, text, font, align, colour);
}
