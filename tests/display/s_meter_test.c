/*
 * The S meter's scale and the status bar's signal bars (src/ui/widgets/s_meter.c), on the PC.
 *
 * va3bpf/OpenDMR#42: fair signals from towers 5-10 miles away stayed at S0 and lit no bars; the meter's S1 sat at
 * about -96 dBm (VHF) and -86 dBm (UHF). Expected values from the maintainer on #42 (2026-11-16) and docs/manual.en.md
 * "Receive": S1 at -121 dBm, 6 dB a unit, S9 at -73 dBm, the excess over S9 shown in dB; the signal bars one from S1,
 * all from S8. Fix 98ac674 (PR #52).
 */
#include <stdio.h>
#include "draw.h"
#include "fonts.h"
#include "icons.h"
#include "widgets.h"

// Below s_meter.c: drawing, never called here (s_meter_draw() is not tested)
const font_t font_roboto12, font_roboto14, font_roboto17, font_roboto20, font_roboto22;
void draw_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, theme_colour_t colour)
{
    (void)x, (void)y, (void)w, (void)h, (void)colour;
}
void draw_text(int32_t x, int32_t y, const char *text, const font_t *font, font_align_t align, theme_colour_t colour)
{
    (void)x, (void)y, (void)text, (void)font, (void)align, (void)colour;
}
int32_t font_text_width(const font_t *font, const char *text)
{
    (void)font, (void)text;
    return 0;
}
int32_t font_draw_text(int32_t x, int32_t y, const char *text, const font_t *font, font_align_t align, uint16_t colour)
{
    (void)x, (void)y, (void)text, (void)font, (void)align, (void)colour;
    return 0;
}
uint16_t theme_colour(theme_colour_t colour)
{
    (void)colour;
    return 0;
}

static int failures;

static void expect(const char *what, int dbm, int got, int want)
{
    if (got != want) {
        printf("FAIL %d dBm: %s is %d, expected %d\n", dbm, what, got, want);
        failures++;
    }
}

#define SOME (-1) // S1 - S7: at least one bar, not all (how many between is not stated)

// dBm in, then the S units, the dB over S9 and the signal bars the scale gives
static void reading(int dbm, int s_units, int over_s9, int bars)
{
    s_meter_data_t m = {0};
    int got;

    s_meter_set_signal(&m, dbm);
    expect("the S units", dbm, m.s_units, s_units);
    expect("the dB over S9", dbm, m.over_s9, over_s9);
    got = s_meter_bars(&m);
    if (bars != SOME) {
        expect("the signal bars", dbm, got, bars);
    } else if ((got < 1) || (got >= ICONS_SIGNAL_BARS)) {
        printf("FAIL %d dBm: the signal bars are %d, expected 1 to %d\n", dbm, got, ICONS_SIGNAL_BARS - 1);
        failures++;
    }
}

// One meter through a strong signal, then a weak one, then none: nothing of the strong reading left
static void fading(void)
{
    static const struct {
        int dbm, s_units, over_s9, bars;
    } steps[] = {
        {-33, 9, 40, ICONS_SIGNAL_BARS}, // S9 + 40 dB
        {-121, 1, 0, 1},                 // S1: one bar, no dB over S9
        {-122, 0, 0, 0},                 // under S1: S0, no bars
    };
    s_meter_data_t m = {0};

    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        s_meter_set_signal(&m, steps[i].dbm);
        expect("after a stronger signal, the S units", steps[i].dbm, m.s_units, steps[i].s_units);
        expect("after a stronger signal, the dB over S9", steps[i].dbm, m.over_s9, steps[i].over_s9);
        expect("after a stronger signal, the signal bars", steps[i].dbm, s_meter_bars(&m), steps[i].bars);
    }
}

int main(void)
{
    reading(-140, 0, 0, 0); // no antenna (VHF): S0
    reading(-122, 0, 0, 0); // just under S1
    reading(-121, 1, 0, 1); // S1, and one bar (#42: fair signals lit nothing)
    reading(-116, 1, 0, 1);
    reading(-115, 2, 0, SOME); // 6 dB a unit
    reading(-96, 5, 0, SOME);  // the old S1 on VHF: S5 now
    reading(-80, 7, 0, SOME);  // S7: not all the bars yet
    reading(-79, 8, 0, ICONS_SIGNAL_BARS); // S8: all of them
    reading(-74, 8, 0, ICONS_SIGNAL_BARS);
    reading(-73, 9, 0, ICONS_SIGNAL_BARS); // S9
    reading(-63, 9, 10, ICONS_SIGNAL_BARS); // S9 + 10 dB
    reading(-33, 9, 40, ICONS_SIGNAL_BARS); // S9 + 40 dB, the scale's end
    fading();
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("S meter: all checks passed\n");
    return 0;
}
