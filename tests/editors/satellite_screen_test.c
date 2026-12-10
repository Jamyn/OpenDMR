// The satellite screen (src/app/satellite_screen.c) over the real predictions (satellite.c, checked against an
// independent orbit model in tests/position): the keps as the CPS writes them in the flash, Ottawa from the settings.
// What it needs first; the list of the passes in time order; the passes kept from one visit to the next and the track
// worked out once a pass (#104); a pass: its Doppler corrected channel, the kinds of frequencies, the PTT (voice, or an
// APRS beacon through the satellite, #55), the squelch; the passes of a satellite; the list's # filter by maximum
// elevation and the pass's signal view (#438).
#include <stdlib.h>

#include "harness.h"
#include "keps_record.h"
#include "satellite_fakes.h"
#include "settings_fakes.h"

#include "datetime.h"
#include "extra_options.h"
#include "lock_screen.h"
#include "satellite.h"
#include "satellite_screen.h"
#include "settings.h"
#include "theme.h"
#include "widgets.h"

#define KEPS_AT   0xF0000u    // in the stub flash, past the codeplug
#define NOW       1775822400u // 2026-04-10 12:00 UTC: near the keps' epochs
#define EDT       (-4 * 3600)
#define OTTAWA_LAT 45.4215
#define OTTAWA_LON -75.6972

// The ISS's published example TLE moved to 2026 (as tests/position/satellite_test.c)
static const tle_t ISS = {
    "ISS",
    "1 25544U 98067A   26100.51782528 -.00002182  00000-0 -11606-4 0  2927",
    "2 25544  51.6416 247.4627 0006703 130.5360 325.0288 15.72125391563537",
};
// SO-50-like, its epoch the same day
static const tle_t SO50 = {
    "SO50",
    "1 27607U 02058C   26100.00000000  .00000500  00000-0  80000-4 0  9990",
    "2 27607  64.5500 200.0000 0050000 150.0000 210.0000 14.80000000 10000",
};

static int depth_before;

// ISS: voice 145.800 down / 145.990 up with 67.0 Hz, APRS 145.825; SO50: 436.795 / 145.850 without a tone (0xFFFF),
// no APRS; both "CW Rx" 435.000 (keps_record())
static void keps(void)
{
    uint8_t r[KEPS_RECORD];

    keps_record(r, &ISS, 145800000, 145990000, 670, 145825000, 145825000);
    fw_put(KEPS_AT, r, sizeof(r));
    keps_record(r, &SO50, 436795000, 145850000, 0xFFFF, 0, 0);
    fw_put(KEPS_AT + KEPS_RECORD, r, sizeof(r));
    memset(r, 0xFF, sizeof(r));
    fw_put(KEPS_AT + 2 * KEPS_RECORD, r, sizeof(r));
    fake_keps_address = KEPS_AT;
}

static void place(double lat, double lon)
{
    settings.location_lat = location_fixed(lat);
    settings.location_lon = location_fixed(lon);
}

static void ready(void)
{
    keps();
    place(OTTAWA_LAT, OTTAWA_LON);
    fake_utc = NOW;
    fake_shown_offset = EDT;
}

static void open_screen(void)
{
    depth_before = ui_unit_depth();
    ui_push(&satellite_screen, NULL);
}

static bool on_screen(void) { return ui_unit_depth() == depth_before + 1; }

// The timer until the list shows; the timers it took (-1: never)
static int predict(void)
{
    for (int n = 0; n < 2000; n++) {
        screen();
        if (!screen_has(text(TEXT_PREDICTING))) {
            return n;
        }
        timer();
    }
    return -1;
}

typedef struct {
    int sat;
    int pass;
} entry_t;

// t drawn in two-line row row of the list (list_view_draw_row2(): the name at its top, the value centred)
static bool in_row(int row, const char *t)
{
    int top = LIST_VIEW_TOP + (row * LIST_VIEW_ROW2_HEIGHT);
    for (int i = 0; i < shown_count; i++) {
        if ((strcmp(shown[i].text, t) == 0) && (shown[i].y >= top) && (shown[i].y < top + LIST_VIEW_ROW2_HEIGHT)) {
            return true;
        }
    }
    return false;
}

// The passes of both in time order (an independent sort)
static int entries(entry_t *out)
{
    int n = 0;
    for (int s = 0; s < satellite_count(); s++) {
        for (int p = 0; p < satellite_pass_count(s); p++) {
            out[n++] = (entry_t){s, p};
        }
    }
    for (int i = 1; i < n; i++) {
        for (int j = i; (j > 0) && (satellite_pass(out[j - 1].sat, out[j - 1].pass)->aos >
                                    satellite_pass(out[j].sat, out[j].pass)->aos); j--) {
            entry_t t = out[j];
            out[j] = out[j - 1];
            out[j - 1] = t;
        }
    }
    return n;
}

// The passes above threshold degrees at their maximum, in time order (entries() filtered here)
static int entries_above(entry_t *out, int threshold)
{
    entry_t all[SATELLITE_MAX * SATELLITE_PASSES];
    int n = entries(all);
    int m = 0;

    for (int i = 0; i < n; i++) {
        if (satellite_max_elevation(all[i].sat, all[i].pass) > threshold) {
            out[m++] = all[i];
        }
    }
    return m;
}

// The list the screen opens on: #508 filtered by the threshold when it is over 0
static int listed(entry_t *out)
{
    return (fake_sat_elevation > 0) ? entries_above(out, fake_sat_elevation) : entries(out);
}

static void hhmm(uint32_t utc, char *out, size_t size)
{
    uint32_t local = utc + (uint32_t)EDT;
    snprintf(out, size, "%02u:%02u", (unsigned)((local / 3600) % 24), (unsigned)((local / 60) % 60));
}

// The name as stored: 8 characters, padded with spaces by the CPS (write_keps.py; aprs.c named() ignores them)
#define ISS_NAME  "ISS     "
#define SO50_NAME "SO50    "

// a text drawn beginning with p (screen_has() matches whole texts)
// A tone's chip: "67.0 Hz" (a frequency's "MHz" is not one)
static bool tone_shown(void)
{
    for (int i = 0; i < shown_count; i++) {
        size_t n = strlen(shown[i].text);

        if ((n > 3) && (strcmp(&shown[i].text[n - 3], " Hz") == 0)) {
            return true;
        }
    }
    return false;
}

static const codeplug_channel_t *tuned(void) { return satellite_screen.channel(); }

// Hz to the channel's 10 Hz, within 500 Hz (the screen's retune step)
static bool near_10hz(uint32_t ch, uint32_t hz)
{
    int32_t d = (int32_t)ch - (int32_t)(hz / 10);
    return (d >= -50) && (d <= 50);
}

// The first pass of satellite sat in the list: selected and opened
static void open_pass_of(int sat)
{
    entry_t e[SATELLITE_MAX * SATELLITE_PASSES];
    int n = listed(e);
    int at = 0;
    while ((at < n) && (e[at].sat != sat)) {
        at++;
    }
    for (int i = 0; i < at; i++) {
        tap(UI_KEY_DOWN);
    }
    tap(UI_KEY_GREEN);
}

/* ---- the scenarios ---- */

// Without the clock, the place or the keps: what is missing, BACK
static void sat_not_ready(void)
{
    keps();
    place(OTTAWA_LAT, OTTAWA_LON);
    fake_utc = DATETIME_VALID_MIN - 1;
    open_screen();
    screen();
    check("no clock: the time not set", screen_has(text(TEXT_TIME)) && screen_has(text(TEXT_NOT_SET)));
    check("no clock: nothing predicted", !ui_unit_timer_running());
    check_str("BACK", soft_right(), text(TEXT_UI_BACK));
    tap(UI_KEY_RED);
    check("RED: left", !on_screen());

    fake_utc = NOW;
    settings.location_lat = 0x7F000000UL; // position.c LOCATION_UNSET
    open_screen();
    screen();
    check("no place: the location not set", screen_has(text(TEXT_LOCATION)) && screen_has(text(TEXT_NOT_SET)));
    tap(UI_KEY_RED);

    place(OTTAWA_LAT, OTTAWA_LON);
    fake_keps_address = 0;
    open_screen();
    screen();
    check("no keps: load them with the CPS", screen_has(text(TEXT_LIST_EMPTY)) && screen_has(text(TEXT_UI_NO_KEPS)));
    tap(UI_KEY_GREEN);
    check("no keps: GREEN does nothing", on_screen());
    tap(UI_KEY_RED);
}

// #104: predicted on the first visit (a progress bar, several steps), then kept: the list at once on the next visit;
// predicted again when the place changes
static void sat_kept(void)
{
    ready();
    open_screen();
    screen();
    check("first visit: predicting", screen_has(text(TEXT_PREDICTING)));
    tap(UI_KEY_GREEN);
    check("GREEN while predicting: nothing opened", on_screen());
    int steps = predict();
    check("first visit: predicted in several steps", steps > 1);
    check("then the list", screen_has(ISS_NAME) || screen_has(SO50_NAME));
    tap(UI_KEY_RED);
    check("left", !on_screen());

    fake_utc = NOW + 600;
    open_screen();
    screen();
    check("#104: the next visit: the list at once", !screen_has(text(TEXT_PREDICTING)) &&
                                                    (screen_has(ISS_NAME) || screen_has(SO50_NAME)));
    int32_t in = (int32_t)(ui_unit_timer_due() - fake_now_ms()); // the clock moves 10 ms a read
    check("#104: refreshed each second, not predicting", ui_unit_timer_running() && (in >= 980) && (in <= 1000));
    tap(UI_KEY_RED);

    place(43.6532, -79.3832); // Toronto
    open_screen();
    screen();
    check("another place: predicted again", screen_has(text(TEXT_PREDICTING)));
    check("and done", predict() > 0);
    tap(UI_KEY_RED);
}

// The passes of all the satellites in time order: the satellite, its start (local time), its maximum and length;
// UP / DOWN go round; a pass on now: "In pass" and the time left. The threshold 0: the filter off (#508)
static void sat_list(void)
{
    entry_t e[SATELLITE_MAX * SATELLITE_PASSES];
    char want[48];
    char sub[48];

    ready();
    fake_sat_elevation = 0;
    open_screen();
    predict();
    int n = entries(e);
    check("passes of both satellites, a screen of them", (satellite_pass_count(0) > 0) && (satellite_pass_count(1) > 0) &&
                                                       (n >= LIST_VIEW_ROWS2));
    if (n < LIST_VIEW_ROWS2) {
        return;
    }
    snprintf(want, sizeof(want), "1/%d", n);
    check("the first of them", screen_has(want));
    for (int row = 0; row < LIST_VIEW_ROWS2; row++) {
        const satellite_pass_t *p = satellite_pass(e[row].sat, e[row].pass);
        char what[96];
        hhmm(p->aos, want, sizeof(want));
        snprintf(what, sizeof(what), "row %d: %s at %s", row, satellite_name(e[row].sat), want);
        check(what, in_row(row, satellite_name(e[row].sat)) && in_row(row, want));
        snprintf(sub, sizeof(sub), "%s %d°   %d %s", text(TEXT_MAXIMUM), satellite_max_elevation(e[row].sat, e[row].pass),
                 (int)((p->los - p->aos + 30) / 60), text(TEXT_UI_MINUTES_SHORT));
        snprintf(what, sizeof(what), "row %d: %s", row, sub);
        check(what, in_row(row, sub));
    }
    tap(UI_KEY_UP);
    screen();
    snprintf(want, sizeof(want), "%d/%d", n, n);
    check("UP from the first: the last", screen_has(want));
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN);
    screen();
    snprintf(want, sizeof(want), "2/%d", n);
    check("DOWN twice: round to the second", screen_has(want));

    const satellite_pass_t *first = satellite_pass(e[0].sat, e[0].pass);
    fake_utc = first->aos + 60;
    timer();
    screen();
    uint32_t left = first->los - fake_utc;
    snprintf(sub, sizeof(sub), "%s %d°   %s %u:%02u", text(TEXT_MAXIMUM), satellite_max_elevation(e[0].sat, e[0].pass),
             text(TEXT_UI_TIME_LEFT), (unsigned)(left / 60), (unsigned)(left % 60));
    check("a pass on now: In pass", screen_has(text(TEXT_UI_IN_PASS)));
    check("its time left", screen_has(sub));
    tap(UI_KEY_RED);
}

// A pass: the radio on its Doppler corrected frequencies (the channel of the screen); GREEN the next kind it has;
// the PTT: voice on the transmit screen, on APRS a beacon through it (#55); the squelch on the knob
static void sat_pass(void)
{
    satellite_look_t look;
    char want[48];

    ready();
    open_screen();
    predict();
    open_pass_of(0); // ISS
    screen();
    check("the ISS, its voice frequencies", screen_has(ISS_NAME) && screen_has(text(TEXT_VOICE_PROMPT_LEVEL_1)));
    satellite_look(0, datetime_now(), &look);
    const codeplug_channel_t *ch = tuned();
    check("tuned: FM, wide", ch && (ch->mode == CODEPLUG_MODE_FM) && (ch->flag4 & 0x02) && !(ch->flag4 & 0x04));
    check("received on 145.800 corrected", ch && near_10hz(ch->rx_freq, look.rx_hz[SATELLITE_FREQ_VOICE]) &&
                                           (look.rx_hz[SATELLITE_FREQ_VOICE] != 145800000));
    check("sent on 145.990 corrected", ch && near_10hz(ch->tx_freq, look.tx_hz[SATELLITE_FREQ_VOICE]));
    check_int("with its 67.0 Hz", ch ? ch->tx_tone : -1, 670);
    check_int("the squelch: the main firmware's satellite channel", ch ? ch->sql : -1, 10);
    snprintf(want, sizeof(want), "%lu.%04lu", (unsigned long)(look.rx_hz[0] / 1000000),
             (unsigned long)((look.rx_hz[0] % 1000000) / 100));
    check("the receive frequency shown", screen_has(want));
    snprintf(want, sizeof(want), "67.0 Hz"); // its chip
    check("the tone shown", screen_has(want));
    check("not in pass: no azimuth", screen_has("--"));

    tap(UI_KEY_GREEN);
    screen();
    satellite_look(0, datetime_now(), &look);
    check("GREEN: APRS", screen_has(text(TEXT_APRS)) && near_10hz(tuned()->rx_freq, look.rx_hz[SATELLITE_FREQ_APRS]));
    check("#55: the beacon on the APRS uplink 145.825 corrected, not the voice one",
          (tuned()->tx_freq == look.tx_hz[SATELLITE_FREQ_APRS] / 10) &&
          !near_10hz(tuned()->tx_freq, look.tx_hz[SATELLITE_FREQ_VOICE]));
    tap(UI_KEY_PTT);
    check("PTT on APRS: a beacon through the ISS", (fake_aprs_satellite_sends == 1) &&
                                                    (strcmp(fake_aprs_satellite, ISS_NAME) == 0));
    check("PTT on APRS: no voice", fake_tx_opens == 0);

    tap(UI_KEY_GREEN);
    screen();
    check("GREEN: CW Rx, receive only", screen_has(text(TEXT_CW_RX)) && (tuned()->flag4 & 0x04));
    check("CW Rx: nothing to send on", tuned()->tx_freq == tuned()->rx_freq);
    tap(UI_KEY_GREEN);
    screen();
    check("GREEN: round to voice", screen_has(text(TEXT_VOICE_PROMPT_LEVEL_1)));

    fake_utc += 120; // the uplink's Doppler moved many 10 Hz steps since it was tuned
    satellite_look(0, datetime_now(), &look);
    check("the uplink moved since it was tuned", tuned()->tx_freq != look.tx_hz[SATELLITE_FREQ_VOICE] / 10);
    tap(UI_KEY_PTT);
    check("PTT on voice: the transmit screen", fake_tx_opens == 1);
    check("named after the ISS", (strcmp(fake_tx_label, ISS_NAME) == 0) && (strcmp(fake_tx_title, text(TEXT_SATELLITE)) == 0));
    check("on the uplink of this moment, set again at the PTT (not within 500 Hz)",
          fake_tx_channel.tx_freq == look.tx_hz[SATELLITE_FREQ_VOICE] / 10);
    check("no APRS beacon", fake_aprs_satellite_sends == 1);

    rotary(3);
    screen();
    snprintf(want, sizeof(want), "60%%"); // the squelch chip
    check("the knob: squelch 13, 60 %", screen_has(want) && (tuned()->sql == 13));
    rotary(20);
    screen();
    snprintf(want, sizeof(want), "100%%"); // the squelch chip
    check("up to 21, 100 %", screen_has(want) && (tuned()->sql == 21));
    rotary(-30);
    screen();
    snprintf(want, sizeof(want), "0%%"); // the squelch chip
    check("down to 1, 0 %", screen_has(want) && (tuned()->sql == 1));
    fake_advance_ms(2100);
    timer();
    screen();
    check("2 s later: no longer shown", !screen_has(want));

    tap(UI_KEY_RED);
    screen();
    check("RED: the list", on_screen() && (strcmp(soft_left(), text(TEXT_UI_SELECT)) == 0) &&
                           screen_has(text(TEXT_SATELLITE)));
    tap(UI_KEY_GREEN);
    hold(UI_KEY_RED);
    check("RED held: home", ui_unit_depth() == 1);
}

// SO50: no tone (0xFFFF), no APRS: GREEN goes from voice to CW Rx
static void sat_pass_no_tone(void)
{
    ready();
    open_screen();
    predict();
    open_pass_of(1);
    screen();
    check("SO50", screen_has(SO50_NAME));
    check_int("no tone sent", tuned()->tx_tone, CODEPLUG_CSS_NONE);
    check("no tone shown", !tone_shown());
    tap(UI_KEY_GREEN);
    screen();
    check("GREEN: no APRS on it, CW Rx", screen_has(text(TEXT_CW_RX)) && !screen_has(text(TEXT_APRS)));
    tap(UI_KEY_PTT);
    check("CW Rx: the PTT sends no beacon", fake_aprs_satellite_sends == 0);
    hold(UI_KEY_RED);

    // A DCS code in the tone's place (bit 15): no CTCSS sent either; new keps: predicted again
    uint8_t r[KEPS_RECORD];
    keps_record(r, &SO50, 436795000, 145850000, 0x8023, 0, 0);
    fw_put(KEPS_AT + KEPS_RECORD, r, sizeof(r));
    open_screen();
    check("new keps: predicted again", predict() > 0);
    open_pass_of(1);
    screen();
    check_int("a DCS code: no tone sent", tuned()->tx_tone, CODEPLUG_CSS_NONE);
    check("a DCS code: no tone shown", !tone_shown());
    hold(UI_KEY_RED);
}

// In a pass: where it is, the time left; the channel follows the Doppler shift within 500 Hz, but not while an APRS
// beacon goes out; #104: the track worked out once a pass, not at each draw
static void sat_in_pass(void)
{
    entry_t e[SATELLITE_MAX * SATELLITE_PASSES];
    satellite_look_t look;
    char want[48];

    ready();
    open_screen();
    predict();
    int n = entries(e);
    int first = 0;
    while ((first < n) && (e[first].sat != 0)) {
        first++;
    }
    check("a pass of the ISS", first < n);
    if (first >= n) {
        return;
    }
    const satellite_pass_t *p = satellite_pass(0, e[first].pass);
    uint32_t aos = p->aos;
    uint32_t los = p->los;
    fake_utc = aos + ((los - aos) / 3);
    timer();
    open_pass_of(0);
    fake_sky_points = 0;
    screen();
    satellite_look(0, datetime_now(), &look);
    // in the pass the header's time left says so, no tag of its own over the azimuth (bf94c35, #348)
    snprintf(want, sizeof(want), "%s %u:%02u", text(TEXT_UI_TIME_LEFT), (unsigned)((los - fake_utc) / 60),
             (unsigned)((los - fake_utc) % 60));
    check("in pass: the time left", screen_has(want));
    check("in pass: no tag of its own", !screen_has(text(TEXT_UI_IN_PASS)));
    snprintf(want, sizeof(want), "%d°", look.elevation);
    check("its elevation now", (look.elevation >= 0) && screen_has(want));
    check("#104: the track worked out on the first draw", fake_sky_points > 2);
    fake_sky_points = 0;
    screen();
    // the screen drawn to hash it, then once per window of what changed (framebuffer.h): the satellite's point placed
    // in each pass, the track kept
    check_int("#104: the next draw: the satellite's point alone", fake_sky_points, ui_unit_draw_passes());
    fake_utc += 5;
    timer();
    fake_sky_points = 0;
    screen();
    check_int("#104: 5 s on, refreshed: still the point alone", fake_sky_points, ui_unit_draw_passes());

    int retunes = 0;
    uint32_t last = tuned()->rx_freq;
    bool close = true;
    for (int s = 0; s < 120; s++) {
        fake_utc++;
        timer();
        satellite_look(0, datetime_now(), &look);
        close = close && near_10hz(tuned()->rx_freq, look.rx_hz[SATELLITE_FREQ_VOICE]);
        retunes += (tuned()->rx_freq != last);
        last = tuned()->rx_freq;
    }
    check("2 minutes: always within 500 Hz of the Doppler", close);
    check("retuned as it moved", retunes >= 2);

    fake_aprs_sending = true;
    for (int s = 0; s < 60; s++) {
        fake_utc++;
        timer();
    }
    satellite_look(0, datetime_now(), &look);
    check("an APRS beacon going out: not retuned", (tuned()->rx_freq == last) &&
                                                  !near_10hz(tuned()->rx_freq, look.rx_hz[SATELLITE_FREQ_VOICE]));
    fake_aprs_sending = false;
    timer();
    check("after it: retuned", near_10hz(tuned()->rx_freq, look.rx_hz[SATELLITE_FREQ_VOICE]));
    hold(UI_KEY_RED);
}

// STAR: the passes of the satellite, its start (local), maximum and length; UP / DOWN and the knob between them
static void sat_passes(void)
{
    char want[48];

    ready();
    open_screen();
    predict();
    open_pass_of(0);
    screen(); // the first pass's track worked out
    tap(UI_KEY_STAR);
    screen();
    int count = satellite_pass_count(0);
    const satellite_pass_t *p = satellite_pass(0, 0);
    datetime_fields_t t;
    datetime_to_fields(p->aos + (uint32_t)EDT, &t);
    snprintf(want, sizeof(want), "1/%d", count);
    check("STAR: the passes of the ISS, the first", screen_has(ISS_NAME) && screen_has(want));
    snprintf(want, sizeof(want), "%02u-%02u  %02u:%02u", t.month, t.day, t.hour, t.minute);
    check("its start, local", screen_has(want));
    snprintf(want, sizeof(want), "%d %s", (int)((p->los - p->aos + 30) / 60), text(TEXT_MINUTES));
    check("its length", screen_has(want));
    tap(UI_KEY_DOWN);
    screen();
    snprintf(want, sizeof(want), "2/%d", count);
    check("DOWN: the second", screen_has(want));
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    screen();
    snprintf(want, sizeof(want), "1/%d", count);
    check("UP twice: stays on the first", screen_has(want));
    rotary(10);
    screen();
    snprintf(want, sizeof(want), "%d/%d", count, count);
    check("the knob: up to the last", screen_has(want));

    fake_sky_points = 0;
    tap(UI_KEY_STAR);
    screen();
    check("STAR: that pass, its track worked out again", screen_has(text(TEXT_VOICE_PROMPT_LEVEL_1)) &&
                                                         (fake_sky_points > 2));
    tap(UI_KEY_STAR);
    tap(UI_KEY_RED);
    screen();
    check("RED from the passes: the list", screen_has(text(TEXT_UI_SELECT)));
    hold(UI_KEY_RED);
}

// The PTT locked (main menu, #): the pass view's PTT sends nothing, voice or APRS, and shows the lock notice
static void sat_ptt_locked(void)
{
    text_id_t line1 = TEXT_COUNT;
    const char *line2;

    lock_screen_lock(false, true);
    rotary(1); // its notice taken and closed (it would take the next key)
    ready();
    open_screen();
    predict();
    open_pass_of(0); // ISS
    tap(UI_KEY_PTT);
    check("PTT locked, voice: no transmit screen", fake_tx_opens == 0);
    check("PTT locked, voice: the lock notice", ui_unit_notice(&line1, &line2) && (line1 == TEXT_LOCKED) &&
                                                    (ui_unit_notice_says() == TEXT_PTT));
    rotary(1); // closes the notice
    tap(UI_KEY_GREEN);
    screen();
    check("GREEN: APRS", screen_has(text(TEXT_APRS)));
    tap(UI_KEY_PTT);
    check("PTT locked, APRS: no beacon", fake_aprs_satellite_sends == 0);
    check("PTT locked, APRS: the lock notice", ui_unit_notice(&line1, &line2) && (line1 == TEXT_LOCKED) &&
                                                   (ui_unit_notice_says() == TEXT_PTT));
}

// The list's first screen is the passes e[0 .. m - 1], by satellite and start
static bool rows_are(const entry_t *e, int m)
{
    char at[16];

    for (int row = 0; (row < LIST_VIEW_ROWS2) && (row < m); row++) {
        hhmm(satellite_pass(e[row].sat, e[row].pass)->aos, at, sizeof(at));
        if (!in_row(row, satellite_name(e[row].sat)) || !in_row(row, at)) {
            return false;
        }
    }
    return true;
}

// The maxima satellite.c has not worked out yet
static int maxima_unknown(void)
{
    int n = 0;

    for (int s = 0; s < satellite_count(); s++) {
        for (int p = 0; p < satellite_pass_count(s); p++) {
            n += (satellite_pass(s, p)->max_elevation < 0);
        }
    }
    return n;
}

// #438: # lists only the passes whose maximum is above the threshold (Sat filter elevation), the threshold in the
// title; "Predicting" while the maxima are worked out, the keys still taken; # again: every pass; the filter kept from
// a pass back to the list. Opened at 0 degrees (#508: the filter off), then 20
static void sat_filter(void)
{
    entry_t all[SATELLITE_MAX * SATELLITE_PASSES];
    entry_t e[SATELLITE_MAX * SATELLITE_PASSES];
    char want[48];

    ready();
    fake_sat_elevation = 0;
    open_screen();
    predict();
    int n = entries(all);
    screen();
    snprintf(want, sizeof(want), "1/%d", n);
    check("0 degrees: the filter off at first, every pass", screen_has(want));
    // the rows drawn have their maxima; more than satellite_screen.c FILTER_BUDGET (2) left: not all in one turn
    check("maxima not worked out yet", maxima_unknown() > 2);

    fake_sat_elevation = 20;
    tap(UI_KEY_HASH);
    screen();
    check("#: predicting while the maxima are worked out", screen_has(text(TEXT_PREDICTING)));
    tap(UI_KEY_GREEN);
    check("GREEN then: nothing opened", tuned() == UI_CHANNEL_UNDER);
    tap(UI_KEY_HASH);
    screen();
    check("# again then: the filter off, every pass at once", screen_has(want) && rows_are(all, n));
    tap(UI_KEY_HASH);
    check("# once more: worked out within its timers", predict() >= 0);

    int m = entries_above(e, 20);
    check("passes above 20 degrees and passes under", (m > 0) && (m < n));
    snprintf(want, sizeof(want), ">20\xC2\xB0   1/%d", m);
    check("the threshold and the passes above it in the title", screen_has(want));
    check("the passes above it in time order", rows_are(e, m));
    if (m > 1) {
        tap(UI_KEY_DOWN);
        tap(UI_KEY_GREEN);
        screen();
        check("GREEN: the second pass above it opened", screen_has(satellite_name(e[1].sat)) &&
                                                        (tuned() != UI_CHANNEL_UNDER));
        tap(UI_KEY_RED);
        screen();
        snprintf(want, sizeof(want), ">20\xC2\xB0   2/%d", m);
        check("RED: back on the filtered list, the same pass selected", screen_has(want));
    }
    tap(UI_KEY_HASH);
    screen();
    snprintf(want, sizeof(want), "1/%d", n);
    check("#: every pass again, the first selected", screen_has(want) && rows_are(all, n));

    // the threshold a pass's own maximum: that pass not listed (above it, not at it)
    int at = -1;
    for (int i = 0; (i < n) && (at < 0); i++) {
        int max = satellite_max_elevation(all[i].sat, all[i].pass);
        at = ((max > 0) && (max < EXTRA_OPTIONS_SAT_ELEVATION_MAX)) ? max : -1;
    }
    check("a pass with its maximum between 1 and 88 degrees", at >= 0);
    if (at >= 0) {
        fake_sat_elevation = (uint8_t)at;
        m = entries_above(e, at);
        tap(UI_KEY_HASH);
        screen();
        snprintf(want, sizeof(want), ">%d\xC2\xB0   1/%d", at, m);
        check("a pass at the threshold itself: left out", screen_has(want) && rows_are(e, m));
        tap(UI_KEY_HASH);
    }
    fake_sat_elevation = EXTRA_OPTIONS_SAT_ELEVATION_MAX;
    m = entries_above(e, EXTRA_OPTIONS_SAT_ELEVATION_MAX);
    tap(UI_KEY_HASH);
    screen();
    snprintf(want, sizeof(want), ">89\xC2\xB0   %d/%d", (m > 0) ? 1 : 0, m);
    check("89 degrees, the highest: only a pass overhead", screen_has(want));
    if (m == 0) {
        check("none: the list empty", screen_has(text(TEXT_LIST_EMPTY)));
        tap(UI_KEY_GREEN);
        screen();
        check("GREEN on the empty list: nothing opened", screen_has(text(TEXT_LIST_EMPTY)) && screen_has(want));
    }
    fake_sat_elevation = 0;
    tap(UI_KEY_HASH);
    tap(UI_KEY_HASH);
    screen();
    m = entries_above(e, 0);
    snprintf(want, sizeof(want), ">0\xC2\xB0   1/%d", m);
    check("0 degrees: every pass above the horizon", screen_has(want));
    tap(UI_KEY_RED);
    check("RED: left", !on_screen());

    open_screen();
    screen();
    snprintf(want, sizeof(want), "1/%d", n);
    bool threshold_shown = false;
    for (int i = 0; i < shown_count; i++) {
        threshold_shown = threshold_shown || (shown[i].text[0] == '>');
    }
    check("the next visit, the threshold 0: the filter off", screen_has(want) && !threshold_shown);
    tap(UI_KEY_RED);
}

// The threshold in the title ('>'), if any
static bool threshold_shown(void)
{
    for (int i = 0; i < shown_count; i++) {
        if (shown[i].text[0] == '>') {
            return true;
        }
    }
    return false;
}

// #508: the list filtered from the start when the threshold is over 0 (20 degrees by default); # every pass, and on
// again at the next visit; a new threshold from the next visit; 0 degrees: off from the start
static void sat_filter_default(void)
{
    entry_t all[SATELLITE_MAX * SATELLITE_PASSES];
    entry_t e[SATELLITE_MAX * SATELLITE_PASSES];
    char want[48];

    ready();
    check_int("the threshold by default", fake_sat_elevation, 20);
    open_screen();
    check("first visit: predicted, then the maxima", predict() > 0);
    int n = entries(all);
    int m = entries_above(e, 20);
    check("passes above 20 degrees and passes under", (m > 0) && (m < n));
    screen();
    snprintf(want, sizeof(want), ">20\xC2\xB0   1/%d", m);
    check("filtered from the start: the threshold and the passes above it in the title", screen_has(want));
    check("filtered from the start: the passes above it in time order", rows_are(e, m));
    tap(UI_KEY_HASH);
    screen();
    snprintf(want, sizeof(want), "1/%d", n);
    check("#: the filter off, every pass at once", screen_has(want) && rows_are(all, n) && !threshold_shown());
    tap(UI_KEY_RED);
    check("RED: left", !on_screen());

    open_screen();
    screen();
    snprintf(want, sizeof(want), ">20\xC2\xB0   1/%d", m);
    check("the next visit: filtered again at once", screen_has(want) && rows_are(e, m));
    tap(UI_KEY_RED);

    fake_sat_elevation = 10;
    m = entries_above(e, 10);
    open_screen();
    screen();
    snprintf(want, sizeof(want), ">10\xC2\xB0   1/%d", m);
    check("10 degrees set: that threshold at the next visit", screen_has(want) && rows_are(e, m));
    tap(UI_KEY_RED);

    fake_sat_elevation = 0;
    open_screen();
    screen();
    n = entries(all);
    snprintf(want, sizeof(want), "1/%d", n);
    check("0 degrees: the filter off from the start, every pass", screen_has(want) && rows_are(all, n) &&
                                                                  !threshold_shown());
    tap(UI_KEY_RED);
}

// #508: the filter on at the start, the passes predicted again (another place): the list shown once the maxima of
// the new passes are known, not the last visit's picks over them in the meantime
static void sat_filter_repredicted(void)
{
    entry_t e[SATELLITE_MAX * SATELLITE_PASSES];
    char want[48];

    ready();
    fake_sat_elevation = 10;
    open_screen();
    predict();
    tap(UI_KEY_RED);
    place(43.6532, -79.3832); // Toronto
    open_screen();
    check("another place: predicted again", predict() > 0);
    check("another place: no list before the maxima of its passes are known", maxima_unknown() == 0);
    int m = entries_above(e, 10);
    screen();
    snprintf(want, sizeof(want), ">10\xC2\xB0   1/%d", m);
    check("another place: its passes above the threshold", screen_has(want) && rows_are(e, m));
    timer();
    screen();
    check("a second on: its passes above the threshold", screen_has(want) && rows_are(e, m));
    tap(UI_KEY_RED);
}

// The S meter's reading in the signal view ("S7" at the left margin, s_meter_draw()); NULL: none
static const shown_t *s_reading(void)
{
    for (int i = 0; i < shown_count; i++) {
        const char *t = shown[i].text;

        if ((shown[i].x == WIDGET_MARGIN) && (t[0] == 'S') && (t[1] >= '0') && (t[1] <= '9') && (t[2] == '\0')) {
            return &shown[i];
        }
    }
    return NULL;
}

// The frequency cards' TX labels drawn
static int tx_cards(void)
{
    int n = 0;

    for (int i = 0; i < shown_count; i++) {
        n += (strcmp(shown[i].text, text(TEXT_UI_TX)) == 0);
    }
    return n;
}

static bool no_reading(void) { return screen_has("-- dBm") && !s_reading(); }

// #438: DOWN on a pass: the signal view, the downlink's dBm and S meter only while the radio receives on the
// satellite's channel (on its frequency, not transmitting, a signal), the reading in the receive colour with the
// squelch open; no TX card without an uplink; DOWN again the plot; a pass opens on the plot
static void sat_signal_view(void)
{
    theme_set(theme_id(0)); // the colours: all 0 without a theme
    ready();
    open_screen();
    predict();
    open_pass_of(0); // ISS, voice
    screen();
    check("a pass: the plot, no dBm", !screen_has("-- dBm") && !screen_has("-80 dBm") && (tx_cards() == 1));
    tap(UI_KEY_DOWN);
    screen();
    check("DOWN: the signal view, the radio elsewhere: no reading", no_reading());
    check_int("the uplink's card", tx_cards(), 1);
    fake_sat_rx_frequency = tuned()->rx_freq;
    fake_sat_signal = 0;
    screen();
    check("on the downlink, no signal: no reading", no_reading());
    fake_sat_signal = 40;
    screen();
    const shown_t *r = s_reading();
    check("a signal on the downlink: its dBm", screen_has("-80 dBm"));
    check_str("and the S meter", r ? r->text : "", "S7");
    check("the squelch closed: the reading in the text colour", r && (r->colour == theme_colour(THEME_COLOUR_TEXT)));
    fake_sat_receiving = true;
    screen();
    r = s_reading();
    check("the squelch open: in the receive colour, not the text one",
          r && (r->colour == theme_colour(THEME_COLOUR_RX)) &&
              (theme_colour(THEME_COLOUR_RX) != theme_colour(THEME_COLOUR_TEXT)));
    fake_sat_transmitting = true;
    screen();
    check("transmitting: no reading", no_reading());
    fake_sat_transmitting = false;
    fake_sat_rx_frequency = tuned()->rx_freq + 1;
    screen();
    check("the radio 10 Hz off the channel: no reading", no_reading());
    fake_sat_rx_frequency = tuned()->rx_freq;
    screen();
    check("on it again: the reading", screen_has("-80 dBm") && s_reading());

    tap(UI_KEY_GREEN);
    tap(UI_KEY_GREEN);
    screen();
    check("CW Rx, no uplink: no TX card in the signal view", screen_has(text(TEXT_CW_RX)) && (tx_cards() == 0));
    tap(UI_KEY_DOWN);
    screen();
    check("DOWN: the plot again, no dBm", !screen_has("-- dBm") && !screen_has("-80 dBm"));
    check_int("the plot: its TX card still drawn", tx_cards(), 1);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_RED);
    tap(UI_KEY_GREEN);
    screen();
    check("a pass opened again: the plot", !screen_has("-- dBm") && !screen_has("-80 dBm"));
    hold(UI_KEY_RED);
}

const scenario_t satellite_screen_scenarios[] = {
    {"sat_not_ready", sat_not_ready},
    {"sat_kept", sat_kept},
    {"sat_list", sat_list},
    {"sat_pass", sat_pass},
    {"sat_pass_no_tone", sat_pass_no_tone},
    {"sat_in_pass", sat_in_pass},
    {"sat_passes", sat_passes},
    {"sat_filter", sat_filter}, {"sat_filter_default", sat_filter_default}, {"sat_filter_repredicted", sat_filter_repredicted},
    {"sat_signal_view", sat_signal_view},
    {"sat_ptt_locked", sat_ptt_locked},
    {NULL, NULL},
};
