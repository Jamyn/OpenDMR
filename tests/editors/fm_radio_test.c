// The FM broadcast radio's screen (src/app/fm_radio.c, docs/manual.en.md "FM radio") with its UI event hook as
// main.c runs it, over the receiver's API (fm_fakes.c): the keys and digits, the squelch, what is kept and the radio
// started on it again; #135, the channel first: a call takes the radio home paused, back once the channel is quiet,
// switched off by a key, the knob or another screen in between; a channel busy from the start is no call.
#include "harness.h"
#include "fm_fakes.h"

#include "custom_data.h"
#include "fm_broadcast.h"
#include "fm_radio.h"
#include "sound.h"
#include "fonts.h"
#include "widgets.h"

static void open_radio(void)
{
    ui_set_event_hook(fm_radio_hook);
    ui_push(&fm_radio_screen, NULL);
}

static bool on_radio(void) { return ui_top_screen() == &fm_radio_screen; }

// radio.c's signal data: the channel's squelch changed (an event as any other for the hook)
static void signal_event(void)
{
    ui_event_t ev = {.type = UI_EVENT_DATA, .what = UI_DATA_SIGNAL};
    beep = ui_unit_event(&ev);
}

// The state kept (CUSTOM_DATA_TYPE_FM_STATE, 8 octets: version 1, the frequency, the squelch, playing)
typedef struct {
    uint16_t version;
    uint16_t frequency;
    uint8_t squelch;
    uint8_t playing;
    uint8_t unused[2];
} fm_state_t;

static fm_state_t kept(void)
{
    fm_state_t st = {0};
    custom_data_read(CUSTOM_DATA_TYPE_FM_STATE, (uint8_t *)&st, sizeof(st));
    return st;
}

static void freq_is(const char *what, uint16_t want)
{
    screen();
    char shown[8];
    snprintf(shown, sizeof(shown), "%d.%d", want / 10, want % 10);
    check(what, (fake_fm.frequency == want) && screen_has(shown));
}

/* ---- the scenarios ---- */

// Started on 99.9 MHz (nothing kept yet); the knob and LEFT / RIGHT: 100 kHz; digits: 999 is 99.9 MHz, 1071 107.1 MHz,
// a frequency starts with 8, 9 or 1, out of the band refused; RED clears what is typed; # / *: seek up / down
static void fm_keys(void)
{
    fake_fm_reset();
    open_radio();
    check("started", fake_fm.on && (fake_fm.starts == 1));
    freq_is("on 99.9 MHz", 999);
    check("MHz", screen_has("MHz"));
    tap(UI_KEY_RIGHT);
    freq_is("RIGHT: 100.0", 1000);
    tap(UI_KEY_LEFT);
    tap(UI_KEY_LEFT);
    freq_is("LEFT twice: 99.8", 998);
    rotary(5);
    freq_is("the knob 5 steps: 100.3", 1003);
    rotary(-13);
    freq_is("13 back: 99.0", 990);

    type("1071");
    freq_is("1071: 107.1", 1071);
    int32_t freq_x = -1, freq_y = -1; // the frequency's place: the digits typed go there (the band's scale has an 88)
    for (int i = 0; i < shown_count; i++) {
        if (strcmp(shown[i].text, "107.1") == 0) {
            freq_x = shown[i].x;
            freq_y = shown[i].y;
        }
    }
    type("88");
    screen();
    bool typed = false;
    for (int i = 0; i < shown_count; i++) {
        typed = typed || ((strcmp(shown[i].text, "88") == 0) && (shown[i].x == freq_x) && (shown[i].y == freq_y));
    }
    check("typing: the digits shown in the frequency's place, no MHz", typed && !screen_has("MHz"));
    tap(UI_KEY_5);
    freq_is("885: 88.5", 885);
    tap(UI_KEY_2);
    check("a 2 first: refused", beep == SOUND_ERROR);
    freq_is("not tuned", 885);
    type("1100");
    check("110.0: out of the band, refused", beep == SOUND_ERROR);
    freq_is("not tuned", 885);
    type("10");
    tap(UI_KEY_RED);
    check("RED with digits typed: cleared, still on the radio", on_radio());
    screen();
    check("the frequency shown again", screen_has("88.5") && screen_has("MHz") && !screen_has("10"));

    tap(UI_KEY_HASH);
    check("#: seek up", fake_fm.seeking && fake_fm.seek_up);
    screen();
    check("seeking shown", screen_has(text(TEXT_UI_SEEKING)));
    tap(UI_KEY_STAR);
    check("*: seek down", fake_fm.seeking && !fake_fm.seek_up);
    fake_fm.seeking = false;
    fake_fm.frequency = 1013; // found
    for (int i = 0; i < 15; i++) {
        timer(); // the status every 15 polls of 20 ms
    }
    freq_is("the seek's station shown", 1013);
    tap(UI_KEY_RED);
    check("RED: left", !on_radio());
    check("the receiver off", !fake_fm.on);
}

// The menu key: the squelch: muted off a station and while seeking, heard on one; its state in the soft key
static void fm_squelch(void)
{
    char want[32];

    fake_fm_reset();
    open_radio();
    snprintf(want, sizeof(want), "%s %s", text(TEXT_SQUELCH), text(TEXT_OFF));
    screen();
    check_str("squelch off", soft_left(), want);
    fake_fm.station = false;
    tap(UI_KEY_GREEN);
    snprintf(want, sizeof(want), "%s %s", text(TEXT_SQUELCH), text(TEXT_ON));
    screen();
    check_str("GREEN: squelch on", soft_left(), want);
    check("no station: muted", fake_fm.muted);
    fake_fm.station = true;
    for (int i = 0; i < 15; i++) {
        timer();
    }
    check("a station: heard", !fake_fm.muted);
    tap(UI_KEY_HASH);
    check("seeking: muted", fake_fm.muted);
    tap(UI_KEY_RIGHT);
    fake_fm.station = false;
    tap(UI_KEY_GREEN);
    check("squelch off: heard off a station too", !fake_fm.muted);
    tap(UI_KEY_RED);
}

// The frequency and the squelch kept when the screen is left, the radio not playing; switched off on this screen it
// starts on it again (power off saves "playing"); SK1 and the PTT leave too; RED held goes home
static void fm_kept(void)
{
    fake_fm_reset();
    check("nothing kept: not playing", !fm_radio_was_playing());
    open_radio();
    type("1071");
    tap(UI_KEY_GREEN);
    int writes = fake_custom_writes;
    tap(UI_KEY_SK1);
    check("SK1: left, the receiver off", !on_radio() && !fake_fm.on);
    check("saved on leaving", fake_custom_writes > writes);
    check("left: not playing", !fm_radio_was_playing());

    open_radio();
    check("again on 107.1", fake_fm.frequency == 1071);
    screen();
    char want[32];
    snprintf(want, sizeof(want), "%s %s", text(TEXT_SQUELCH), text(TEXT_ON));
    check_str("the squelch kept", soft_left(), want);
    check("playing now", fm_radio_was_playing());
    flash_stub_power_off();
    check("switched off here: started on it again", fm_radio_was_playing());
    press(UI_KEY_PTT);
    check("PTT: left", !on_radio() && !fake_fm.on);
    release(UI_KEY_PTT);
    writes = fake_custom_writes;
    flash_stub_power_off();
    check("nothing changed since: not written again", fake_custom_writes == writes);

    open_radio();
    tap(UI_KEY_RIGHT);
    flash_stub_power_off();
    fm_state_t st = kept();
    check("switched off after a step: 107.2 kept, playing", (st.version == 1) && (st.frequency == 1072) && st.playing);
    hold(UI_KEY_RED);
    check("RED held: home, off", (ui_unit_depth() == 1) && !fake_fm.on);

    fake_fm.present = false;
    fake_sound = NULL;
    open_radio();
    check("no receiver: the error sound, not shown", (fake_sound == SOUND_ERROR) && !on_radio());
}

// #135: a call on the channel takes the radio home, the receiver paused (still on and tuned); once the channel is
// quiet the radio is back, not started again
static void fm_channel_first(void)
{
    fake_fm_reset();
    open_radio();
    tap(UI_KEY_RIGHT); // 100.0
    fake_channel_busy = true;
    fake_channel_quiet = false;
    signal_event();
    check("#135: a call: home", ui_unit_depth() == 1);
    check("#135: the receiver paused, still on, still tuned", fake_fm.on && fake_fm.paused && (fake_fm.frequency == 1000));
    signal_event();
    check("still busy: stays home", ui_unit_depth() == 1);
    fake_channel_busy = false;
    signal_event();
    check("not yet quiet for long enough: stays home", ui_unit_depth() == 1);
    fake_channel_quiet = true;
    signal_event();
    check("#135: quiet: the radio back", on_radio());
    check("#135: the receiver going again, not restarted", fake_fm.on && !fake_fm.paused && (fake_fm.starts == 1));
    check("on the same frequency", fake_fm.frequency == 1000);
    check("polled again", ui_unit_timer_running());

    // twice
    fake_channel_busy = true;
    fake_channel_quiet = false;
    signal_event();
    fake_channel_busy = false;
    fake_channel_quiet = true;
    signal_event();
    check("a second call: back again", on_radio() && !fake_fm.paused);
    tap(UI_KEY_RED);
    check("left: off", !fake_fm.on);
    fake_channel_busy = true;
    signal_event();
    fake_channel_busy = false;
    signal_event();
    check("off: a call brings nothing back", !on_radio());
}

// #135: in between, a key, the knob or another screen switch the radio off (the channel taken)
static void fm_call_taken(void)
{
    static const ui_screen_t other = {0};

    fake_fm_reset();
    open_radio();
    fake_channel_busy = true;
    fake_channel_quiet = false;
    signal_event();
    press(UI_KEY_PTT); // answered
    check("a key at home: the radio off", !fake_fm.on);
    release(UI_KEY_PTT);
    fake_channel_busy = false;
    fake_channel_quiet = true;
    signal_event();
    check("then quiet: not back", !on_radio());

    open_radio();
    fake_channel_busy = true;
    fake_channel_quiet = false;
    signal_event();
    tap(UI_KEY_UP);
    check("another key at home: off", !fake_fm.on);
    fake_channel_busy = false;
    fake_channel_quiet = true;
    signal_event();
    check("then quiet: not back", !on_radio() && !fake_fm.on);

    open_radio();
    fake_channel_busy = true;
    fake_channel_quiet = false;
    signal_event();
    rotary(1);
    check("the knob at home: off", !fake_fm.on);
    fake_channel_busy = false;
    fake_channel_quiet = true;
    signal_event();
    check("then quiet: not back", !on_radio() && !fake_fm.on);

    open_radio();
    fake_channel_busy = true;
    fake_channel_quiet = false;
    signal_event();
    ui_push(&other, NULL);
    signal_event();
    check("another screen over home: off", !fake_fm.on);
    fake_channel_busy = false;
    fake_channel_quiet = true;
    signal_event();
    ui_pop();
    signal_event();
    check("then quiet, back home: not back", !on_radio() && !fake_fm.on);
}

// A channel busy from the start (a squelch always open) is no call: the radio stays; busy after quiet is one
static void fm_busy_at_start(void)
{
    fake_fm_reset();
    fake_channel_busy = true;
    fake_channel_quiet = false;
    open_radio();
    signal_event();
    signal_event();
    check("busy from the start: the radio stays", on_radio() && !fake_fm.paused);
    fake_channel_busy = false;
    signal_event();
    fake_channel_busy = true;
    signal_event();
    check("quiet, then busy: a call", (ui_unit_depth() == 1) && fake_fm.paused);
}

// RDS: the station name, the radio text over up to 3 lines broken at spaces; the signal in dBm (dBuV - 107)
static void fm_shown(void)
{
    fake_fm_reset();
    open_radio();
    strcpy(fake_fm.name, "RADIO 1");
    strcpy(fake_fm.text, "News at the top of the hour, then the weather and the traffic"); // 61 of 64
    fake_fm.rds_changed = true;
    fake_fm.rssi = 45;
    ui_unit_redraw_asked();
    timer();
    check("the RDS changed: drawn again", ui_unit_redraw_asked());
    timer();
    check("nothing changed: not drawn again", !ui_unit_redraw_asked());
    for (int i = 0; i < 15; i++) {
        timer();
    }
    screen();
    check("the station name", screen_has("RADIO 1"));
    check("45 dBuV: -62 dBm", screen_has("-62 dBm"));
    int lines = 0;
    char joined[160] = "";
    int top = -1; // the text's first line, then the lines under it (font_roboto17), between the safe margins
    for (int i = 0; i < shown_count; i++) {
        top = ((top < 0) && (strncmp(shown[i].text, "News", 4) == 0)) ? shown[i].y : top;
    }
    int bottom = top + 2 * font_roboto17.line_height;
    for (int i = 0; i < shown_count; i++) {
        if ((top >= 0) && (shown[i].y >= top) && (shown[i].y < bottom) && (shown[i].x == WIDGET_SAFE) &&
            (strcmp(shown[i].text, text(TEXT_UI_FM_HINT)) != 0)) {
            lines++;
            strcat(joined, shown[i].text); // a line broken at a space keeps it
        }
    }
    check("the text on more than one line", lines >= 2);
    check("broken at a space, nothing lost", strcmp(joined, fake_fm.text) == 0);
    bool at_spaces = true;
    for (int i = 0, n = 0; i < shown_count; i++) {
        if ((top >= 0) && (shown[i].y >= top) && (shown[i].y < bottom) && (shown[i].x == WIDGET_SAFE) &&
            (strcmp(shown[i].text, text(TEXT_UI_FM_HINT)) != 0) && (++n < lines)) {
            at_spaces = at_spaces && (shown[i].text[strlen(shown[i].text) - 1] == ' ');
        }
    }
    check("each line but the last broken at a space, not in a word", at_spaces);
    check("the hint", screen_has(text(TEXT_UI_FM_HINT)));
    tap(UI_KEY_RED);
}

// What was kept: used only when it is of this version and in the band
static void fm_saved_state(void)
{
    fake_fm_reset();
    fm_state_t bad = {.version = 1, .frequency = 1200, .squelch = 1, .playing = 1};
    custom_data_write(CUSTOM_DATA_TYPE_FM_STATE, (const uint8_t *)&bad, sizeof(bad));
    open_radio();
    check("120.0 MHz kept: not taken, 99.9", fake_fm.frequency == 999);
    char want[32];
    snprintf(want, sizeof(want), "%s %s", text(TEXT_SQUELCH), text(TEXT_OFF));
    screen();
    check_str("nor its squelch", soft_left(), want);
    tap(UI_KEY_RED);
}

// What was kept, read once at power on: the radio started on it again, its frequency and squelch
static void fm_saved_valid(void)
{
    fake_fm_reset();
    fm_state_t good = {.version = 1, .frequency = 1013, .squelch = 1, .playing = 1};
    custom_data_write(CUSTOM_DATA_TYPE_FM_STATE, (const uint8_t *)&good, sizeof(good));
    check("kept playing: the radio started on it", fm_radio_was_playing());
    open_radio();
    check("on the kept 101.3", fake_fm.frequency == 1013);
    char want[32];
    snprintf(want, sizeof(want), "%s %s", text(TEXT_SQUELCH), text(TEXT_ON));
    screen();
    check_str("its squelch on", soft_left(), want);
    tap(UI_KEY_RED);
}

// Another version: not taken (its own process: what is kept is read once)
static void fm_saved_version(void)
{
    fake_fm_reset();
    fm_state_t other = {.version = 2, .frequency = 1013, .squelch = 1, .playing = 1};
    custom_data_write(CUSTOM_DATA_TYPE_FM_STATE, (const uint8_t *)&other, sizeof(other));
    check("another version: not playing", !fm_radio_was_playing());
    open_radio();
    check("another version: not its frequency", fake_fm.frequency == 999);
    tap(UI_KEY_RED);
}

const scenario_t fm_radio_scenarios[] = {
    {"fm_saved_state", fm_saved_state},
    {"fm_saved_version", fm_saved_version},
    {"fm_saved_valid", fm_saved_valid},
    {"fm_keys", fm_keys},
    {"fm_squelch", fm_squelch},
    {"fm_kept", fm_kept},
    {"fm_channel_first", fm_channel_first},
    {"fm_call_taken", fm_call_taken},
    {"fm_busy_at_start", fm_busy_at_start},
    {"fm_shown", fm_shown},
    {NULL, NULL},
};
