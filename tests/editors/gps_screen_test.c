// The GPS screen (src/app/gps_screen.c, docs/manual gps.png) over the GPS module's data (gps_read() faked here): the
// fix in the status bar, the satellites on the sky plot and their signal bars, the position in decimal degrees or
// degrees, minutes, seconds (LEFT / RIGHT), the Maidenhead locator (position.c) checked against published squares,
// the height, the UTC and local times; the left key the GPS on / off.
#include <stdlib.h>

#include "harness.h"
#include "settings_fakes.h"

#include "datetime.h"
#include "gps.h"
#include "framebuffer.h"
#include "gps_screen.h"
#include "settings.h"
#include "theme.h"
#include "widgets.h"
#include "lcd_fake.h"
#include "sms_fakes.h"

static gps_data_t fake_gps;
static int32_t local_offset = -4 * 3600;

void gps_read(gps_data_t *data) { *data = fake_gps; }
int32_t datetime_local_offset(uint32_t utc)
{
    (void)utc;
    return local_offset;
}

static int depth_before;

static void open_gps(void)
{
    depth_before = ui_unit_depth();
    ui_push(&gps_screen, NULL);
}

// A 3D fix at lat / lon (degrees x 10000), 8 GPS in view (5 received), 3 BeiDou (2 received)
static void fix_at(int32_t lat, int32_t lon)
{
    memset(&fake_gps, 0, sizeof(fake_gps));
    fake_gps.fix = true;
    fake_gps.fix_3d = true;
    fake_gps.has_position = true;
    fake_gps.has_height = true;
    fake_gps.latitude = lat;
    fake_gps.longitude = lon;
    fake_gps.height_m = 87;
    fake_gps.gps_count = 8;
    for (int i = 0; i < 8; i++) {
        fake_gps.gps[i] = (gps_satellite_t){.number = (uint16_t)(2 + i), .elevation = (int16_t)(10 + 10 * i),
                                            .azimuth = (int16_t)(45 * i), .snr = (int8_t)((i < 5) ? 20 + i : 0)};
    }
    fake_gps.beidou_count = 3;
    for (int i = 0; i < 3; i++) {
        fake_gps.beidou[i] = (gps_satellite_t){.number = (uint16_t)(30 + i), .elevation = 40, .azimuth = 200,
                                               .snr = (int8_t)((i < 2) ? 30 : 0)};
    }
}

static const shown_t *find(const char *label)
{
    for (int i = 0; i < shown_count; i++) {
        if (strcmp(shown[i].text, label) == 0) {
            return &shown[i];
        }
    }
    return NULL;
}

// draw_info(): the value right of its label on the same line, the nearest one (the label a smaller font on the
// value's baseline: its top a few rows lower)
static const char *value_of(const char *label)
{
    const shown_t *l = find(label);
    const shown_t *best = NULL;

    for (int j = 0; l && (j < shown_count); j++) {
        if ((&shown[j] != l) && (abs(shown[j].y - l->y) <= 4) && (shown[j].x > l->x) &&
            (!best || (shown[j].x < best->x))) {
            best = &shown[j];
        }
    }
    return best ? best->text : "";
}

// The value under a label, in its column (the grid)
static const char *under(const char *label)
{
    const shown_t *l = find(label);
    const shown_t *best = NULL;

    for (int j = 0; l && (j < shown_count); j++) {
        if ((shown[j].x == l->x) && (shown[j].y > l->y) && (!best || (shown[j].y < best->y))) {
            best = &shown[j];
        }
    }
    return best ? best->text : "";
}

// A pixel's colour on the LCD (lcd_fake.c); -1 off the screen
static int px(int32_t x, int32_t y)
{
    if ((x < 0) || (x >= FB_WIDTH) || (y < 0) || (y >= FB_HEIGHT)) {
        return -1;
    }
    return lcd_pixel(x, y);
}

// A drawn text at (x, y) exactly
static bool shown_at(const char *t, int32_t x, int32_t y)
{
    for (int i = 0; i < shown_count; i++) {
        if ((strcmp(shown[i].text, t) == 0) && (shown[i].x == x) && (shown[i].y == y)) {
            return true;
        }
    }
    return false;
}

/* ---- the scenarios ---- */

// The Maidenhead locator of the fix against published squares (Ottawa FN25dk, ARRL W1AW in Newington CT FN31pr,
// Sydney QF56od); "--" without a fix
static void gps_locator(void)
{
    static const struct {
        int32_t lat, lon;
        const char *square;
    } places[] = {
        {454215, -756972, "FN25dk"},
        {417147, -727272, "FN31pr"},
        {-338688, 1512093, "QF56od"},
    };

    settings.gps = GPS_MODE_ON;
    open_gps();
    for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
        fix_at(places[i].lat, places[i].lon);
        screen();
        check(places[i].square, screen_has(places[i].square));
    }
    check_str("the square under the grid's label", under(text(TEXT_UI_GRID)), "QF56od");
    fake_gps.fix = false;
    screen();
    check_str("no fix: -- under the grid's label", under(text(TEXT_UI_GRID)), "--");
    tap(UI_KEY_RED);
    check("RED: left", ui_unit_depth() == depth_before);
}

// The position: decimal degrees with 4 decimals, or (LEFT / RIGHT) degrees, minutes and rounded seconds; decimal
// again each time the screen opens; "--" without one
static void gps_shown_position(void)
{
    settings.gps = GPS_MODE_ON;
    fix_at(454215, -756972);
    open_gps();
    screen();
    check_str("latitude in degrees", value_of(text(TEXT_UI_LATITUDE)), "45.4215°N");
    check_str("longitude in degrees", value_of(text(TEXT_UI_LONGITUDE)), "75.6972°W");
    tap(UI_KEY_RIGHT);
    screen();
    check_str("RIGHT: 45.4215 is 45°25'17.4\": 17\"", value_of(text(TEXT_UI_LATITUDE)), "45°25'17\"N");
    check_str("75.6972 is 75°41'49.92\": 50\"", value_of(text(TEXT_UI_LONGITUDE)), "75°41'50\"W");
    fix_at(-336532, 1512093);
    fake_gps.latitude = -436532; // 43°39'11.52"
    screen();
    check_str("south: 43°39'12\"S", value_of(text(TEXT_UI_LATITUDE)), "43°39'12\"S");
    check_str("east: 151.2093 is 151°12'33.48\"", value_of(text(TEXT_UI_LONGITUDE)), "151°12'33\"E");
    fake_gps.latitude = 459999; // 45.9999: 45°59'59.64" rounds to a whole degree
    screen();
    check_str("59.64\" rounds into the next degree", value_of(text(TEXT_UI_LATITUDE)), "46°00'00\"N");
    tap(UI_KEY_LEFT);
    screen();
    check_str("LEFT: degrees again", value_of(text(TEXT_UI_LATITUDE)), "45.9999°N");
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_RED);
    open_gps();
    screen();
    check_str("opened again: decimal degrees", value_of(text(TEXT_UI_LATITUDE)), "45.9999°N");
    fake_gps.has_position = false;
    fake_gps.has_height = false;
    screen();
    check_str("no position: --", value_of(text(TEXT_UI_LATITUDE)), "--");
    check_str("no height: --", value_of(text(TEXT_ALTITUDE)), "--");
    tap(UI_KEY_RED);
}

// The status bar: 3D / 2D / No fix / Off; the satellites received of those in view; the height; UTC and local time
static void gps_status(void)
{
    settings.gps = GPS_MODE_ON;
    fix_at(454215, -756972);
    fake_utc = 1775822400 + 3723; // 13:02:03 UTC
    open_gps();
    screen();
    check("3D", screen_has("3D"));
    check_str("7 of 11 received", value_of(text(TEXT_UI_SATS)), "7 / 11");
    check_str("the height", value_of(text(TEXT_ALTITUDE)), "87 m");
    check_str("UTC", value_of(text(TEXT_UTC)), "13:02:03");
    check_str("local, 4 h west", value_of(text(TEXT_LOCAL)), "09:02:03");
    fake_gps.fix_3d = false;
    screen();
    check("2D", screen_has("2D"));
    fake_gps.fix = false;
    screen();
    check("no fix", screen_has(text(TEXT_UI_NO_FIX)));
    fake_battery_percent = 100; // the widest percentage, the clock set (#487)
    screen();
    check("no fix at 100%", screen_has(text(TEXT_UI_NO_FIX)));
    bars_set_locked(true); // the padlock too
    screen();
    check("no fix at 100%, the keypad locked", screen_has(text(TEXT_UI_NO_FIX)));
    bars_set_locked(false);
    check_str("no fix: no height", value_of(text(TEXT_ALTITUDE)), "--");
    fake_utc = DATETIME_VALID_MIN - 1;
    screen();
    check_str("no clock: --", value_of(text(TEXT_UTC)), "--");
    check("redrawn each second", ui_unit_timer_running() &&
                                 ((int32_t)(ui_unit_timer_due() - fake_now_ms()) >= 980) &&
                                 ((int32_t)(ui_unit_timer_due() - fake_now_ms()) <= 1000));
    (void)ui_unit_redraw_asked();
    timer();
    check("each second: drawn again, and again a second on", ui_unit_redraw_asked() && ui_unit_timer_running() &&
                                                       ((int32_t)(ui_unit_timer_due() - fake_now_ms()) >= 980) &&
                                                       ((int32_t)(ui_unit_timer_due() - fake_now_ms()) <= 1000));
    tap(UI_KEY_RED);
}

// The left key: the GPS off and on (settings.gps saved, the module switched); "Off" in the status bar
static void gps_switch(void)
{
    char want[16];

    settings.gps = GPS_MODE_ON;
    fix_at(454215, -756972);
    open_gps();
    screen();
    snprintf(want, sizeof(want), "GPS %s", text(TEXT_ON));
    check_str("the left key says it is on", soft_left(), want);
    int saves = fake_settings_saves;
    int enables = fake_gps_enables;
    tap(UI_KEY_GREEN);
    check("off: saved, the module off", (settings.gps == GPS_MODE_OFF) && (fake_settings_saves == saves + 1) &&
                                        (fake_gps_enables == enables + 1) && !fake_gps_on);
    screen();
    check("Off in the status bar", screen_has(text(TEXT_OFF)));
    snprintf(want, sizeof(want), "GPS %s", text(TEXT_OFF));
    check_str("the left key says it is off", soft_left(), want);
    tap(UI_KEY_GREEN);
    check("on again", (settings.gps == GPS_MODE_ON) && (fake_gps_enables == enables + 2) && fake_gps_on);
    settings.gps = GPS_MODE_ON_NMEA;
    tap(UI_KEY_GREEN);
    check("on with NMEA out: off", (settings.gps == GPS_MODE_OFF) && !fake_gps_on);
    tap(UI_KEY_RED);
}

// The sky plot: north up, east right (gps_screen_sky_point(), the satellite screen's too), the zenith in the middle;
// each satellite with a position at its place with its number, none without; a bar each with its number
static void gps_sky(void)
{
    int32_t x, y;

    gps_screen_sky_point(100, 100, 60, 0, 0, &x, &y);
    check("north on the horizon: top", (x == 100) && (y == 40));
    gps_screen_sky_point(100, 100, 60, 90, 0, &x, &y);
    check("east on the horizon: right", (x == 160) && (y == 100));
    gps_screen_sky_point(100, 100, 60, 180, 0, &x, &y);
    check("south: bottom", (x == 100) && (y == 160));
    gps_screen_sky_point(100, 100, 60, 270, 0, &x, &y);
    check("west: left", (x == 40) && (y == 100));
    gps_screen_sky_point(100, 100, 60, 123, 90, &x, &y);
    check("the zenith: the middle", (x == 100) && (y == 100));
    gps_screen_sky_point(100, 100, 60, 45, 30, &x, &y);
    check("north east at 30°: two thirds out, within 1 px", (abs(x - 128) <= 1) && (abs(y - 72) <= 1));
    gps_screen_sky_point(100, 100, 60, 0, -10, &x, &y);
    check("below the horizon: on it", y == 40);

    theme_set(theme_id(0)); // the colours, for the bars' pixels
    settings.gps = GPS_MODE_ON;
    fix_at(454215, -756972);
    fake_gps.gps[7].elevation = -1; // no position yet
    open_gps();
    screen();

    // the compass: N over S, E right of W, about one middle
    const shown_t *n = find("N"), *so = find("S"), *e = find("E"), *w = find("W");
    check("N, S, E, W", n && so && e && w);
    check("N on top, S at the bottom, E right, W left", n && so && e && w && (n->x == so->x) && (n->y < so->y) &&
                                                       (e->y == w->y) && (w->x < n->x) && (n->x < e->x) &&
                                                       (n->y < e->y) && (e->y < so->y));

    // each satellite with a position: its number beside its point on the plot (gps_screen_sky_point(), checked above),
    // the plot's middle where N and S meet; GPS and BeiDou alike
    int32_t cx = n ? n->x : 0;
    int32_t cy = 0, r = 0;
    for (int32_t try_r = 20; n && so && (try_r < 120); try_r++) { // the plot's radius from N and S (sky labels)
        if ((so->y - n->y) == (2 * try_r - 17)) {
            r = try_r;
            cy = n->y + try_r - 2;
        }
    }
    check("the plot found from its compass", r > 0);
    for (int i = 0; i < 10; i++) {
        const gps_satellite_t *sat = (i < 7) ? &fake_gps.gps[i] : &fake_gps.beidou[i - 7];
        char label[6], what[48];
        snprintf(label, sizeof(label), "%u", sat->number);
        gps_screen_sky_point(cx, cy, r, sat->azimuth, sat->elevation, &x, &y);
        snprintf(what, sizeof(what), "satellite %s at az %d el %d", label, sat->azimuth, sat->elevation);
        check(what, shown_at(label, x + 6, y - 14));
    }
    int nine = 0;
    for (int i = 0; i < shown_count; i++) {
        nine += (strcmp(shown[i].text, "9") == 0);
    }
    check("the one without a position: its bar's number only", nine == 1);

    // the bars: one each, GPS then BeiDou, left to right evenly, at one height; filled to the signal (50 dB-Hz the top)
    const shown_t *bar_label[11];
    int found = 0;
    for (int i = 0; i < 11; i++) {
        const gps_satellite_t *sat = (i < 8) ? &fake_gps.gps[i] : &fake_gps.beidou[i - 8];
        char label[6];
        snprintf(label, sizeof(label), "%u", sat->number);
        bar_label[i] = NULL;
        for (int k = 0; k < shown_count; k++) {
            if ((strcmp(shown[k].text, label) == 0) && (shown[k].y > cy + r)) {
                bar_label[i] = &shown[k];
            }
        }
        found += (bar_label[i] != NULL);
    }
    check("a bar each, its number under it", found == 11);
    bool even = (found == 11);
    for (int i = 2; even && (i < 11); i++) {
        even = (bar_label[i]->y == bar_label[0]->y) &&
               ((bar_label[i]->x - bar_label[i - 1]->x) == (bar_label[1]->x - bar_label[0]->x)) &&
               (bar_label[1]->x > bar_label[0]->x);
    }
    check("GPS then BeiDou, left to right, evenly", even);
    int fill_gps = -1, fill_beidou = -1;
    for (int i = 0; even && (i < 11); i++) {
        const gps_satellite_t *sat = (i < 8) ? &fake_gps.gps[i] : &fake_gps.beidou[i - 8];
        int32_t bx = bar_label[i]->x;
        int32_t foot = bar_label[i]->y - 1;
        int bg = px(bx, foot);
        while ((foot > cy) && (px(bx, foot) == bg)) {
            foot--; // up to the bar's foot
        }
        int32_t top = foot;
        while ((top > 0) && (px(bx, top - 1) != bg)) {
            top--;
        }
        // its round ends anti-aliased: the solid colours two rows in from each end; the filled part up from the foot
        // to the empty colour, its blended end rows with it
        int height = foot - top + 1, fill = px(bx, foot - 2), empty = px(bx, top + 2), filled = 0;
        while ((filled < height) && (px(bx, foot - filled) != empty)) {
            filled++;
        }
        int want = (sat->snr * height) / 50;
        char what[48];
        snprintf(what, sizeof(what), "bar %u: %d of %d dB-Hz", sat->number, sat->snr, 50);
        if (sat->snr > 0) {
            check(what, (fill != empty) && (filled == want));
            if (i < 8) {
                fill_gps = fill;
            } else {
                fill_beidou = fill;
            }
        } else {
            check(what, (height > 20) && (fill == empty)); // all of it the empty colour
        }
    }
    check("GPS and BeiDou in their own colours", (fill_gps >= 0) && (fill_beidou >= 0) && (fill_gps != fill_beidou));
    tap(UI_KEY_RED);
}

// The status bar's second item (#487 drew the battery percentage always): with the clock set, the GPS pin, 100% and
// the padlock or not, each screen's own items shown (the percentage giving its room), the percentage kept where they fit
static bars_status_t bar_case;
static void bar_case_draw(void) { bars_draw_status(&bar_case); }
static bool bar_case_handle(const ui_event_t *ev)
{
    (void)ev;
    return false;
}
static const ui_screen_t bar_case_screen = {.handle = bar_case_handle, .draw = bar_case_draw};

static void bar_second_item(void)
{
    static const struct {
        const char *item1;
        const char *item2;
        bool percent[2]; // the percentage still shown, without and with the padlock
    } cases[] = {
        {"GPS", "No fix", {false, false}}, // gps_screen.c
        {"SAT", "Voice", {false, false}},  // satellite_screen.c
        {"SAT", "CW Rx", {false, false}},
        {"SAT", "APRS", {false, false}},
        {"DMR", "CC15", {false, false}}, // hotspot_screen.c
        {"TS2", "CC15", {false, false}}, // tx_screen.c, DMR
        {"GPS", "3D", {true, false}},    // room for all without the padlock
        {NULL, NULL, {true, true}},      // the home screens: no items
    };
    char what[64];

    settings.gps = GPS_MODE_ON;
    fake_battery_percent = 100;
    ui_push(&bar_case_screen, NULL);
    for (int locked = 0; locked < 2; locked++) {
        bars_set_locked(locked != 0);
        for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            bar_case = (bars_status_t){.item1 = cases[i].item1, .item1_bold = true, .item2 = cases[i].item2};
            screen();
            snprintf(what, sizeof(what), "%s %s%s", cases[i].item1 ? cases[i].item1 : "no items",
                     cases[i].item2 ? cases[i].item2 : "", locked ? ", locked" : "");
            check(what, (!cases[i].item2 || screen_has(cases[i].item2)) && screen_has("12:00") &&
                            (screen_has("100%") == cases[i].percent[locked]));
        }
    }
    bars_set_locked(false);

    // the percentage given way at 1% (the icon then empty), the keypad locked: the low battery still in the warning
    // colour on the bar
    theme_set(theme_id(0));
    int warning = theme_colour(THEME_COLOUR_WARNING);
    fake_battery_percent = 1;
    fake_battery_low = true;
    bars_set_locked(true);
    bar_case = (bars_status_t){.item1 = "GPS", .item1_bold = true, .item2 = "No fix"};
    screen();
    int warned = 0;
    for (int32_t y = 0; y < WIDGET_STATUS_BAR_HEIGHT; y++) {
        for (int32_t x = 0; x < FB_WIDTH; x++) {
            warned += (px(x, y) == warning);
        }
    }
    check("GPS No fix at 1%, locked: the low battery in the warning colour", warned > 0);
    bars_set_locked(false);
    fake_battery_low = false;
    fake_battery_percent = 100;

    // both badges (unread messages, new APRS stations) reach the GPS pin: the left side painted after the right's
    // icons, the stations' count whole over the pin, as without the GPS
    static bool ink[24][48]; // the count's pixels in the text colour without the GPS
    int text_colour = theme_colour(THEME_COLOUR_PANEL_TEXT);
    for (int i = 0; i < 9; i++) {
        fake_sms_add(SMS_INBOX, &(sms_t){.unread = SMS_UNREAD});
    }
    fake_aprs_unread = 99;
    bar_case = (bars_status_t){.item1 = "GPS", .item1_bold = true, .item2 = "No fix"};
    settings.gps = GPS_MODE_OFF;
    screen();
    const shown_t *count = find("99");
    int inked = 0;
    for (int32_t y = 0; count && (y < 24); y++) {
        for (int32_t x = 0; x < 48; x++) {
            ink[y][x] = (px(count->x + x, count->y + y) == text_colour);
            inked += ink[y][x];
        }
    }
    int32_t at_x = count ? count->x : -1;
    settings.gps = GPS_MODE_ON;
    screen();
    count = find("99");
    int kept = 0;
    for (int32_t y = 0; count && (count->x == at_x) && (y < 24); y++) {
        for (int32_t x = 0; x < 48; x++) {
            kept += (ink[y][x] && (px(count->x + x, count->y + y) == text_colour));
        }
    }
    check("both badges and the GPS pin: the stations' count drawn over the pin", (inked > 0) && (kept == inked));
    fake_aprs_unread = 0;
    ui_pop();
}

const scenario_t gps_screen_scenarios[] = {
    {"gps_locator", gps_locator},
    {"gps_shown_position", gps_shown_position},
    {"gps_status", gps_status},
    {"gps_switch", gps_switch},
    {"gps_sky", gps_sky},
    {"bar_second_item", bar_second_item},
    {NULL, NULL},
};
