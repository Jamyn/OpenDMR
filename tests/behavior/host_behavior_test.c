// Host checks for radio behavior with fake time, RTC, GPS, and UI boundaries.
#include <stdio.h>
#include <string.h>

#include "codeplug.h"
#include "codeplug_text.h"
#include "datetime.h"
#include "extra_options.h"
#include "font_cjk.h"
#include "gps.h"
#include "last_heard_format.h"
#include "position.h"
#include "rtc.h"
#include "settings.h"
#include "systime.h"
#include "text.h"
#include "timezone_db.h"
#include "vox.h"
#include "ysf_hash.h"

settings_t settings;
static uint32_t now, rtc_seconds, timer_ms;
static bool valid_settings, rtc_ok, auto_zone, gps_fix, mapped, contact_exists;
static int32_t mapped_lat, mapped_lon;
static uint32_t mapped_utc;
static int failures;
static unsigned last_heard_events;

const uint8_t timezone_data_start[1], timezone_data_end[1];

uint32_t systime_get_ms(void) { return now; }
bool settings_valid(void) { return valid_settings; }
void rtc_init(void) {}
bool rtc_read(uint32_t *seconds) { *seconds = rtc_seconds; return rtc_ok; }
bool rtc_write(uint32_t seconds) { rtc_seconds = seconds; return rtc_ok; }
bool extra_option(uint32_t bit) { return bit == EXTRA_OPTION_AUTO_TIMEZONE && auto_zone; }
void timezone_db_init(const uint8_t *data, uint32_t size) { (void)data; (void)size; }
void ui_timer_start(uint32_t ms) { timer_ms = ms; }
void ui_timer_stop(void) { timer_ms = 0; }

bool gps_position(int32_t *lat, int32_t *lon)
{
    *lat = 123456;
    *lon = -654321;
    return gps_fix;
}

bool timezone_db_offset(uint32_t utc, int32_t lat, int32_t lon, int32_t *offset)
{
    mapped_utc = utc;
    mapped_lat = lat;
    mapped_lon = lon;
    *offset = -18000;
    return mapped;
}

const char *text(text_id_t id)
{
    switch (id) {
        case TEXT_UI_MINUTES_SHORT: return "min";
        case TEXT_UI_HOURS_SHORT: return "h";
        case TEXT_ALL: return "All";
        default: return "?";
    }
}

uint16_t font_cjk_gb2312_to_unicode(uint8_t first, uint8_t second)
{
    if (first == 0xD6 && second == 0xD0) {
        return 0x4E2D; // GB2312 D6D0 is 中.
    }
    if (first == 0xA1 && second == 0xE8) {
        return 0x00A4; // GB2312 A1E8 is the currency sign.
    }
    return 0;
}

int codeplug_contact_find(uint32_t id, int type, int timeslot)
{
    return contact_exists && id == 123 && type == CODEPLUG_CALL_PRIVATE && timeslot == 0 ? 1 : 0;
}

bool codeplug_get_contact(int index, codeplug_contact_t *contact)
{
    memset(contact->name, 0xFF, sizeof(contact->name));
    memcpy(contact->name, "Saved", 5);
    return index == 1;
}

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}

bool ui_post(const ui_event_t *event)
{
    check("last-heard posts the expected data event", event->type == UI_EVENT_DATA && event->what == UI_DATA_LAST_HEARD);
    last_heard_events++;
    return true;
}

static void check_text(const char *what, const char *got, const char *want)
{
    if (strcmp(got, want) != 0) {
        printf("FAIL %s: got [%s], expected [%s]\n", what, got, want);
        failures++;
    }
}

static void coordinates(void)
{
    char out[32];
    int32_t lat, lon;
    uint32_t metres;
    uint16_t bearing;
    check("settings without a location cannot supply a position", !position_own(&lat, &lon));
    valid_settings = true;
    settings.location_lat = 0x7F000000;
    check("the erased-location sentinel does not supply a position", !position_own(&lat, &lon));
    position_format(out, sizeof(out), -3460370, -5838160);
    check_text("full southwest coordinates", out, "34.6037S 58.3816W");
    position_format_short(out, sizeof(out), 1234567, 5678901);
    check_text("compact northeast coordinates", out, "12.34N 56.78E");

    // A settings field uses a sign bit, degrees, then fractional digits in units of 1e-5.
    settings.location_lat = 0x80000000u | (34u << 23) | 60370u;
    settings.location_lon = (58u << 23) | 38160u;
    check("stored signed coordinates decode", position_own(&lat, &lon) && lat == -3460370 && lon == 5838160);
    settings.location_lat = settings.location_lon = 0;
    position_range(0, 0, 0, -100000, &metres, &bearing);
    check("one equatorial degree west is about 111195 metres at 270 degrees", metres == 111195 && bearing == 270);
    position_format(out, sizeof(out), 0, 100);
    check_text("short distance uses metres", out, "111 m E");
    position_format_short(out, sizeof(out), 0, 2000);
    check_text("nearby compact distance uses a fractional kilometre", out, "2.2km E");
    position_format(out, sizeof(out), 100000, 0);
    check_text("long distance uses whole kilometres", out, "111 km N");
}

static void clock_behavior(void)
{
    char out[16] = "";
    check("unset RTC cannot format time", !datetime_format_local_time(out, sizeof(out)));
    rtc_ok = true;
    rtc_seconds = 1735689600u; // 2025-01-01 00:00:00 UTC
    now = UINT32_MAX - 499;
    datetime_init();
    now = 500;
    check("software clock advances through the milliseconds wrap", datetime_now() == 1735689601u);
    check("invalid settings show UTC", datetime_shown_is_utc());
    check("valid UTC can be formatted", datetime_format_local_time(out, sizeof(out)));
    check_text("UTC just after midnight", out, "00:00");
    valid_settings = true;
    settings.timezone = 0x80 | 62; // UTC-00:30
    check("local-time setting uses a signed half-hour offset", !datetime_shown_is_utc() &&
          datetime_local_offset(datetime_now()) == -1800 && datetime_format_local_time(out, sizeof(out)));
    check_text("negative offset crosses midnight", out, "23:30");

    auto_zone = gps_fix = mapped = true;
    check("GPS fix is converted from 1e-4 to 1e-5 for timezone lookup",
          datetime_local_offset(1735689601u) == -18000 && mapped_utc == 1735689601u &&
          mapped_lat == 1234560 && mapped_lon == -6543210);
    gps_fix = false;
    settings.location_lat = (12u << 23) | 34567u;
    settings.location_lon = 0x80000000u | (65u << 23) | 43210u;
    check("saved position supplies timezone when GPS has no fix",
          datetime_local_offset(1735689601u) == -18000 && mapped_lat == 1234567 && mapped_lon == -6543210);
    mapped = false;
    check("failed lookup falls back to the manual offset", datetime_local_offset(1735689601u) == -1800);

    datetime_fields_t leap = {.year = 2024, .month = 2, .day = 29, .hour = 12, .minute = 34, .second = 56};
    const uint32_t leap_utc = 1709210096u;
    check("leap day encodes to known Unix time", datetime_from_fields(&leap) == leap_utc);
    datetime_fields_t decoded;
    datetime_to_fields(leap_utc, &decoded);
    check("known Unix time decodes to leap day", decoded.year == 2024 && decoded.month == 2 &&
          decoded.day == 29 && decoded.hour == 12 && decoded.minute == 34 && decoded.second == 56);
    check("setting the clock writes the RTC and resets its base",
          datetime_set(leap_utc) && rtc_seconds == leap_utc && datetime_now() == leap_utc);
}

// 50 days without a time source, the clock read each second as the input task does: it counts on through the 1 ms
// timer's 2^32 wrap (49.7 days after the start)
static void clock_uptime(void)
{
    rtc_ok = true;
    rtc_seconds = 1735689600u; // 2025-01-01 00:00:00 UTC
    now = 1000;
    datetime_init();

    uint32_t last = datetime_now();
    bool steady = (last == 1735689600u);

    for (uint32_t s = 0; s < 50u * 86400u; s++) {
        now += 1000;
        uint32_t t = datetime_now();
        steady = steady && (t == last + 1);
        last = t;
    }
    check("the clock counts on through 49.7 days of uptime", steady && (last == 1735689600u + 50u * 86400u));
}

static void voice_trigger(void)
{
    vox_reset(2 * VOX_SAMPLE_MS);
    check("first settling sample is ignored", !vox_sample(200, 5, 1));
    check("last settling sample is ignored", !vox_sample(200, 5, 1));
    check("one loud sample cannot trigger", !vox_sample(200, 5, 1));
    check("quiet sample breaks the consecutive pair", !vox_sample(0, 5, 1));
    check("fresh first loud sample cannot trigger", !vox_sample(200, 5, 1));
    check("second consecutive loud sample triggers", vox_sample(200, 5, 1));
    check("quieter speech holds an active trigger", vox_sample(90, 5, 1));
    for (int i = 0; i < 5; i++) {
        check("half-second tail holds on quiet input", vox_sample(0, 5, 1));
    }
    check("next quiet sample releases after the tail", !vox_sample(0, 5, 1));
    vox_reset(0);
    check("reset clears the trigger and attack history", !vox_sample(200, 5, 1));
}

static void hash_gesture(void)
{
    const ui_event_t press = {.type = UI_EVENT_KEY_PRESS, .key = UI_KEY_HASH};
    const ui_event_t release = {.type = UI_EVENT_KEY_RELEASE, .key = UI_KEY_HASH};
    const ui_event_t timer = {.type = UI_EVENT_TIMER};
    const ui_event_t other = {.type = UI_EVENT_KEY_PRESS, .key = UI_KEY_UP};
    const ui_event_t side = {.type = UI_EVENT_KEY_PRESS, .key = UI_KEY_HASH, .modifiers = UI_MODIFIER_SK1};

    now = 100;
    check("other modes and active scans bypass the gesture",
          ysf_hash_event(&press, false, false, true) == YSF_HASH_NO &&
          ysf_hash_event(&press, true, true, true) == YSF_HASH_NO);
    check("side-key chord bypasses the gesture", ysf_hash_event(&side, true, false, true) == YSF_HASH_NO);
    check("VFO press defers the single action for 400 ms",
          ysf_hash_event(&press, true, false, true) == YSF_HASH_WAIT && timer_ms == 400);
    now = 500;
    check("VFO second press at the boundary triggers double action",
          ysf_hash_event(&press, true, false, true) == YSF_HASH_DOUBLE && timer_ms == 0);
    check("stale timer cannot emit a second action", ysf_hash_event(&timer, true, false, false) == YSF_HASH_NO);

    check("channel release can start the gesture", ysf_hash_event(&release, true, false, true) == YSF_HASH_WAIT);
    now = 900;
    check("timer delivers one single action", ysf_hash_event(&timer, true, false, false) == YSF_HASH_SINGLE &&
          ysf_hash_event(&timer, true, false, false) == YSF_HASH_NO);
    check("new press starts a new window", ysf_hash_event(&press, true, false, true) == YSF_HASH_WAIT);
    check("another key cancels the pending action",
          ysf_hash_event(&other, true, false, false) == YSF_HASH_NO && timer_ms == 0 &&
          ysf_hash_event(&timer, true, false, false) == YSF_HASH_NO);
}

static void caller_and_codeplug_text(void)
{
    char out[32];
    last_heard_entry_t entry = {.id = 123, .time_ms = UINT32_MAX - 59999};
    last_heard_format_caller(&entry, out, sizeof(out));
    check_text("unknown caller uses numeric ID", out, "ID:123");
    contact_exists = true;
    last_heard_format_caller(&entry, out, sizeof(out));
    check_text("stored contact fills in an empty caller", out, "Saved");
    strcpy(entry.text, "N0CALL DMR ID:123");
    strcpy(entry.talker_alias, "K0ABC Alex Name");
    last_heard_format_caller(&entry, out, sizeof(out));
    check_text("database priority prefers the callsign", out, "N0CALL");
    settings.contact_display_priority = 2;
    last_heard_format_caller(&entry, out, sizeof(out));
    check_text("talker alias priority displays callsign and first name", out, "K0ABC Alex");
    last_heard_format_elapsed(&entry, 0, out, sizeof(out));
    check_text("elapsed minutes survive timer wrap", out, "1 min");
    last_heard_format_elapsed(&entry, entry.time_ms + 3600000u, out, sizeof(out));
    check_text("sixty minutes switches to hours", out, "1 h");
    last_heard_format_elapsed(&entry, entry.time_ms + 3600000000u, out, sizeof(out));
    check_text("elapsed display caps very old entries", out, "999 h");

    const char name[] = {'A', (char)0xD6, (char)0xD0, (char)0xA1, (char)0xE8, (char)0xFE, (char)0xFF, 'X'};
    codeplug_text_name(name, sizeof(name), out, sizeof(out));
    check_text("name formatting encodes both UTF-8 lengths and stops at padding", out, "A\xE4\xB8\xAD\xC2\xA4?");
    codeplug_text_name(name, sizeof(name), out, 4);
    check_text("small output buffer preserves a complete character", out, "A");
    codeplug_text_nac(CODEPLUG_P25_NAC_RX_ANY, out, sizeof(out));
    check_text("wildcard NAC is formatted as All", out, "NAC All");
    codeplug_text_nac(0x293, out, sizeof(out));
    check_text("ordinary NAC prints in hexadecimal", out, "NAC 293");
}

static void caller_history(void)
{
    last_heard_entry_t entry = {0};
    check("empty history and negative positions cannot be read",
          last_heard_count() == 0 && !last_heard_get(0, &entry) && !last_heard_get(-1, &entry));
    last_heard_set_talker_alias(42, "Unknown");
    last_heard_set_location(42, 12, -34);
    check("unknown caller metadata emits no notification", last_heard_events == 0);

    last_heard_add(1, 9, 0, "First");
    last_heard_set_talker_alias(1, "Alias");
    last_heard_set_location(1, 1234, -5678);
    for (uint32_t id = 2; id <= LAST_HEARD_MAX; id++) {
        last_heard_add(id, 9, 0, NULL);
    }
    check("history is full with oldest caller last",
          last_heard_count() == LAST_HEARD_MAX && last_heard_get(LAST_HEARD_MAX - 1, &entry) && entry.id == 1);

    now = 1234;
    last_heard_add(1, 91, 1, NULL);
    check("repeat caller moves to front without increasing count",
          last_heard_count() == LAST_HEARD_MAX && last_heard_get(0, &entry) && entry.id == 1 &&
          entry.tg_or_pc == 91 && entry.timeslot == 1 && entry.time_ms == now);
    check("repeat caller retains text, alias and position",
          strcmp(entry.text, "First") == 0 && strcmp(entry.talker_alias, "Alias") == 0 &&
          entry.has_location && entry.latitude_e5 == 1234 && entry.longitude_e5 == -5678);

    last_heard_add(LAST_HEARD_MAX + 1, 9, 0, NULL);
    check("new caller takes front with clean metadata",
          last_heard_get(0, &entry) && entry.id == LAST_HEARD_MAX + 1 &&
          !entry.has_location && !entry.text[0] && !entry.talker_alias[0]);
    check("oldest caller was evicted without displacing the refreshed caller",
          last_heard_get(LAST_HEARD_MAX - 1, &entry) && entry.id == 3 &&
          last_heard_get(1, &entry) && entry.id == 1);
    last_heard_clear();
    check("clear empties history and posts a change",
          last_heard_count() == 0 && !last_heard_get(0, &entry) && last_heard_events == LAST_HEARD_MAX + 5);
}

// dmr_ids.c's rule with the P25 lookup on (its default, #126): DMR and P25 callers looked up, the others not
bool dmr_ids_lookup_for(uint8_t mode)
{
    return (mode == CODEPLUG_MODE_DMR) || (mode == CODEPLUG_MODE_P25);
}

int main(int argc, char **argv)
{
    if ((argc < 2) || (argc > 3)) { // [--no-dump]: nothing else is printed anyway (testlib/known_fault.py)
        return 2;
    }
    if (strcmp(argv[1], "position") == 0) {
        coordinates();
    } else if (strcmp(argv[1], "clock") == 0) {
        clock_behavior();
    } else if (strcmp(argv[1], "clock_uptime") == 0) {
        clock_uptime();
    } else if (strcmp(argv[1], "vox") == 0) {
        voice_trigger();
    } else if (strcmp(argv[1], "hash") == 0) {
        hash_gesture();
    } else if (strcmp(argv[1], "text") == 0) {
        caller_and_codeplug_text();
    } else if (strcmp(argv[1], "history") == 0) {
        caller_history();
    } else {
        return 2;
    }
    printf("END %d\n", failures);
    return failures != 0;
}
