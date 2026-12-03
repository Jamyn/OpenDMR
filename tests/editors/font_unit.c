// The real fonts (src/graphics/font.c) in this unit, with every text drawn also written down with its place: the
// tests read the screen from that list (harness.c screen_x()), the pixels still go to the frame buffer.
#define font_draw_text real_font_draw_text
#include "font.c"
#undef font_draw_text

#include "harness.h"

shown_t shown[SHOWN_MAX];
int shown_count;

int32_t font_draw_text(int32_t x, int32_t y, const char *text, const font_t *font, font_align_t align, uint16_t colour);

int32_t font_draw_text(int32_t x, int32_t y, const char *text, const font_t *font, font_align_t align, uint16_t colour)
{
    if (shown_count < SHOWN_MAX) {
        shown_t *s = &shown[shown_count++];

        s->x = x;
        s->y = y;
        s->align = align;
        snprintf(s->text, sizeof(s->text), "%s", text);
    }
    return real_font_draw_text(x, y, text, font, align, colour);
}
