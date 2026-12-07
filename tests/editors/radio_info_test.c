// The radio information (src/app/radio_info.c, docs/manual.en.md "Radio info"): the list of the battery, time, date,
// location (its Maidenhead square), battery graph and up time; the time, date and location typed on their pages and
// set (the clock in the time zone shown, the settings' location in their fixed point); what is refused. Three faults: a
// day the month doesn't have and a latitude past the pole are taken, and the location typed is never saved.
#include "harness.h"
#include "lcd_fake.h"
#include "settings_fakes.h"

#include "battery.h"
#include "datetime.h"
#include "menus.h"
#include "settings.h"
#include "framebuffer.h"
#include "sound.h"
#include "theme.h"
#include "widgets.h"

#define NOW 1775822400u // 2026-04-10 12:00:00 UTC (a Friday)
#define EDT (-4 * 3600)

/* The clock and the battery */

static int32_t shown_offset = EDT;
static bool shown_utc;
static int sets;
static uint8_t history[200];
static int history_count;
static int volts_x10 = 76;

uint32_t datetime_shown(void) { return datetime_now() + (uint32_t)shown_offset; }
bool datetime_shown_is_utc(void) { return shown_utc; }
bool datetime_set(uint32_t utc)
{
    fake_utc = utc;
    sets++;
    return true;
}
// days from the civil date (H. Hinnant, chrono-Compatible Low-Level Date Algorithms), as any calendar would
uint32_t datetime_from_fields(const datetime_fields_t *f)
{
    int y = f->year - (f->month <= 2);
    int era = y / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (f->month + (f->month > 2 ? -3 : 9)) + 2) / 5 + f->day - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = era * 146097L + (long)doe - 719468L;
    return (uint32_t)(days * 86400L + f->hour * 3600L + f->minute * 60L + f->second);
}
int battery_voltage_x10(void) { return volts_x10; }
int battery_history(uint8_t *out, int max)
{
    int n = (history_count < max) ? history_count : max;
    memcpy(out, history, (size_t)n);
    return n;
}

static int depth_before;
static uint32_t frame_hash(void);

static void open_info(void)
{
    fake_utc = NOW;
    depth_before = ui_unit_depth();
    ui_push(&radio_info_screen, NULL);
    screen();
}

static void down(int n)
{
    for (int i = 0; i < n; i++) {
        tap(UI_KEY_DOWN);
    }
}

// The page of list row row (0 battery .. 5 up time)
static void page_of(int row)
{
    down(row);
    tap(UI_KEY_GREEN);
    screen();
}

static void fields(uint32_t utc, datetime_fields_t *f) { datetime_to_fields(utc, f); }

// The list (only it has the up time row) and not a page
static bool on_list(void)
{
    screen();
    return screen_value(text(TEXT_UPTIME)) != NULL;
}

// A page's hint: "Local UTC-4", "Local UTC+5:45"
static bool hint_is(const char *zone)
{
    char want[40];
    snprintf(want, sizeof(want), "%s %s", text(TEXT_LOCAL), zone);
    return screen_has(want);
}

/* ---- the scenarios ---- */

// The list: each item and its value; local time; the location's square or "Not set"; the up time h:mm; UP / DOWN go
// round; the left key on battery and up time does nothing; refreshed each second
static void ri_list(void)
{
    settings.location_lat = 0x7F000000UL; // never set
    fake_advance_ms((3 * 60 + 25) * 60000UL);
    open_info();
    char uptime[16];
    uint32_t minutes = fake_now_ms() / 60000UL;
    snprintf(uptime, sizeof(uptime), "%lu:%02lu", (unsigned long)(minutes / 60), (unsigned long)(minutes % 60));
    check_str("battery: 80 %, 7.6 V", screen_value(text(TEXT_BATTERY)), "80%  7.6V");
    check_str("time, local (EDT)", screen_value(text(TEXT_TIME)), "08:00:00");
    check_str("date", screen_value(text(TEXT_DATE)), "2026-04-10");
    check_str("no location", screen_value(text(TEXT_LOCATION)), text(TEXT_NOT_SET));
    check_str("up time h:mm", screen_value(text(TEXT_UPTIME)), uptime);
    check("3 h 25 min or more", minutes >= 205);
    check_str("battery: no left key", soft_left(), "");
    tap(UI_KEY_GREEN);
    check("battery: GREEN does nothing", on_list());
    tap(UI_KEY_UP);
    screen();
    check_str("UP from the first: the up time, no left key", soft_left(), "");
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN);
    screen();
    check_str("time: Edit", soft_left(), text(TEXT_UI_EDIT));
    down(3);
    screen();
    check_str("battery graph: Select", soft_left(), text(TEXT_UI_SELECT));

    shown_utc = true;
    shown_offset = 0;
    screen();
    check_str("time shown in UTC: said", screen_value(text(TEXT_TIME)), "12:00:00 UTC");
    settings.location_lat = (45u << 23) + 42150;
    settings.location_lon = (75u << 23) + 69720 + 0x80000000u;
    screen();
    check_str("the location's square", screen_value(text(TEXT_LOCATION)), "FN25dk");
    fake_utc = DATETIME_VALID_MIN - 1;
    screen();
    check_str("no clock: time not set", screen_value(text(TEXT_TIME)), text(TEXT_NOT_SET));
    check_str("no clock: date not set", screen_value(text(TEXT_DATE)), text(TEXT_NOT_SET));
    (void)ui_unit_redraw_asked();
    timer();
    check("refreshed each second: drawn again, and a second on", ui_unit_redraw_asked() && ui_unit_timer_running() &&
                                   ((int32_t)(ui_unit_timer_due() - fake_now_ms()) >= 980) &&
                                   ((int32_t)(ui_unit_timer_due() - fake_now_ms()) <= 1000));
    tap(UI_KEY_RED);
    check("RED: left", ui_unit_depth() == depth_before);
}

// The time typed in the time zone shown, set in UTC on the date shown; incomplete or impossible: refused; LEFT and
// the knob delete a digit, RED clears then goes back
static void ri_time(void)
{
    datetime_fields_t f;

    open_info();
    page_of(1);
    check("the time page, local UTC-4", !on_list() && hint_is("UTC-4"));
    type("1345");
    screen();
    check("typed so far", screen_has("13:45"));
    tap(UI_KEY_GREEN);
    check("incomplete: refused", (beep == SOUND_NACK) && (sets == 0));
    type("07");
    screen();
    check("complete", screen_has("13:45:07"));
    tap(UI_KEY_GREEN);
    check("set", (beep == SOUND_ACK) && (sets == 1));
    fields(fake_utc, &f);
    check("13:45:07 EDT is 17:45:07 UTC, the same day", (f.hour == 17) && (f.minute == 45) && (f.second == 7) &&
                                                         (f.year == 2026) && (f.month == 4) && (f.day == 10));
    check("back to the list", on_list());

    static const char *const refused[] = {"240000", "236000", "235960"};
    for (unsigned i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        tap(UI_KEY_GREEN);
        type(refused[i]);
        tap(UI_KEY_GREEN);
        check(refused[i], (beep == SOUND_NACK) && (sets == 1));
        tap(UI_KEY_RED);
        tap(UI_KEY_RED);
    }
    tap(UI_KEY_GREEN);
    type("246000");
    tap(UI_KEY_LEFT);
    rotary(-1);
    screen();
    check("LEFT and the knob back: a digit each", screen_has("24:60"));
    check_str("typed: Cancel", soft_right(), text(TEXT_UI_CANCEL));
    tap(UI_KEY_RED);
    check("RED: cleared, still on the page", !on_list() && !screen_has("24:60"));
    check_str("then Back", soft_right(), text(TEXT_UI_BACK));
    tap(UI_KEY_RED);
    check("RED: the list", on_list());

    // a quarter hour zone
    shown_offset = 5 * 3600 + 45 * 60; // Nepal
    tap(UI_KEY_GREEN);
    screen();
    check("a zone of quarters: UTC+5:45", hint_is("UTC+5:45"));
    tap(UI_KEY_RED);

    // no clock yet: a time makes it valid, on 2026-01-01
    shown_offset = 0;
    fake_utc = DATETIME_VALID_MIN - 1;
    tap(UI_KEY_GREEN);
    type("090000");
    tap(UI_KEY_GREEN);
    fields(fake_utc, &f);
    check("no clock: set, 2026-01-01 09:00:00", (beep == SOUND_ACK) && datetime_is_valid() && (f.year == 2026) &&
                                                (f.month == 1) && (f.day == 1) && (f.hour == 9) && (f.minute == 0) &&
                                                (f.second == 0));
}

// The date: kept time of day; before 2025, month 13, day 0: refused
static void ri_date(void)
{
    datetime_fields_t f;

    open_info();
    page_of(2);
    type("20270315");
    tap(UI_KEY_GREEN);
    fields(fake_utc + (uint32_t)EDT, &f);
    check("2027-03-15 at the time of day shown", (beep == SOUND_ACK) && (f.year == 2027) && (f.month == 3) &&
                                                 (f.day == 15) && (f.hour == 8) && (f.minute == 0) &&
                                                 (f.second == 0));
    static const char *const refused[] = {"20241231", "20261301", "20260100", "20260001"};
    for (unsigned i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        int before = sets;
        tap(UI_KEY_GREEN);
        type(refused[i]);
        tap(UI_KEY_GREEN);
        check(refused[i], (beep == SOUND_NACK) && (sets == before));
        tap(UI_KEY_RED);
        tap(UI_KEY_RED);
    }
}

// The location: 6 + 7 digits, UP / DOWN choose the latitude or the longitude, # switches its N / S or E / W; the
// settings' fixed point (degrees in bits 30 - 23, 1/100000 under them, bit 31 south / west); past 90 / 180 refused
static void ri_location(void)
{
    settings.location_lat = 0x7F000000UL;
    open_info();
    page_of(3);
    type("454215");
    type("0756972");
    tap(UI_KEY_HASH);
    screen();
    check("typed: 45.4215N 075.6972W", screen_has("45.4215N") && screen_has("075.6972W"));
    tap(UI_KEY_GREEN);
    check("set", beep == SOUND_ACK);
    check("latitude 45.4215 N", settings.location_lat == ((45u << 23) + 42150));
    check("longitude 75.6972 W", settings.location_lon == ((75u << 23) + 69720 + 0x80000000u));
    screen();
    check_str("its square in the list", screen_value(text(TEXT_LOCATION)), "FN25dk");

    tap(UI_KEY_GREEN);
    screen();
    check("the page shows where it is now", screen_has("45.4215N  75.6972W"));
    type("338688");
    type("1512093");
    tap(UI_KEY_HASH); // the longitude chosen once the latitude is complete: W to E
    tap(UI_KEY_UP);
    tap(UI_KEY_HASH); // N to S
    tap(UI_KEY_GREEN);
    check("33.8688 S", settings.location_lat == ((33u << 23) + 86880 + 0x80000000u));
    check("151.2093 E", settings.location_lon == ((151u << 23) + 20930));
    screen();
    check_str("Sydney: QF56od", screen_value(text(TEXT_LOCATION)), "QF56od");

    tap(UI_KEY_GREEN);
    screen();
    check("opened again: S and E as set", screen_has("00.0000S") && screen_has("000.0000E"));
    tap(UI_KEY_HASH);
    screen();
    check("#: N, the longitude kept", screen_has("00.0000N") && screen_has("000.0000E"));
    tap(UI_KEY_RED);
    check("nothing typed, RED: the list", on_list());
    settings.location_lat = (45u << 23) + 42150; // set elsewhere (the GPS): N, W
    settings.location_lon = (75u << 23) + 69720 + 0x80000000u;
    tap(UI_KEY_GREEN);
    screen();
    check("opened again after the GPS set it: N and W", screen_has("00.0000N") && screen_has("000.0000W"));
    uint32_t lat = settings.location_lat;
    uint32_t lon = settings.location_lon;
    type("910000");
    type("0000000");
    tap(UI_KEY_GREEN);
    check("91 N: refused", (beep == SOUND_NACK) && (settings.location_lat == lat) && (settings.location_lon == lon));
    tap(UI_KEY_RED);
    type("450000");
    type("1810000");
    tap(UI_KEY_HASH);
    screen();
    check("typed: 181.0000E", screen_has("181.0000E"));
    tap(UI_KEY_GREEN);
    check("181 E: refused", (beep == SOUND_NACK) && (settings.location_lat == lat) && (settings.location_lon == lon));
}

// The accent colour in a field of the location page (0 the latitude, 1 the longitude): its name, the line under it
// and the cursor are drawn in it only on the field the digits go to (radio_info.c FIELD_Y, FIELD_H, FIELD_GAP)
static int accent_in(int f)
{
    uint16_t accent = theme_colour(THEME_COLOUR_ACCENT);
    int32_t top = HEADER_LINE_Y + 6 + (f * (56 + 8));
    int n = 0;

    for (int32_t y = top; y < top + 56; y++) {
        for (int32_t x = 0; x < FB_WIDTH; x++) {
            n += (lcd_pixel(x, y) == accent);
        }
    }
    return n;
}

static bool chosen(int f)
{
    theme_set(theme_id(0)); // the colours: all 0 without a theme
    screen();
    return (accent_in(f) > 0) && (accent_in(1 - f) == 0);
}

// The location's keys: opened on the latitude alone; UP / DOWN choose the field, the digits go into it; a complete
// latitude stays chosen, so # is still its N / S, until the next digit goes on to the longitude; # switches only the
// chosen field's hemisphere; SK2 + DOWN (the old key) only chooses; the hints name #
static void ri_location_keys(void)
{
    settings.location_lat = 0x7F000000UL;
    open_info();
    page_of(3);
    check("opened: the latitude chosen alone", chosen(0));
    check("the hints: #: N/S, #: E/W", screen_has(text(TEXT_UI_HASH_N_S)) && screen_has(text(TEXT_UI_HASH_E_W)));
    tap(UI_KEY_DOWN);
    check("DOWN: the longitude", chosen(1));
    tap(UI_KEY_UP);
    check("UP: the latitude", chosen(0));

    tap(UI_KEY_HASH);
    screen();
    check("# on the latitude: S, E kept", screen_has("00.0000S") && screen_has("000.0000E"));
    tap(UI_KEY_DOWN);
    tap(UI_KEY_HASH);
    screen();
    check("# on the longitude: W, S kept", screen_has("00.0000S") && screen_has("000.0000W"));
    tap(UI_KEY_HASH);
    tap(UI_KEY_UP);
    tap(UI_KEY_HASH);
    sk2_tap(UI_KEY_DOWN);
    screen();
    check("SK2 + DOWN only chooses: N, E", chosen(1) && screen_has("00.0000N") && screen_has("000.0000E"));
    tap(UI_KEY_UP);
    type("338688");
    check("the latitude complete: still chosen", chosen(0));
    tap(UI_KEY_HASH);
    screen();
    check("# right after it: the latitude's S, the longitude's E kept", screen_has("33.8688S") &&
                                                                        screen_has("000.0000E"));
    type("1");
    check("the next digit: into the longitude, chosen", chosen(1) && screen_has("1"));
    tap(UI_KEY_RED);
    check("RED: cleared, the latitude chosen", chosen(0) && (strcmp(soft_right(), text(TEXT_UI_BACK)) == 0));
    tap(UI_KEY_HASH); // back to N (RED keeps the hemispheres)
    tap(UI_KEY_DOWN);

    type("0756972"); // the longitude first, then the latitude
    tap(UI_KEY_UP);
    type("4542");
    check("the latitude still chosen while incomplete", chosen(0));
    type("15");
    check("both complete: the latitude still chosen", chosen(0));
    type("9");
    check("a digit with both complete: ignored, the latitude still chosen", chosen(0));
    tap(UI_KEY_GREEN);
    check("set in either order, a digit past a complete field ignored",
          (beep == SOUND_ACK) && (settings.location_lat == ((45u << 23) + 42150)) &&
              (settings.location_lon == ((75u << 23) + 69720)));
}

// Erasing: LEFT and the knob back erase in the chosen field; on an empty longitude they go back to the latitude and
// erase its last digit; RED clears both fields and chooses the latitude again; with no location set the page opens
// N / E, not as switched before
static void ri_location_erase(void)
{
    settings.location_lat = 0x7F000000UL;
    open_info();
    page_of(3);
    type("4542150");
    check("a digit after the latitude: the longitude chosen", chosen(1));
    tap(UI_KEY_LEFT);
    check("LEFT erases it, the longitude still chosen", chosen(1));
    tap(UI_KEY_LEFT);
    check("LEFT on the empty longitude: back to the latitude", chosen(0));
    type("9");
    type("07");
    rotary(-1);
    type("756972");
    tap(UI_KEY_GREEN);
    check("45.4219 N, 75.6972 E: the erased digits typed again",
          (beep == SOUND_ACK) && (settings.location_lat == ((45u << 23) + 42190)) &&
              (settings.location_lon == ((75u << 23) + 69720)));

    settings.location_lat = 0x7F000000UL;
    tap(UI_KEY_GREEN);
    type("4542150");
    tap(UI_KEY_HASH);
    tap(UI_KEY_UP);
    tap(UI_KEY_HASH);
    tap(UI_KEY_RED);
    screen();
    check("RED: nothing typed, the latitude chosen", chosen(0) && (strcmp(soft_right(), text(TEXT_UI_BACK)) == 0));
    tap(UI_KEY_RED);
    check("RED again: the list", on_list());
    tap(UI_KEY_GREEN);
    screen();
    check("no location set: opened N / E", screen_has("00.0000N") && screen_has("000.0000E"));
}

// The time and date pages share the entry: # and UP / DOWN do nothing there
static void ri_time_keys(void)
{
    open_info();
    page_of(1);
    type("1345");
    screen();
    uint32_t before = frame_hash();
    tap(UI_KEY_HASH);
    tap(UI_KEY_UP);
    tap(UI_KEY_DOWN);
    screen();
    check("time: #, UP, DOWN change nothing", frame_hash() == before);
    type("07");
    tap(UI_KEY_GREEN);
    check("then set", (beep == SOUND_ACK) && (sets == 1));
}

static uint32_t frame_hash(void)
{
    uint32_t h = 0x811C9DC5;
    for (int32_t y = 0; y < FB_HEIGHT; y++) {
        for (int32_t x = 0; x < FB_WIDTH; x++) {
            h = (h ^ lcd_pixel(x, y)) * 0x01000193;
        }
    }
    return h;
}

static uint32_t graph_drawn(void)
{
    screen();
    return frame_hash();
}

// The battery graph: now, the 7 V and 8 V lines; LEFT / RIGHT and the knob between bars and dots; the newest samples
// that fit (94); GREEN or RED back
static void ri_graph(void)
{
    theme_set(theme_id(0)); // the colours, for the pixels
    history_count = 120;
    for (int i = 0; i < history_count; i++) {
        history[i] = (uint8_t)(82 - i / 8);
    }
    volts_x10 = 71;
    open_info();
    page_of(4);
    check("now: 7.1 V, 80 %", screen_has("7.1V  80%"));
    check("the 7 V and 8 V lines", screen_has("7V") && screen_has("8V"));
    uint32_t bars = graph_drawn();
    tap(UI_KEY_RIGHT);
    uint32_t dots = graph_drawn();
    check("RIGHT: dots, not bars", dots != bars);
    rotary(1);
    check("the knob: bars again", graph_drawn() == bars);
    tap(UI_KEY_LEFT);
    check("LEFT: dots again", graph_drawn() == dots);
    tap(UI_KEY_LEFT);
    check("RIGHT, the knob, LEFT: still the graph", !on_list());

    // the same picture from the newest 94 alone: the oldest 26 not drawn; another history, another picture
    uint8_t all[120];
    memcpy(all, history, sizeof(all));
    memmove(history, &all[26], 94);
    history_count = 94;
    check("the newest 94 samples drawn", graph_drawn() == bars);
    memset(history, 70, 94);
    check("the samples drawn", graph_drawn() != bars);
    tap(UI_KEY_GREEN);
    check("GREEN: the list", on_list());
    tap(UI_KEY_GREEN);
    tap(UI_KEY_RED);
    check("RED: the list", on_list());
    hold(UI_KEY_RED);
    check("RED held: home", ui_unit_depth() == 1);
}

// Known fault: 2026-02-31 is taken (only day > 31 is refused) and the clock set to 3 March, a date not typed
static void ri_impossible_date(void)
{
    datetime_fields_t f;

    open_info();
    page_of(2);
    type("20260231");
    screen();
    check("typed: 2026-02-31", screen_has("2026-02-31"));
    tap(UI_KEY_GREEN);
    fields(fake_utc + (uint32_t)EDT, &f);
    check("31 February refused", beep == SOUND_NACK);
    check("the clock not moved to 3 March", (sets == 0) && !((f.month == 3) && (f.day == 3)));
}

// A location typed is marked to be saved, then saved at once: settings_save_if_changed() writes only settings marked
// changed, and so does the save at power off (settings clean before, so nothing else carries it)
static void ri_location_kept(void)
{
    settings.location_lat = 0x7F000000UL;
    fake_settings_dirty = false;
    open_info();
    page_of(3);
    type("454215");
    type("0756972");
    int saves = fake_settings_saves;
    tap(UI_KEY_GREEN);
    check("set in the settings", (beep == SOUND_ACK) && (settings.location_lat == ((45u << 23) + 42150)) &&
                                 (settings.location_lon == ((75u << 23) + 69720)));
    check("marked to be saved, and saved", fake_settings_saves == saves + 1);
}

// Known fault: a latitude of 90.5 is taken (only the degrees are checked against 90): a place past the pole, sent in
// APRS beacons
static void ri_location_past_pole(void)
{
    settings.location_lat = 0x7F000000UL;
    open_info();
    page_of(3);
    type("905000");
    type("0000000");
    screen();
    check("typed: 90.5000N", screen_has("90.5000N"));
    tap(UI_KEY_GREEN);
    check("90.5 N refused", beep == SOUND_NACK);
    check("not set to 90.5 N", settings.location_lat != ((90u << 23) + 50000));
}

// Known fault: a longitude of 180.5 E is taken the same way, past the date line
static void ri_location_past_date_line(void)
{
    settings.location_lat = 0x7F000000UL;
    open_info();
    page_of(3);
    type("450000");
    type("1805000");
    screen();
    check("typed: 180.5000E", screen_has("180.5000E"));
    tap(UI_KEY_GREEN);
    check("180.5 E refused", beep == SOUND_NACK);
    check("not set to 180.5 E", settings.location_lon != ((180u << 23) + 50000));
}

const scenario_t radio_info_scenarios[] = {
    {"ri_list", ri_list},
    {"ri_time", ri_time},
    {"ri_time_keys", ri_time_keys},
    {"ri_date", ri_date},
    {"ri_location", ri_location},
    {"ri_location_erase", ri_location_erase},
    {"ri_location_keys", ri_location_keys},
    {"ri_graph", ri_graph},
    {"ri_impossible_date", ri_impossible_date},
    {"ri_location_kept", ri_location_kept},
    {"ri_location_past_date_line", ri_location_past_date_line},
    {"ri_location_past_pole", ri_location_past_pole},
    {NULL, NULL},
};
