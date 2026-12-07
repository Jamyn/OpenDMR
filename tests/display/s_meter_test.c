/*
 * The S meter's scale and its bar (src/ui/widgets/s_meter.c), on the PC.
 *
 * va3bpf/OpenDMR#42: fair signals from towers 5-10 miles away stayed at S0 and lit nothing; the meter's S1 sat at
 * about -96 dBm (VHF) and -86 dBm (UHF). Expected values from the maintainer on #42 (2026-11-16) and docs/manual.en.md
 * "Receive": S1 at -121 dBm, 6 dB a unit, S9 at -73 dBm, the excess over S9 shown in dB. Fix 98ac674 (PR #52).
 */
#include <stdio.h>
#include <string.h>
#include "draw.h"
#include "fonts.h"
#include "framebuffer.h"
#include "icons.h"
#include "paint.h"
#include "theme.h"
#include "widgets.h"

#define STEPS 13 // the bar's scale: S1 - S9, +10 - +40 dB

// Observe widget output at the drawing boundary.
static int background, scale_labels, bars;
static char primary[16], excess[16];
static int32_t bar_w, bar_lit, bar_over_x;
static int32_t window_top = 0, window_bottom = FB_HEIGHT; // the rows of the window drawn (framebuffer.h)
const font_t font_roboto12, font_roboto14, font_roboto17, font_roboto20, font_roboto22;
void draw_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, theme_colour_t colour)
{
    (void)x, (void)y, (void)w, (void)h;
    background += colour == THEME_COLOUR_BACKGROUND;
}
void draw_text(int32_t x, int32_t y, const char *text, const font_t *font, font_align_t align, theme_colour_t colour)
{
    (void)x, (void)y, (void)font;
    if (align == FONT_ALIGN_CENTER) {
        scale_labels++;
    } else if (colour == THEME_COLOUR_TX) {
        snprintf(excess, sizeof(excess), "%s", text);
    } else {
        snprintf(primary, sizeof(primary), "%s", text);
    }
}
int32_t font_text_width(const font_t *font, const char *text)
{
    (void)font, (void)text;
    return 0;
}
uint16_t theme_colour(theme_colour_t colour)
{
    return (uint16_t)colour;
}
bool theme_dark(void) { return true; }
bool fb_window_rows(int32_t y0, int32_t y1)
{
    return (y0 < window_bottom) && (y1 > window_top);
}
void paint_meter_bar(int32_t x, int32_t y, int32_t w, int32_t h, int32_t lit, int32_t unlit_alpha, int32_t over_x,
                     uint16_t over)
{
    (void)x, (void)y, (void)h, (void)unlit_alpha;
    bars++;
    bar_w = w;
    bar_lit = lit;
    bar_over_x = (over == THEME_COLOUR_TX) ? over_x : -1; // past S9 in the transmit colour
}
// Display options' Classic style (#389): the scale in segments, one paint_fill() each (#386: S1 - S9 in the receive
// colour, over S9 in the transmit colour, the rest unlit)
static bool classic;
static int segments, segments_rx, segments_tx, segments_off;
bool widgets_classic(void) { return classic; }
void paint_fill(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t colour, int32_t alpha)
{
    (void)x, (void)y, (void)w, (void)h, (void)alpha;
    segments++;
    segments_rx += colour == THEME_COLOUR_RX;
    segments_tx += colour == THEME_COLOUR_TX;
    segments_off += colour == THEME_COLOUR_OFF;
}
void paint_meter_column(int32_t x, int32_t y, int32_t w, int32_t h, int32_t lit, int32_t unlit_alpha, int32_t over_h,
                        uint16_t over)
{
    (void)x, (void)y, (void)w, (void)h, (void)lit, (void)unlit_alpha, (void)over_h, (void)over;
}

static int failures;

static void expect(const char *what, int dbm, int got, int want)
{
    if (got != want) {
        printf("FAIL %d dBm: %s is %d, expected %d\n", dbm, what, got, want);
        failures++;
    }
}

static void drawn(s_meter_data_t *m, bool compact)
{
    background = scale_labels = bars = 0;
    primary[0] = excess[0] = '\0';
    bar_w = bar_lit = 0;
    bar_over_x = -1;
    m->active = true;
    m->compact = compact;
    s_meter_draw(10, m);
}

// dBm in, then the S units, the dB over S9 and the steps of the scale the bar is lit to
static void reading(int dbm, int s_units, int over_s9, int steps)
{
    s_meter_data_t m = {0};

    s_meter_set_signal(&m, dbm);
    expect("the S units", dbm, m.s_units, s_units);
    expect("the dB over S9", dbm, m.over_s9, over_s9);
    drawn(&m, false);
    expect("the bar lit to its step", dbm, bar_lit, (steps * bar_w) / STEPS);
    expect("the part past S9 in the transmit colour", dbm, bar_over_x, (9 * bar_w) / STEPS);
}

// One meter through a strong signal, then a weak one, then none: nothing of the strong reading left
static void fading(void)
{
    static const struct {
        int dbm, s_units, over_s9, steps;
    } steps[] = {
        {-33, 9, 40, STEPS}, // S9 + 40 dB
        {-121, 1, 0, 1},     // S1: one step, no dB over S9
        {-122, 0, 0, 0},     // under S1: S0, nothing lit
    };
    s_meter_data_t m = {0};

    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        s_meter_set_signal(&m, steps[i].dbm);
        expect("after a stronger signal, the S units", steps[i].dbm, m.s_units, steps[i].s_units);
        expect("after a stronger signal, the dB over S9", steps[i].dbm, m.over_s9, steps[i].over_s9);
        drawn(&m, false);
        expect("after a stronger signal, the bar lit", steps[i].dbm, bar_lit, (steps[i].steps * bar_w) / STEPS);
    }
}

static void rendering(void)
{
    s_meter_data_t m = {0};

    background = scale_labels = bars = 0;
    primary[0] = excess[0] = '\0';
    s_meter_draw(10, &m);
    expect("inactive meter clears only the background", 0, background, 1);
    expect("inactive meter draws no bar", 0, bars, 0);
    expect("inactive meter draws no text", 0, primary[0] || excess[0] || scale_labels, 0);

    m.open = true;
    s_meter_set_signal(&m, -53);
    drawn(&m, false);
    expect("full meter: one bar", -53, bars, 1);
    expect("full meter draws the scale", -53, scale_labels, 7);
    expect("full meter prints S9 and +20dB", -53, strcmp(primary, "S9") == 0 && strcmp(excess, "+20dB") == 0, 1);
    drawn(&m, true);
    expect("compact meter: the bar and its scale too", -53, (bars == 1) && (scale_labels == 7), 1);

    // the screen drawn once per window (framebuffer.h): a window above or below its rows (10 .. 75) gets nothing, one
    // that reaches only its last row gets all of it
    window_top = 0, window_bottom = 10;
    drawn(&m, false);
    expect("a window above it: nothing drawn", -53, background + bars + scale_labels + (primary[0] != '\0'), 0);
    window_top = 10 + S_METER_HEIGHT, window_bottom = FB_HEIGHT;
    drawn(&m, false);
    expect("a window below it: nothing drawn", -53, background + bars + scale_labels + (primary[0] != '\0'), 0);
    window_top = 10 + S_METER_HEIGHT - 1;
    drawn(&m, false);
    expect("a window on its last row: all drawn", -53, (background == 1) && (bars == 1) && (scale_labels == 7), 1);
    window_top = 0;

    // Classic: 13 segments instead of the bar, lit to the reading in two colours
    classic = true;
    segments = segments_rx = segments_tx = segments_off = 0;
    drawn(&m, false);
    expect("classic: no bar", -53, bars, 0);
    expect("classic: 13 segments", -53, segments, STEPS);
    expect("classic S9 + 20 dB: S1 - S9 in the receive colour", -53, segments_rx, 9);
    expect("classic S9 + 20 dB: +10, +20 in the transmit colour", -53, segments_tx, 2);
    expect("classic S9 + 20 dB: the rest unlit", -53, segments_off, STEPS - 11);
    classic = false;
}

int main(void)
{
    reading(-140, 0, 0, 0); // no antenna (VHF): S0
    reading(-122, 0, 0, 0); // just under S1
    reading(-121, 1, 0, 1); // S1, and one step lit (#42: fair signals lit nothing)
    reading(-116, 1, 0, 1);
    reading(-115, 2, 0, 2); // 6 dB a unit
    reading(-96, 5, 0, 5);  // the old S1 on VHF: S5 now
    reading(-80, 7, 0, 7);
    reading(-79, 8, 0, 8);
    reading(-73, 9, 0, 9);      // S9
    reading(-72, 9, 1, 10);     // 1 dB over: the +10 step lit
    reading(-63, 9, 10, 10);    // S9 + 10 dB
    reading(-33, 9, 40, STEPS); // S9 + 40 dB, the scale's end
    fading();
    rendering();
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("S meter: all checks passed\n");
    return 0;
}
