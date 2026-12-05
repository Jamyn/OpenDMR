// The backlight and the theme (src/services/display.c) on the PC: the brightness each mode gives after keys, signals,
// transmissions and the timeout; day or night from the sun at a place (GPS, else the radio's own position, else the
// time zone's 7 to 19 local hours) for the night brightness and the auto theme; the theme choice stepped and kept.
// The modes' rules are display.c's header; the sunrise and sunset times are the published ones for each place and
// date (the checks stay 30 minutes or more away from them).
#include <stdio.h>
#include <string.h>

#include "settings.h"
#include "display.h"
#include "datetime.h"
#include "theme.h"
#include "scenario.h"

settings_t settings;
static bool valid = true;
bool settings_valid(void) { return valid; }

/* ---- the backlight, the radio ---- */

static int percent = -1, sets;
void backlight_set_percent(int p)
{
    percent = p;
    sets++;
}

static bool heard, transmitting;
bool radio_audio_heard(void) { return heard; }
bool radio_is_transmitting(void) { return transmitting; }

/* ---- the clock and the places ---- */

static uint32_t clock_utc;
uint32_t datetime_now(void) { return clock_utc; }

// days from 1970-01-01 to a civil date (H. Hinnant's days_from_civil), and back
static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

uint32_t datetime_from_fields(const datetime_fields_t *f)
{
    return (uint32_t)(days_from_civil(f->year, f->month, f->day) * 86400 + f->hour * 3600 + f->minute * 60 + f->second);
}

void datetime_to_fields(uint32_t seconds, datetime_fields_t *f)
{
    int64_t z = seconds / 86400 + 719468;
    int64_t era = z / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp < 10 ? mp + 3 : mp - 9;
    f->year = (uint16_t)(yoe + era * 400 + (m <= 2));
    f->month = (uint8_t)m;
    f->day = (uint8_t)d;
    f->hour = (uint8_t)((seconds % 86400) / 3600);
    f->minute = (uint8_t)((seconds % 3600) / 60);
    f->second = (uint8_t)(seconds % 60);
}

static uint32_t utc(int y, int mo, int d, int h, int mi)
{
    return datetime_from_fields(&(datetime_fields_t){.year = (uint16_t)y, .month = (uint8_t)mo, .day = (uint8_t)d,
                                                     .hour = (uint8_t)h, .minute = (uint8_t)mi});
}

static bool have_gps, have_own;
static int32_t gps_lat, gps_lon; // 1/10000 degree
static int32_t own_lat, own_lon; // 1/100000 degree
bool gps_position(int32_t *latitude, int32_t *longitude)
{
    *latitude = gps_lat;
    *longitude = gps_lon;
    return have_gps;
}
bool position_own(int32_t *latitude_e5, int32_t *longitude_e5)
{
    *latitude_e5 = own_lat;
    *longitude_e5 = own_lon;
    return have_own;
}

static void at_own(double lat, double lon)
{
    have_own = true;
    own_lat = (int32_t)(lat * 100000);
    own_lon = (int32_t)(lon * 100000);
}

/* ---- the themes of the menu, the choice kept ---- */

static const struct {
    uint8_t id;
    bool dark;
} menu[] = {{0, false}, {1, true}, {2, false}, {7, true}}; // three built in, a user's
#define MENU_N 4
static uint8_t current = 0, chosen = 0xFF;
static int theme_sets;

uint8_t theme_count(void) { return MENU_N; }
uint8_t theme_id(uint8_t index) { return menu[index].id; }
int theme_index(uint8_t id)
{
    for (int i = 0; i < MENU_N; i++) {
        if (menu[i].id == id) {
            return i;
        }
    }
    return -1;
}
uint8_t theme_first(bool dark)
{
    for (int i = 0; i < MENU_N; i++) {
        if (menu[i].dark == dark) {
            return menu[i].id;
        }
    }
    return 0;
}
void theme_set(uint8_t id)
{
    current = id;
    theme_sets++;
}
uint8_t theme_current(void) { return current; }
uint8_t extra_options_theme(void) { return chosen; }
void extra_options_set_theme(uint8_t theme) { chosen = theme; }

static bool dark_now(void) { return menu[theme_index(current)].dark; }

/* ---- the scenarios ---- */

#define DAY   80
#define NIGHT 30
#define DIM   10

static void setup(void)
{
    settings.backlight_mode = SETTINGS_BACKLIGHT_AUTO;
    settings.backlight_timeout = 5;
    settings.display_backlight_percentage[0] = DAY;
    settings.display_backlight_percentage[1] = NIGHT;
    settings.display_backlight_percentage_off = DIM;
    settings.timezone = 64; // UTC
    clock_utc = utc(2026, 6, 21, 15, 0);
}

// The input task's passes: INPUT_PERIOD_MS (10 ms, input.c) each, here uneven and 11.1 ms on average (passes late),
// so the time counted is what the ticks say, not their number
static void ticks(int ms)
{
    static const int step[] = {12, 7, 15, 11, 5, 16, 12, 14, 8};
    static unsigned k;
    while (ms > 0) {
        int t = step[k++ % (sizeof(step) / sizeof(step[0]))];
        t = (t > ms) ? ms : t;
        display_light_tick((uint32_t)t);
        ms -= t;
    }
}

// Auto: lit at the start, dimmed after the timeout; a key, a signal or a transmission lights it, the time running
// after the signal or the transmission
static void b_auto(void)
{
    display_light_start();
    check_int("auto: lit at the start", percent, DAY);
    ticks(4900);
    check_int("auto: 4.9 s on, lit", percent, DAY);
    ticks(100);
    check_int("auto: 5 s on, dimmed", percent, DIM);
    display_light_key(false);
    check_int("auto: a key lights it", percent, DAY);
    ticks(3000);
    display_light_key(false);
    ticks(4000);
    check_int("auto: a second key, the timeout again", percent, DAY);
    ticks(1000);
    check_int("auto: dimmed 5 s after the last key", percent, DIM);
    heard = true;
    ticks(100);
    check_int("auto: a signal lights it", percent, DAY);
    ticks(20000);
    check_int("auto: lit while it is heard", percent, DAY);
    heard = false;
    ticks(4900);
    check_int("auto: the signal gone, lit until the timeout", percent, DAY);
    ticks(200);
    check_int("auto: dimmed after it", percent, DIM);
    transmitting = true;
    ticks(30000);
    check_int("auto: lit while transmitting", percent, DAY);
    transmitting = false;
    ticks(5100);
    check_int("auto: dimmed 5 s after the transmission", percent, DIM);
}

// Squelch: dim at the start, lit by a signal, the time standing still while it is heard
static void b_squelch(void)
{
    settings.backlight_mode = SETTINGS_BACKLIGHT_SQUELCH;
    display_light_start();
    check_int("squelch: dim at the start", percent, DIM);
    heard = true;
    ticks(100);
    check_int("squelch: a signal lights it", percent, DAY);
    ticks(30000);
    check_int("squelch: the time still while heard", percent, DAY);
    heard = false;
    ticks(4900);
    check_int("squelch: lit until the timeout after it", percent, DAY);
    ticks(200);
    check_int("squelch: then dimmed", percent, DIM);
    display_light_key(false);
    check_int("squelch: a key lights it", percent, DAY);
    ticks(5100);
    check_int("squelch: dimmed after the key's timeout", percent, DIM);
}

// Buttons: a signal leaves it dim, a key lights it
static void b_buttons(void)
{
    settings.backlight_mode = SETTINGS_BACKLIGHT_BUTTONS;
    display_light_start();
    check_int("buttons: dim at the start", percent, DIM);
    heard = true;
    ticks(10000);
    check_int("buttons: a signal leaves it dim", percent, DIM);
    heard = false;
    display_light_key(false);
    check_int("buttons: a key lights it", percent, DAY);
    ticks(5100);
    check_int("buttons: dimmed after the timeout", percent, DIM);
}

// Manual: SK1 alone toggles it, nothing else changes it
static void b_manual(void)
{
    settings.backlight_mode = SETTINGS_BACKLIGHT_MANUAL;
    display_light_start();
    int first = percent;
    check("manual: lit or dim at the start", (first == DAY) || (first == DIM));
    int other = (first == DAY) ? DIM : DAY;
    display_light_key(false);
    check_int("manual: another key leaves it", percent, first);
    display_light_key(true);
    check_int("manual: SK1 toggles it", percent, other);
    ticks(60000);
    check_int("manual: no timeout", percent, other);
    heard = true;
    transmitting = true;
    ticks(10000);
    check_int("manual: a signal or a transmission leaves it", percent, other);
    display_light_key(true);
    check_int("manual: SK1 again toggles it back", percent, first);
    display_light_key(true);
    check_int("manual: and again", percent, other);
    if (percent != DIM) {
        display_light_key(true);
    }
    check_int("manual: dim before the menu's brightness", percent, DIM);
    display_apply_brightness();
    check_int("manual: the menu's brightness applied lit", percent, DAY);
}

// A timeout of 0 keeps it lit; brightness out of range or settings not valid: full brightness
static void b_limits(void)
{
    settings.backlight_timeout = 0;
    display_light_start();
    display_light_key(false);
    ticks(120000);
    check_int("timeout 0: lit for good", percent, DAY);

    settings.backlight_timeout = 5;
    settings.display_backlight_percentage[0] = 0;
    display_light_key(false);
    check_int("a brightness of 0: full", percent, 100);
    settings.display_backlight_percentage[0] = 101;
    display_light_key(false);
    check_int("a brightness of 101: full", percent, 100);
    settings.display_backlight_percentage[0] = -5;
    display_light_key(false);
    check_int("a negative brightness: full", percent, 100);

    settings.display_backlight_percentage[0] = DAY;
    settings.display_backlight_percentage_off = DIM;
    valid = false;
    display_light_start();
    check_int("settings not valid: lit full", percent, 100);
    int n = sets;
    display_light_key(true);
    ticks(10000);
    check_int("settings not valid: keys and time change nothing", sets, n);
}

// Night brightness: with "Auto night" lit at the night one between sunset and sunrise, changed within a second while
// lit; without it the day one
static void b_night_brightness(void)
{
    settings.bitfield_options = SETTINGS_BIT_AUTO_NIGHT;
    at_own(43.65, -79.38);              // Toronto: 2026-06-21 sunset 01:03 UTC (the 22nd)
    clock_utc = utc(2026, 6, 22, 0, 20); // 20:20 local, the sun up
    display_light_start();
    check_int("auto night, the sun up: the day brightness", percent, DAY);
    settings.backlight_timeout = 0;
    display_light_key(false);
    clock_utc = utc(2026, 6, 22, 1, 40); // after sunset
    ticks(900);
    check_int("night came: not looked at before a second", percent, DAY);
    ticks(200);
    check_int("night came: the night brightness within a second", percent, NIGHT);
    settings.bitfield_options = 0;
    ticks(1100);
    check_int("auto night off: the day brightness at night", percent, DAY);
}

// Day or night by the sun at the place, as the auto theme shows it
static bool night_at(uint32_t when)
{
    clock_utc = when;
    display_theme_apply();
    return dark_now();
}

static void sun_case(const char *what, uint32_t when, bool night)
{
    char line[160];
    snprintf(line, sizeof(line), "%s: %s", what, night ? "night" : "day");
    check(line, night_at(when) == night);
}

static void b_sun(void)
{
    check_int("no theme chosen yet: auto", display_theme_choice(), THEME_ID_AUTO);
    // Toronto 43.65 N 79.38 W. 2026-06-21: sunrise 09:36 UTC, sunset 01:03 UTC; 2026-12-21: 12:48 and 21:43 UTC
    at_own(43.65, -79.38);
    sun_case("Toronto, June, 09:00 UTC", utc(2026, 6, 21, 9, 0), true);
    sun_case("Toronto, June, 10:15 UTC", utc(2026, 6, 21, 10, 15), false);
    sun_case("Toronto, June, 00:25 UTC", utc(2026, 6, 22, 0, 25), false);
    sun_case("Toronto, June, 01:45 UTC", utc(2026, 6, 22, 1, 45), true);
    sun_case("Toronto, December, 12:10 UTC", utc(2026, 12, 21, 12, 10), true);
    sun_case("Toronto, December, 13:25 UTC", utc(2026, 12, 21, 13, 25), false);
    sun_case("Toronto, December, 21:05 UTC", utc(2026, 12, 21, 21, 5), false);
    sun_case("Toronto, December, 22:20 UTC", utc(2026, 12, 21, 22, 20), true);
    // Between the standard times (the sun's centre 0.833 degrees below: refraction and its radius) and the geometric ones
    // (its centre at 0 degrees: about 5 min later at sunrise, earlier at sunset); NOAA's solar calculator: June rise
    // 09:36:11 / 09:41:41, set 01:02:51 / 00:57:11; December rise 12:47:51 / 12:53:21, set 21:43:41 / 21:38:11 UTC
    sun_case("Toronto, June, 09:39 UTC (sunrise, the sun's rim up)", utc(2026, 6, 21, 9, 39), false);
    sun_case("Toronto, June, 01:00 UTC (sunset, the sun's rim not down)", utc(2026, 6, 22, 1, 0), false);
    sun_case("Toronto, December, 12:50 UTC (sunrise, the sun's rim up)", utc(2026, 12, 21, 12, 50), false);
    sun_case("Toronto, December, 21:41 UTC (sunset, the sun's rim not down)", utc(2026, 12, 21, 21, 41), false);
    // Sydney 33.87 S 151.21 E, 2026-06-21: sunrise 21:00 UTC (the 20th), sunset 06:54 UTC
    at_own(-33.87, 151.21);
    sun_case("Sydney, June, 06:15 UTC", utc(2026, 6, 21, 6, 15), false);
    sun_case("Sydney, June, 07:35 UTC", utc(2026, 6, 21, 7, 35), true);
    sun_case("Sydney, June, 20:20 UTC", utc(2026, 6, 21, 20, 20), true);
    sun_case("Sydney, June, 21:40 UTC", utc(2026, 6, 21, 21, 40), false);
    // Longyearbyen 78.22 N 15.65 E: the midnight sun in June, the polar night in December
    at_own(78.22, 15.65);
    sun_case("Longyearbyen, June, midnight", utc(2026, 6, 21, 23, 0), false);
    sun_case("Longyearbyen, December, noon", utc(2026, 12, 21, 11, 0), true);
    // the GPS before the own position (1/10000 degree): Sydney's while the own one is Toronto's
    at_own(43.65, -79.38);
    have_gps = true;
    gps_lat = -338700;
    gps_lon = 1512100;
    sun_case("GPS at Sydney, own position Toronto, 07:35 UTC", utc(2026, 6, 21, 7, 35), true);
    sun_case("GPS at Sydney, own position Toronto, 12:00 UTC", utc(2026, 6, 21, 12, 0), true);
    gps_lat = 950000; // 95 N: not a place
    sun_case("GPS out of range: the own position, Toronto, 12:00 UTC", utc(2026, 6, 21, 12, 0), false);
    have_gps = false;
    own_lat = 9500000;
    sun_case("own position out of range: the time zone (UTC), 06:30", utc(2026, 6, 21, 6, 30), true);
}

// Without a position: 7 to 19 local hours by the time zone; without a clock: the backlight's day, the theme's night
static void b_no_position(void)
{
    settings.timezone = 64 - 20; // UTC - 5 h
    sun_case("UTC-5, 11:55 UTC (6:55 local)", utc(2026, 3, 1, 11, 55), true);
    sun_case("UTC-5, 12:05 UTC (7:05 local)", utc(2026, 3, 1, 12, 5), false);
    sun_case("UTC-5, 23:55 UTC (18:55 local)", utc(2026, 3, 1, 23, 55), false);
    sun_case("UTC-5, 00:05 UTC (19:05 local)", utc(2026, 3, 2, 0, 5), true);
    settings.timezone = 0x80 | (64 + 22); // local time shown, UTC + 5:30
    sun_case("UTC+5:30, 01:25 UTC (6:55 local)", utc(2026, 3, 1, 1, 25), true);
    sun_case("UTC+5:30, 01:35 UTC (7:05 local)", utc(2026, 3, 1, 1, 35), false);

    clock_utc = 1000; // never set
    display_theme_apply();
    check("no clock: the dark theme", dark_now());
    settings.bitfield_options = SETTINGS_BIT_AUTO_NIGHT;
    display_light_start();
    check_int("no clock: the day brightness", percent, DAY);
}

// The theme: none chosen is auto; stepped through the menu's themes then auto, both ways; one no longer in the menu
// is auto; set only when it changes
static void b_theme(void)
{
    clock_utc = utc(2026, 6, 21, 12, 0); // UTC noon, no position: day
    display_theme_apply();
    check("auto by day: a light theme", !dark_now());
    int n = theme_sets;
    display_theme_apply();
    check_int("applied again: not set again", theme_sets, n);

    static const uint8_t forward[] = {0, 1, 2, 7, THEME_ID_AUTO, 0};
    for (unsigned i = 0; i < sizeof(forward); i++) {
        display_theme_step(1);
        check_int("stepped forward", display_theme_choice(), forward[i]);
        if (forward[i] != THEME_ID_AUTO) {
            check_int("the theme chosen shown", theme_current(), forward[i]);
        }
    }
    check_int("the choice saved", chosen, 0);
    static const uint8_t back[] = {THEME_ID_AUTO, 7, 2};
    for (unsigned i = 0; i < sizeof(back); i++) {
        display_theme_step(-1);
        check_int("stepped back", display_theme_choice(), back[i]);
    }
    display_theme_choose(5); // hidden or deleted by the CPS since
    check_int("a theme not in the menu: auto", display_theme_choice(), THEME_ID_AUTO);
    check("auto by day: a light theme", !dark_now());
    display_theme_choose(1);
    check("a dark theme chosen by day: dark", dark_now());
}

static const scenario_t scenarios[] = {
    {"b_auto", b_auto},
    {"b_squelch", b_squelch},
    {"b_buttons", b_buttons},
    {"b_manual", b_manual},
    {"b_limits", b_limits},
    {"b_night_brightness", b_night_brightness},
    {"b_sun", b_sun},
    {"b_no_position", b_no_position},
    {"b_theme", b_theme},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, setup);
}

void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}
