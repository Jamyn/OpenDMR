// The Options lists (src/app/sound_options.c, general_options.c, radio_options.c, aprs_options.c, and the display
// options and main menu of menus.c) on the real list screen: a change in use at once, saved when the list is left (no
// OK / Cancel since #521), rows numbered, digits jumping to them. Every value the lists can reach is checked against
// the ranges settings.c keeps at power on (check_ranges(): a value outside them is put back to its default, so the
// menu's setting would be lost at the next start). The APRS fields are read back with aprs.c read_settings()'s
// layout, written out here.
#include <stddef.h>
#include <stdlib.h>

#include "harness.h"
#include "settings_fakes.h"

#include "extra_options.h"
#include "gps.h"
#include "list_screen.h"
#include "lock_screen.h"
#include "menus.h"
#include "message_box.h"
#include "number_entry.h"
#include "options.h"
#include "security.h"
#include "settings.h"
#include "ssb_tx.h"
#include "theme.h"

/* ---- the list on top ---- */

static char described[256];

static const char *field(const char *key)
{
    if (!ui_list_describe(described, sizeof(described))) {
        return "";
    }
    return described_field(described, key);
}

static const char *row(void) { return field("row"); }
static const char *value(void) { return field("value"); }

static void open_list(const ui_list_t *l)
{
    ui_push(&list_screen, (void *)l);
}

// DOWN until the row named label is selected; false (and a failure) when the list has none
static bool go(text_id_t label)
{
    int count = atoi(field("count"));

    for (int i = 0; i <= count; i++) {
        if (strcmp(row(), text(label)) == 0) {
            return true;
        }
        tap(UI_KEY_DOWN);
    }
    printf("FAIL no row \"%s\" in %s\n", text(label), field("title"));
    failures++;
    return false;
}

static void right(int n)
{
    for (int i = 0; i < n; i++) {
        tap(UI_KEY_RIGHT);
    }
}

static void left(int n)
{
    for (int i = 0; i < n; i++) {
        tap(UI_KEY_LEFT);
    }
}

static void check_value(text_id_t label, const char *want)
{
    char what[96];

    if (go(label)) {
        snprintf(what, sizeof(what), "%s shown", text(label));
        check_str(what, value(), want);
    }
}

/* ---- settings.c check_ranges(), the fields these lists change ---- */

#define IN(v, lo, hi) (((v) >= (lo)) && ((v) <= (hi)))

static const char *out_of_range(void)
{
    const settings_t *s = &settings;
    uint32_t p0 = s->aprs_beaconing_settings_part1[0], p1 = s->aprs_beaconing_settings_part1[1];
    uint16_t p2 = s->aprs_beaconing_settings_part2;
    static const struct {
        const char *name;
        long low, high;
        int offset, size;
    } fields[] = {
#define F(f, lo, hi) {#f, lo, hi, (int)offsetof(settings_t, f), (int)sizeof(((settings_t *)0)->f)}
        F(user_power, 0, 4100),         F(tx_power_level, 0, 9),       F(tx_timeout_beep_x5_secs, 0, 4),
        F(beep_volume_divider, 0, 10),  F(mic_gain_dmr, 0, 20),        F(mic_gain_fm, 0, 31),
        F(backlight_mode, 0, 3),        F(backlight_timeout, 0, 30),   F(display_backlight_percentage_off, 0, 100),
        F(tx_freq_limited, 0, 2),       F(scan_mode_pause, 0, 2),      F(scan_delay, 0, 30),
        F(dmr_rx_agc, 0, 8),            F(hotspot_type, 0, 2),         F(scan_step_time, 0, 15),
        F(dmr_capture_timeout, 2, 90),  F(private_calls, 0, 2),        F(vox_threshold, 0, 13),
        F(vox_tail_units, 1, 10),       F(audio_prompt_mode, 0, 2),    F(eco_level, 0, 5),
        F(apo, 0, 6),                   F(keypad_timer_long, 1, 90),   F(keypad_timer_repeat, 1, 90),
        F(autolock_timer, 0, 30),       F(gps, 0, 3),                  F(beep_options, 0, 0x1F),
#undef F
    };

    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        const uint8_t *at = (const uint8_t *)s + fields[i].offset;
        long v = (fields[i].size == 1) ? (long)*at : (long)*(const uint16_t *)at;

        if ((fields[i].size == 1) && (fields[i].offset == (int)offsetof(settings_t, display_backlight_percentage_off))) {
            v = (int8_t)*at;
        }
        if (!IN(v, fields[i].low, fields[i].high)) {
            static char why[64];
            snprintf(why, sizeof(why), "%s = %ld", fields[i].name, v);
            return why;
        }
    }
    for (int i = 0; i < 2; i++) {
        if (!IN(s->display_backlight_percentage[i], 0, 100)) {
            return "display_backlight_percentage";
        }
    }
    for (int band = 0; band < SETTINGS_SQUELCH_BANDS; band++) {
        if (!IN(s->squelch_defaults[band], 1, 21)) {
            return "squelch_defaults";
        }
    }
    if ((s->battery_calibration & 0x0F) > 10) {
        return "battery_calibration";
    }
    if (!IN(s->timezone & 0x7F, 64 - 48, 64 + 56)) {
        return "timezone";
    }
    if (!(IN((p0 >> 29) & 7, 0, 4) && IN((p0 >> 24) & 0x1F, 0, 30) && IN((p0 >> 16) & 0xFF, 0, 180) &&
          IN(p0 & 0xFF, 0, 180) && IN((p1 >> 14) & 0x7F, 0, 100) && IN((p1 >> 7) & 0x7F, 0, 90) &&
          IN(p1 & 0x7F, 0, 90) && IN(p2 & 0x0F, 0, 9))) {
        return "aprs_beaconing_settings";
    }
    if (s->bitfield_options & ~0x07FFFFFFUL) {
        return "bitfield_options";
    }
    return NULL;
}

/* ---- the settings each scenario starts from: values inside settings.c's ranges, chosen for these checks (not the
   factory defaults) ---- */

static void fixture(void)
{
    settings.audio_prompt_mode = 1; // beep
    settings.beep_volume_divider = 2;
    settings.tx_timeout_beep_x5_secs = 2;
    settings.beep_options = 0;
    settings.mic_gain_dmr = 16;
    settings.mic_gain_fm = 26;
    settings.vox_threshold = 0;
    settings.vox_tail_units = 2;
    settings.dmr_rx_agc = 0;
    settings.keypad_timer_long = 10;
    settings.keypad_timer_repeat = 3;
    settings.autolock_timer = 0;
    settings.battery_calibration = 5;
    settings.eco_level = 1;
    settings.apo = 0;
    settings.gps = GPS_MODE_OFF;
    settings.tx_freq_limited = 1;
    settings.dmr_capture_timeout = 10;
    settings.scan_delay = 5;
    settings.scan_step_time = 0;
    settings.scan_mode_pause = 0;
    for (int band = 0; band < SETTINGS_SQUELCH_BANDS; band++) {
        settings.squelch_defaults[band] = 11;
    }
    settings.private_calls = 1;
    settings.tx_power_level = 4;
    settings.user_power = 4100;
    settings.display_backlight_percentage[0] = 100;
    settings.display_backlight_percentage[1] = 50;
    settings.display_backlight_percentage_off = 10;
    settings.backlight_timeout = 5;
    settings.timezone = 64;
    settings.aprs_beaconing_settings_part1[0] = (3u << 29) | (5u << 24) | (60u << 16) | (28u << 8) | 30u;
    settings.aprs_beaconing_settings_part1[1] = (30u << 14) | (90u << 7) | 28u;
    settings.aprs_beaconing_settings_part2 = (uint16_t)((0x02u << 4) | 4u);
    security_load();
}

/* ---- scenarios ---- */

// The rows in order, each value as it reads with the defaults
static void sound_rows(void)
{
    static const struct {
        text_id_t label;
        const char *value;
    } rows[] = {
        {TEXT_TIMEOUT_BEEP, NULL},  {TEXT_BEEP_VOLUME, "0dB"},     {TEXT_DMR_BEEP, NULL},
        {TEXT_RX_BEEP, NULL},       {TEXT_FM_TX_TONES, NULL},      {TEXT_DMR_MIC_GAIN, "16dB"},
        {TEXT_FM_MIC_GAIN, "26"},   {TEXT_VOX_THRESHOLD, "0"},     {TEXT_VOX_TAIL, NULL},
        {TEXT_AUDIO_PROMPT, NULL},  {TEXT_DMR_RX_AGC, NULL},     {TEXT_APRS_DENOISE, NULL},
    };

    fixture();
    open_list(&sound_options);
    check_int("sound options: rows", atoi(field("count")), (int)(sizeof(rows) / sizeof(rows[0])));
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        char what[64];

        snprintf(what, sizeof(what), "sound row %u", (unsigned)i);
        check_str(what, row(), text(rows[i].label));
        if (rows[i].value) {
            check_str(text(rows[i].label), value(), rows[i].value);
        }
        tap(UI_KEY_DOWN);
    }
    check_value(TEXT_DMR_BEEP, text(TEXT_NONE));
    check_value(TEXT_VOX_TAIL, text(TEXT_N_A));
    check_value(TEXT_TIMEOUT_BEEP, text(TEXT_ON)); // #470: a switch
    check_value(TEXT_AUDIO_PROMPT, text(TEXT_BEEP));
    check_value(TEXT_DMR_RX_AGC, text(TEXT_OFF));
    check_value(TEXT_APRS_DENOISE, text(TEXT_ON));
    check_int("nothing saved by looking", fake_settings_saves, 0);
}

// APRS denoise: on unless its option bit says off; LEFT off, RIGHT on
static void aprs_denoise_row(void)
{
    fixture();
    open_list(&sound_options);
    go(TEXT_APRS_DENOISE);
    tap(UI_KEY_LEFT);
    check_str("LEFT: off", value(), text(TEXT_OFF));
    check("off: its bit set", extra_option(EXTRA_OPTION_APRS_DENOISE_OFF));
    tap(UI_KEY_RIGHT);
    check_str("RIGHT: on", value(), text(TEXT_ON));
    check("on: its bit clear", !extra_option(EXTRA_OPTION_APRS_DENOISE_OFF));
}

// Silent: the beep rows show N/A and do not change
static void sound_silent(void)
{
    static const text_id_t beeps[] = {TEXT_TIMEOUT_BEEP, TEXT_BEEP_VOLUME, TEXT_DMR_BEEP, TEXT_RX_BEEP};
    settings_t before;

    fixture();
    settings.audio_prompt_mode = 0;
    before = settings;
    open_list(&sound_options);
    for (size_t i = 0; i < sizeof(beeps) / sizeof(beeps[0]); i++) {
        check_value(beeps[i], text(TEXT_N_A));
        right(2);
        left(1);
    }
    check("silent: the beep settings unchanged",
          (settings.tx_timeout_beep_x5_secs == before.tx_timeout_beep_x5_secs) &&
              (settings.beep_volume_divider == before.beep_volume_divider) &&
              (settings.beep_options == before.beep_options));
}

// #470: Timeout beep is a switch, LEFT or RIGHT turning it on (2, settings.c's default) or off (0); a value stored by
// the older 5 s steps (1 .. 4) shows On, and the first change turns it off
static void timeout_beep(void)
{
    fixture();
    open_list(&sound_options);
    go(TEXT_TIMEOUT_BEEP);
    check_str("2 stored: on", value(), text(TEXT_ON));
    tap(UI_KEY_RIGHT);
    check_str("RIGHT: off", value(), text(TEXT_OFF));
    check_int("off: 0 stored", settings.tx_timeout_beep_x5_secs, 0);
    tap(UI_KEY_RIGHT);
    check_str("RIGHT again: on", value(), text(TEXT_ON));
    check_int("on: 2 stored", settings.tx_timeout_beep_x5_secs, 2);
    tap(UI_KEY_LEFT);
    check_int("LEFT: off too", settings.tx_timeout_beep_x5_secs, 0);
    tap(UI_KEY_LEFT);
    check_int("LEFT again: on", settings.tx_timeout_beep_x5_secs, 2);
    settings.tx_timeout_beep_x5_secs = 4; // the older 20 s
    check_str("an older 20 s: on", value(), text(TEXT_ON));
    tap(UI_KEY_RIGHT);
    check_int("an older value changed: off", settings.tx_timeout_beep_x5_secs, 0);
    check("within the power-on ranges", out_of_range() == NULL);
}

// #448: Rx AGC by name, Off then Very soft .. Max (0 .. 5); an older level 6 .. 8 shows Max and goes down from it
static void rx_agc(void)
{
    static const text_id_t names[] = {TEXT_OFF, TEXT_AGC_VERY_SOFT, TEXT_AGC_SOFT, TEXT_AGC_MEDIUM, TEXT_AGC_LOUD,
                                      TEXT_AGC_MAX};

    fixture();
    open_list(&sound_options);
    go(TEXT_DMR_RX_AGC);
    tap(UI_KEY_LEFT);
    check_int("off: LEFT keeps it off", settings.dmr_rx_agc, 0);
    for (int i = 0; i < 6; i++) {
        char what[64];

        snprintf(what, sizeof(what), "Rx AGC %d", i);
        check_str(what, value(), text(names[i]));
        check_int(what, settings.dmr_rx_agc, i);
        tap(UI_KEY_RIGHT);
    }
    check_str("past Max: Max", value(), text(TEXT_AGC_MAX));
    check_int("no more than 5", settings.dmr_rx_agc, 5);
    settings.dmr_rx_agc = 8; // an older level
    check_str("an older 8: Max", value(), text(TEXT_AGC_MAX));
    tap(UI_KEY_RIGHT);
    check_int("RIGHT from it: 5", settings.dmr_rx_agc, 5);
    settings.dmr_rx_agc = 7;
    tap(UI_KEY_LEFT);
    check_int("LEFT from an older 7: Loud (4)", settings.dmr_rx_agc, 4);
    check("within the power-on ranges", out_of_range() == NULL);
}

// The six receive beeps (#165) and their bits: carrier 0x04, talker 0x08, talker at its start too 0x10; the transmit
// beep's two bits kept
static void rx_beep(void)
{
    static const struct {
        text_id_t name;
        uint8_t bits;
    } beeps[] = {{TEXT_NONE, 0x00}, {TEXT_CARRIER, 0x04}, {TEXT_TALKER, 0x08}, {TEXT_TALKER_BOTH_ENDS, 0x18},
                 {TEXT_BOTH, 0x0C}, {TEXT_ALL, 0x1C}};

    fixture();
    settings.beep_options = 0x03; // the transmit beep: both
    open_list(&sound_options);
    go(TEXT_RX_BEEP);
    for (size_t i = 0; i < 6; i++) {
        char what[64];

        snprintf(what, sizeof(what), "receive beep %u", (unsigned)i);
        check_str(what, value(), text(beeps[i].name));
        check_int(what, settings.beep_options, beeps[i].bits | 0x03);
        tap(UI_KEY_RIGHT);
    }
    check_str("past the last: all", value(), text(TEXT_ALL));
    left(6);
    check_int("back to none", settings.beep_options, 0x03);
    // carrier with the talker-start bit left over (a radio set by hand): carrier, and the bit dropped by a change
    settings.beep_options = 0x14;
    check_str("carrier + stray start bit", value(), text(TEXT_CARRIER));
    tap(UI_KEY_RIGHT);
    check_int("talker, the stray bit gone", settings.beep_options, 0x08);
    go(TEXT_DMR_BEEP);
    check_str("transmit beep untouched by the receive beep", value(), text(TEXT_NONE));
}

// The VOX: from off up to 13, down to 1, as sound_options.c means it (VOX_THRESHOLD_MIN: "0 (off) is only the
// default"); the tail 0.5 - 5 s, N/A while off
static void vox(void)
{
    fixture();
    open_list(&sound_options);
    check_value(TEXT_VOX_TAIL, text(TEXT_N_A));
    go(TEXT_VOX_THRESHOLD);
    tap(UI_KEY_LEFT);
    check_int("off: LEFT keeps it off", settings.vox_threshold, 0);
    tap(UI_KEY_RIGHT);
    check_str("RIGHT from off: 1", value(), "1");
    right(20);
    check_int("up to 13", settings.vox_threshold, 13);
    left(20);
    check_int("down to 1, never off", settings.vox_threshold, 1);
    check_value(TEXT_VOX_TAIL, "1.0s");
    left(5);
    check_str("tail at least 0.5 s", value(), "0.5s");
    right(20);
    check_str("tail at most 5 s", value(), "5.0s");
    check_int("tail units", settings.vox_tail_units, 10);
}

// The audio prompt: up to "no keys" (the voice levels need data not loaded). Modes 3 - 5 and 9 are put in RAM here
// (OpenDMR's start resets them): shown, and LEFT goes down from them
static void prompt(void)
{
    fixture();
    settings.audio_prompt_mode = 0;
    open_list(&sound_options);
    go(TEXT_AUDIO_PROMPT);
    check_str("silent", value(), text(TEXT_SILENT));
    right(5);
    check_str("up to no keys", value(), text(TEXT_NO_KEYS));
    check_int("mode 2", settings.audio_prompt_mode, 2);
    settings.audio_prompt_mode = 4;
    check_str("a voice level stored: shown", value(), text(TEXT_VOICE_PROMPT_LEVEL_2));
    tap(UI_KEY_RIGHT);
    check_int("not up from it", settings.audio_prompt_mode, 4);
    tap(UI_KEY_LEFT);
    check_int("down from it", settings.audio_prompt_mode, 3);
    settings.audio_prompt_mode = 9;
    check_str("out of range: ?", value(), "?");
    tap(UI_KEY_LEFT);
    check_int("down from out of range: the last voice level", settings.audio_prompt_mode, 5);
}

// The FM transmit tones: each pattern heard as it is chosen, saved when the list is left
static void tx_tones(void)
{
    fixture();
    open_list(&sound_options);
    go(TEXT_FM_TX_TONES);
    tap(UI_KEY_GREEN);
    check_str("the FM TX tones list", field("title"), text(TEXT_FM_TX_TONES));
    check_str("air start off", value(), text(TEXT_OFF));
    tap(UI_KEY_RIGHT);
    check_str("air start: beep", value(), text(TEXT_TONE_BEEP));
    check("the beep heard", (fake_tone_tries == 1) && (fake_tx_tones_changed == 1));
    right(10);
    check_str("the last pattern: K", value(), text(TEXT_TONE_MORSE_K));
    go(TEXT_AIR_LEVEL);
    right(30);
    check_int("air level at most its maximum", sound_tx_tones.air_level, SOUND_TX_TONE_LEVEL_MAX);
    left(30);
    check_int("air level at least 1", sound_tx_tones.air_level, 1);
    go(TEXT_LOCAL_VOLUME);
    tap(UI_KEY_RIGHT);
    check_str("local volume up: +3 dB", value(), "3dB");
    go(TEXT_MDC1200);
    right(5);
    check_str("MDC1200 both", value(), text(TEXT_BOTH));
    go(TEXT_TAIL);
    right(5);
    check_str("tail 55 Hz", value(), text(TEXT_TAIL_55HZ));
    int saves = fake_tx_tones_saves;
    tap(UI_KEY_RED);
    check("back: saved when left", fake_tx_tones_saves > saves);
    check("back: kept", (sound_tx_tones.air_start == SOUND_TX_TONE_PATTERNS - 1) &&
                            (sound_tx_tones.mdc1200 == SOUND_MDC1200_MODES - 1));
    check_str("back in the sound options", field("title"), text(TEXT_SOUND_OPTIONS));
}

// No OK / Cancel (#521): a change is in use at once and kept; the list saves it when it is left, held back (home) too
static void saved_on_change(void)
{
    fixture();
    uint32_t extra_before = fake_extra_bits;

    open_list(&sound_options);
    go(TEXT_BEEP_VOLUME);
    screen();
    check_str("on a value: no left key", soft_left(), "");
    check_str("on a value: the knob changes it", soft_right(), text(TEXT_UI_CHANGE));
    check("the arrows move", hint_has(text(TEXT_UI_MOVE)));
    right(2);
    uint8_t beep_volume = settings.beep_volume_divider;
    check("the beep volume in use at once", beep_volume != 2);
    screen();
    check_str("after a change: still no OK", soft_left(), "");
    check("after a change: no Cancel", !hint_has(text(TEXT_UI_CANCEL)));
    go(TEXT_DMR_MIC_GAIN);
    left(3);
    check_int("DMR mic gain in use at once", settings.mic_gain_dmr, 13);
    int saves = fake_settings_saves;
    tap(UI_KEY_RED);
    check_int("back: the beep volume kept", settings.beep_volume_divider, beep_volume);
    check_int("back: the DMR mic gain kept", settings.mic_gain_dmr, 13);
    check_int("back: saved once", fake_settings_saves, saves + 1);
    check("back: to the screen under", ui_top_screen() == &fake_home);

    open_list(menus_quick_item(9)->target);
    check_str("quick menu 9: the display options", field("title"), text(TEXT_DISPLAY_OPTIONS));
    go(TEXT_CALLER_PLACE);
    tap(UI_KEY_LEFT);
    check("caller place off: the extra bit", fake_extra_bits & EXTRA_OPTION_HIDE_CALLER_PLACE);
    hold(UI_KEY_RED);
    check("held back: home", ui_top_screen() == &fake_home);
    check("held back: the extra bit kept", (fake_extra_bits != extra_before) &&
                                               (fake_extra_bits & EXTRA_OPTION_HIDE_CALLER_PLACE));

    open_list(&general_options);
    go(TEXT_KEY_LONG);
    right(5);
    saves = fake_settings_saves;
    tap(UI_KEY_GREEN); // a value: the menu key does nothing
    check("the menu key on a value: still the list", ui_top_screen() == &list_screen);
    tap(UI_KEY_RED);
    check_int("key long kept", settings.keypad_timer_long, 15);
    check("saved", fake_settings_saves > saves);
}

static void general_values(void)
{
    fixture();
    open_list(&general_options);
    check_value(TEXT_KEY_LONG, "1.0s");
    left(20);
    check_str("key long at least 0.1 s (never 0)", value(), "0.1s");
    right(200);
    check_str("key long at most 9 s", value(), "9.0s");
    check_value(TEXT_AUTO_LOCK, text(TEXT_OFF));
    tap(UI_KEY_RIGHT);
    check_str("auto lock 30 s", value(), "0.5min");
    right(100);
    check_str("auto lock 15 min", value(), "15min");
    check_value(TEXT_HOTSPOT_MODE, text(TEXT_OFF));
    right(1);
    check_str("hotspot MMDVM", value(), "MMDVM");
    right(5);
    check_str("hotspot BlueDV", value(), "BlueDV");
    check_value(TEXT_BATTERY_CALIBRATION, " 0.0V");
    settings.battery_calibration = 0xA5; // the upper bits are another setting's
    left(10);
    check_str("battery -0.5 V", value(), "-0.5V");
    check_int("upper 4 bits kept", settings.battery_calibration & 0xF0, 0xA0);
    right(20);
    check_str("battery +0.5 V", value(), "+0.5V");
    check_value(TEXT_SATELLITE_SHORT, text(TEXT_MANUAL));
    tap(UI_KEY_RIGHT);
    check("satellite auto", settings.bitfield_options & SETTINGS_BIT_SATELLITE_AUTO);
    check_value(TEXT_SAFE_POWER_ON, text(TEXT_OFF));
    tap(UI_KEY_RIGHT);
    check("safe power on", settings.bitfield_options & SETTINGS_BIT_SAFE_POWER_ON);
    check_value(TEXT_MENU_PLACES, text(TEXT_OFF));
    check_value(TEXT_CHANGE_PIN, text(TEXT_NONE));
    go(TEXT_USER_DMR_ID);
    tap(UI_KEY_GREEN);
    check("after changes, own DMR ID: the number entry", ui_top_screen() == &number_entry_screen);
}

// #438: Sat filter elevation, 0 .. 89 degrees (20 at first), each step saved at once in the extra options
static void sat_elevation(void)
{
    fixture();
    open_list(&general_options);
    check_value(TEXT_SAT_FILTER_ELEVATION, "20\xC2\xB0");
    int saves = fake_extra_saves;
    tap(UI_KEY_RIGHT);
    check_str("RIGHT: 21 degrees", value(), "21\xC2\xB0");
    check_int("saved at once", fake_extra_saves, saves + 1);
    left(30);
    check_str("LEFT stops at 0 degrees", value(), "0\xC2\xB0");
    check_int("0 kept", fake_sat_elevation, 0);
    saves = fake_extra_saves;
    tap(UI_KEY_LEFT);
    check_int("LEFT at 0: nothing written", fake_extra_saves, saves);
    right(100);
    check_str("RIGHT stops at 89 degrees", value(), "89\xC2\xB0");
    check_int("89 kept", fake_sat_elevation, 89);
    tap(UI_KEY_RED);
    check_int("back: 89 degrees kept", fake_sat_elevation, 89);
}

// #498: P25 trunking's voice channel hang in Radio options, its steps 0.4, 1, 2, 3, 5, 10 s; an erased or a past-the-top
// byte read as the first step; each change saved at once, nothing written past either end
static void p25_hang(void)
{
    static const char *const STEPS[] = {"0.4 s", "1 s", "2 s", "3 s", "5 s", "10 s"};

    fixture();
    fake_p25_hang_stored = 0xFF; // a block from before the option
    open_list(&radio_options);
    check_value(TEXT_P25_HANG, "0.4 s");
    int saves = fake_extra_saves;
    tap(UI_KEY_LEFT); // the old block's byte becomes the first step's, once
    check_str("LEFT at 0.4 s on an old block: still 0.4 s", value(), "0.4 s");
    check_int("LEFT at 0.4 s on an old block: stored as the first step", fake_p25_hang_stored, 1);
    saves = fake_extra_saves;
    tap(UI_KEY_LEFT);
    check_int("LEFT at 0.4 s again: nothing written", fake_extra_saves, saves);
    for (int i = 1; i < 6; i++) {
        char what[40];

        tap(UI_KEY_RIGHT);
        snprintf(what, sizeof(what), "RIGHT %d: %s", i, STEPS[i]);
        check_str(what, value(), STEPS[i]);
        snprintf(what, sizeof(what), "RIGHT %d: stored", i);
        check_int(what, fake_p25_hang_stored, i + 1);
        check_int("each step saved at once", fake_extra_saves, saves + i);
    }
    saves = fake_extra_saves;
    tap(UI_KEY_RIGHT);
    check_str("RIGHT stops at 10 s", value(), "10 s");
    check_int("RIGHT at 10 s: nothing written", fake_extra_saves, saves);
    left(2);
    check_str("LEFT twice: 3 s", value(), "3 s");
    tap(UI_KEY_RED);
    check_int("back: 3 s kept", fake_p25_hang_stored, 4);
    fake_p25_hang_stored = 0;
    open_list(&radio_options);
    check_value(TEXT_P25_HANG, "0.4 s");
}

// #481: SSB TX, a switch in RAM only (off at every start): RIGHT on, LEFT off, in neither the settings nor the extra
// options (settings.c and extra_options.c write only what changed)
static void ssb_tx(void)
{
    settings_t before;

    fixture();
    memcpy(&before, &settings, sizeof(before));
    open_list(&radio_options);
    check_value(TEXT_SSB_TX, text(TEXT_OFF));
    int extra_saves = fake_extra_saves;
    tap(UI_KEY_RIGHT);
    check_str("RIGHT: on", value(), text(TEXT_ON));
    check_int("on: SSB transmits", ssb_tx_enabled, 1);
    tap(UI_KEY_RIGHT);
    check_int("RIGHT again: still on", ssb_tx_enabled, 1);
    tap(UI_KEY_LEFT);
    check_str("LEFT: off", value(), text(TEXT_OFF));
    check_int("off: SSB refused", ssb_tx_enabled, 0);
    tap(UI_KEY_LEFT);
    check_int("LEFT again: still off", ssb_tx_enabled, 0);
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_RED);
    check_int("back: on kept", ssb_tx_enabled, 1);
    check("not in the settings", memcmp(&before, &settings, sizeof(before)) == 0);
    check_int("not in the extra options", fake_extra_saves, extra_saves);
}

// Auto power off: 0, 30, 60, 90, 120, 180 min (150 skipped both ways); with RF only when on
static void apo(void)
{
    static const char *const up[] = {"30", "60", "90", "120", "180", "180"};

    fixture();
    open_list(&general_options);
    check_value(TEXT_APO_WITH_RF, text(TEXT_N_A));
    tap(UI_KEY_RIGHT);
    check("with RF not set while off", !(settings.bitfield_options & SETTINGS_BIT_APO_WITH_RF));
    check_value(TEXT_AUTO_POWER_OFF, text(TEXT_NO));
    for (int i = 0; i < 6; i++) {
        char what[32];

        tap(UI_KEY_RIGHT);
        snprintf(what, sizeof(what), "auto power off step %d", i + 1);
        check_str(what, value(), up[i]);
    }
    tap(UI_KEY_LEFT);
    check_str("down from 180: 120", value(), "120");
    check_value(TEXT_APO_WITH_RF, text(TEXT_OFF));
    tap(UI_KEY_RIGHT);
    check_str("with RF yes", value(), text(TEXT_ON));
}

// GPS: off / on / NMEA, the module powered with it; not detected counts as off; a value past NMEA is not changed
static void gps_modes(void)
{
    fixture();
    settings.gps = GPS_MODE_NOT_DETECTED;
    open_list(&general_options);
    check_value(TEXT_GPS, text(TEXT_NONE));
    tap(UI_KEY_RIGHT);
    check_str("not detected, RIGHT: on", value(), text(TEXT_ON));
    check("powered", fake_gps_on && (fake_gps_enables == 1));
    tap(UI_KEY_RIGHT);
    check_str("NMEA", value(), "NMEA");
    left(5);
    check_str("down to off", value(), text(TEXT_OFF));
    check("unpowered", !fake_gps_on);
    settings.gps = 7;
    int enables = fake_gps_enables;
    tap(UI_KEY_LEFT);
    check("a value past NMEA: not changed", (settings.gps == 7) && (fake_gps_enables == enables));
    settings.gps = GPS_MODE_OFF;
    tap(UI_KEY_RED);
    check_int("back: off kept", settings.gps, GPS_MODE_OFF);
}

static void radio_values(void)
{
    fixture();
    open_list(&radio_options);
    check_value(TEXT_BAND_LIMITS, text(TEXT_ON));
    tap(UI_KEY_RIGHT);
    check_str("band limits CPS", value(), "CPS");
    check_value(TEXT_SCAN_DWELL_TIME, "30ms");
    right(30);
    check_str("dwell 16 timeslots", value(), "480ms");
    check_value(TEXT_SQUELCH_220, "50%");
    left(30);
    check_str("squelch 0 %", value(), "0%");
    right(30);
    check_str("squelch 100 %", value(), "100%");
    check("the other bands untouched", (settings.squelch_defaults[0] == 11) && (settings.squelch_defaults[2] == 11));
    check_value(TEXT_USER_POWER, "4100");
    tap(UI_KEY_RIGHT);
    check_str("user power at most 4100", value(), "4100");
    tap(UI_KEY_LEFT);
    check_str("user power -100", value(), "4000");
    sk2_tap(UI_KEY_LEFT);
    check_str("SK2: -10", value(), "3990");
    left(60);
    check_str("user power at least 0", value(), "0");
    check_value(TEXT_DMR_CRC, text(TEXT_ON));
    tap(UI_KEY_LEFT);
    check("DMR CRC off: the ignore bit set", settings.bitfield_options & SETTINGS_BIT_DMR_CRC_IGNORED);
    check_value(TEXT_PRIVATE_CALL_HANDLING, text(TEXT_ON));
    right(5);
    check_str("private calls PTT", value(), text(TEXT_PTT));
    go(TEXT_DEFAULT_POWER);
    right(20);
    check_int("default power at most the user level", settings.tx_power_level, 9);
}

// Power to all: asked first; No changes nothing; Yes writes the default power + 1 into the channels and the VFOs
static void power_to_all(void)
{
    codeplug_channel_t c;

    fixture();
    for (int n = 1; n <= 3; n++) { // the fixture's channels, each at another power first
        codeplug_get_channel(n, &c);
        c.libre_dmr_power = (uint8_t)(5 + n);
        codeplug_write_channel(n, &c);
    }
    for (int vfo = CODEPLUG_VFO_A; vfo <= CODEPLUG_VFO_B; vfo++) {
        codeplug_read_vfo(vfo, &c);
        c.libre_dmr_power = (uint8_t)(9 + vfo);
        codeplug_write_vfo(vfo, &c);
    }
    settings.tx_power_level = 2;
    open_list(&radio_options);
    go(TEXT_POWER_TO_ALL);
    flash_snapshot();
    tap(UI_KEY_GREEN);
    screen();
    check("asked", screen_has(text(TEXT_POWER_TO_ALL_ASK)));
    tap(UI_KEY_RED); // No
    int count = 0;
    check("No: the flash unchanged", flash_changed_only(0, 0, &count) && (count == 0));
    check_int("No: the VFOs untouched", fake_vfo_power, -1);
    go(TEXT_POWER_TO_ALL);
    tap(UI_KEY_GREEN);
    tap(UI_KEY_GREEN); // Yes
    check_int("Yes: the VFOs take level 3", fake_vfo_power, 3);
    check_int("Yes: the channel screen's own power forgotten", fake_channel_power_forgets, 1);
    for (int n = 1; n <= 3; n++) {
        char what[32];

        codeplug_get_channel(n, &c);
        snprintf(what, sizeof(what), "Yes: channel %d at level 3", n);
        check_int(what, c.libre_dmr_power, 3);
    }
    for (int vfo = CODEPLUG_VFO_A; vfo <= CODEPLUG_VFO_B; vfo++) {
        codeplug_read_vfo(vfo, &c);
        check_int(vfo == CODEPLUG_VFO_A ? "Yes: stored VFO A at level 3" : "Yes: stored VFO B at level 3",
                  c.libre_dmr_power, 3);
    }
    char done[48];
    snprintf(done, sizeof(done), "%s %d", text(TEXT_POWER_TO_ALL_DONE), 3); // the fixture's 3 channels
    screen();
    check("the count shown", screen_has(done));
}

// The APRS words cut into aprs.c's fields: the state byte bit by bit, and the bits no row here uses as the rest
enum {
    A_MODE, A_LOW, A_FAST, A_SLOPE, A_TURN_TIME, A_SLOW, A_HIGH, A_ANGLE, A_LOCATION, A_DECAY, A_COMPRESS, A_INTERVAL,
    A_REST, A_N
};

static void aprs_decode(long f[A_N])
{
    uint32_t p0 = settings.aprs_beaconing_settings_part1[0], p1 = settings.aprs_beaconing_settings_part1[1];
    uint16_t p2 = settings.aprs_beaconing_settings_part2;
    uint8_t state = (uint8_t)(p2 >> 4);

    f[A_MODE] = p0 >> 29, f[A_LOW] = (p0 >> 24) & 0x1F, f[A_FAST] = (p0 >> 16) & 0xFF, f[A_SLOPE] = (p0 >> 8) & 0xFF;
    f[A_TURN_TIME] = p0 & 0xFF, f[A_SLOW] = (p1 >> 14) & 0x7F, f[A_HIGH] = (p1 >> 7) & 0x7F, f[A_ANGLE] = p1 & 0x7F;
    f[A_LOCATION] = state & 0x06, f[A_DECAY] = state & 0x08, f[A_COMPRESS] = state & 0x10, f[A_INTERVAL] = p2 & 0x0F;
    f[A_REST] = (long)(((p1 >> 21) << 16) | ((uint32_t)(p2 >> 12) << 8) | (state & 0xE1u));
}

// count taps of key on the selected row, which edits field: after each, every other field as it was; and nothing
// changed since the last edit (moving between the rows, showing them)
static long aprs_last[A_N];
static bool aprs_last_set;

static void aprs_taps(uint8_t key, bool sk2, int count, int field_edited, const char *name)
{
    long before[A_N], now[A_N];

    aprs_decode(now);
    for (int i = 0; aprs_last_set && (i < A_N); i++) {
        if (now[i] != aprs_last[i]) {
            printf("FAIL APRS before %s: field %d changed since the last edit, %ld -> %ld\n", name, i, aprs_last[i],
                   now[i]);
            failures++;
        }
    }
    for (int n = 0; n < count; n++) {
        aprs_decode(before);
        if (sk2) {
            sk2_tap(key);
        } else {
            tap(key);
        }
        aprs_decode(now);
        for (int i = 0; i < A_N; i++) {
            if ((i != field_edited) && (now[i] != before[i])) {
                printf("FAIL APRS %s, tap %d: field %d changed too, %ld -> %ld\n", name, n + 1, i, before[i], now[i]);
                failures++;
                break;
            }
        }
    }
    aprs_decode(aprs_last);
    aprs_last_set = true;
}

// The APRS fields where aprs.c reads them (p0: mode 31..29, low speed 28..24, fast rate 23..16, turn slope 15..8,
// turn time 7..0; p1: slow rate 20..14, high speed 13..7, turn angle 6..0; p2: state 11..4 (0x02 channel, 0x04 GPS,
// 0x08 decay, 0x10 compressed), interval 3..0)
static void aprs_fields(void)
{
    const uint32_t *p = settings.aprs_beaconing_settings_part1;
    const uint16_t *p2 = &settings.aprs_beaconing_settings_part2;

    fixture();
    settings.aprs_beaconing_settings_part1[1] |= 0x5A5u << 21; // bits no row here uses: kept
    settings.aprs_beaconing_settings_part2 |= 0xA000u | (0xE1u << 4);
    open_list(&aprs_options);
    check_value(TEXT_MODE, text(TEXT_AUTO));
    aprs_taps(UI_KEY_RIGHT, false, 5, A_MODE, "mode");
    check_int("mode smart (4) at p0 bits 31..29", p[0] >> 29, 4);
    check_value(TEXT_LOCATION, text(TEXT_APRS_CHANNEL));
    aprs_taps(UI_KEY_RIGHT, false, 1, A_LOCATION, "location");
    check_str("location GPS", value(), text(TEXT_GPS));
    check_int("state: GPS bit, not the channel's", (*p2 >> 4) & 0x06, 0x04);
    check_value(TEXT_APRS_INTERVAL, "3min");
    aprs_taps(UI_KEY_LEFT, false, 10, A_INTERVAL, "interval");
    check_str("interval 12 s", value(), "0.2min");
    aprs_taps(UI_KEY_RIGHT, false, 20, A_INTERVAL, "interval");
    check_str("interval 60 min", value(), "60min");
    check_int("interval index 9 at p2 bits 3..0", *p2 & 0x0F, 9);
    check_value(TEXT_APRS_DECAY, text(TEXT_OFF));
    aprs_taps(UI_KEY_RIGHT, false, 1, A_DECAY, "decay");
    check_int("decay bit 0x08 of the state", (*p2 >> 4) & 0x08, 0x08);
    check_value(TEXT_APRS_COMPRESS, text(TEXT_OFF));
    aprs_taps(UI_KEY_RIGHT, false, 1, A_COMPRESS, "compress");
    check_int("compressed bit 0x10 of the state", (*p2 >> 4) & 0x10, 0x10);
    check_value(TEXT_APRS_SLOW_RATE, "30min");
    aprs_taps(UI_KEY_RIGHT, true, 1, A_SLOW, "slow rate");
    check_int("slow rate +10 with SK2, p1 bits 20..14", (p[1] >> 14) & 0x7F, 40);
    aprs_taps(UI_KEY_RIGHT, false, 100, A_SLOW, "slow rate");
    check_str("slow rate 100 min", value(), "100min");
    check_value(TEXT_APRS_FAST_RATE, "60s");
    aprs_taps(UI_KEY_LEFT, false, 100, A_FAST, "fast rate");
    check_int("fast rate 10 s, p0 bits 23..16", (p[0] >> 16) & 0xFF, 10);
    check_value(TEXT_APRS_LOW_SPEED, "5km/h");
    aprs_taps(UI_KEY_RIGHT, false, 40, A_LOW, "low speed");
    check_int("low speed 30, p0 bits 28..24", (p[0] >> 24) & 0x1F, 30);
    check_value(TEXT_APRS_HIGH_SPEED, "90km/h");
    aprs_taps(UI_KEY_LEFT, false, 100, A_HIGH, "high speed");
    check_int("high speed 2, p1 bits 13..7", (p[1] >> 7) & 0x7F, 2);
    check_value(TEXT_APRS_TURN_ANGLE, "28\xC2\xB0");
    aprs_taps(UI_KEY_RIGHT, false, 100, A_ANGLE, "turn angle");
    check_int("turn angle 90, p1 bits 6..0", p[1] & 0x7F, 90);
    check_value(TEXT_APRS_TURN_SLOPE, "280\xC2\xB0/v");
    aprs_taps(UI_KEY_RIGHT, false, 300, A_SLOPE, "turn slope");
    check_int("turn slope 255, p0 bits 15..8", (p[0] >> 8) & 0xFF, 255);
    check_value(TEXT_APRS_TURN_TIME, "30s");
    aprs_taps(UI_KEY_RIGHT, false, 300, A_TURN_TIME, "turn time");
    check_int("turn time 180, p0 bits 7..0", p[0] & 0xFF, 180);
    // Send via: in our own block, not these words; each step stored. #483: YSF and All after Both
    static const struct {
        uint8_t key;
        const char *shown; // NULL: the text of name
        text_id_t name;
        uint8_t stored;
    } via[] = {{UI_KEY_RIGHT, "DMR", TEXT_COUNT, APRS_VIA_DMR}, {UI_KEY_RIGHT, NULL, TEXT_BOTH, APRS_VIA_BOTH},
               {UI_KEY_RIGHT, "YSF", TEXT_COUNT, APRS_VIA_YSF}, {UI_KEY_RIGHT, NULL, TEXT_ALL, APRS_VIA_ALL},
               {UI_KEY_RIGHT, NULL, TEXT_ALL, APRS_VIA_ALL},    {UI_KEY_LEFT, "YSF", TEXT_COUNT, APRS_VIA_YSF},
               {UI_KEY_LEFT, NULL, TEXT_BOTH, APRS_VIA_BOTH},   {UI_KEY_LEFT, "DMR", TEXT_COUNT, APRS_VIA_DMR},
               {UI_KEY_LEFT, "AFSK", TEXT_COUNT, APRS_VIA_AFSK}};
    check_value(TEXT_APRS_SEND_VIA, "AFSK");
    for (size_t i = 0; i < sizeof(via) / sizeof(via[0]); i++) {
        char what[48];

        aprs_taps(via[i].key, false, 1, -1, "send via");
        snprintf(what, sizeof(what), "send via step %u", (unsigned)(i + 1));
        check_str(what, value(), via[i].shown ? via[i].shown : text(via[i].name));
        check_int(what, fake_aprs_via, via[i].stored);
    }
    // #483: our position in YSF calls, an extra option bit, not these words
    check_value(TEXT_YSF_GPS, text(TEXT_OFF));
    aprs_taps(UI_KEY_RIGHT, false, 1, -1, "YSF position");
    check_str("YSF position: RIGHT on", value(), text(TEXT_ON));
    check("YSF position: its extra option bit set", extra_option(EXTRA_OPTION_YSF_GPS));
    aprs_taps(UI_KEY_RIGHT, false, 1, -1, "YSF position");
    check("YSF position: RIGHT again stays on", extra_option(EXTRA_OPTION_YSF_GPS));
    aprs_taps(UI_KEY_LEFT, false, 1, -1, "YSF position");
    check_str("YSF position: LEFT off", value(), text(TEXT_OFF));
    check("YSF position: its bit clear", !extra_option(EXTRA_OPTION_YSF_GPS));
    aprs_taps(UI_KEY_RIGHT, false, 1, -1, "YSF position");
    check_value(TEXT_APRS_GATEWAY, "222999");
    tap(UI_KEY_RED);
    check("back: the YSF position kept on", extra_option(EXTRA_OPTION_YSF_GPS));
    open_list(&aprs_options);
    go(TEXT_APRS_SEND_NOW);
    check_str("send now: OK", value(), text(TEXT_UI_OK));
    tap(UI_KEY_GREEN);
    check_int("send now: a beacon asked for", fake_aprs_sends, 1);
}

/* The smart beaconing values outside the options' ranges (va3bpf/OpenDMR#497, fixed by #500): a new radio's settings
   are all 0. Since #500 the options show a value within its range, 0 as the minimum (as aprs.c uses it), and LEFT /
   RIGHT change it from what is shown. The ranges: the PR gives slow rate at least 1 min and fast rate at least 10 s;
   the others are the limits the options screen offered before #500 (no document gives them; now in aprs.h): slow 1 - 100 min, fast 10 - 180 s, low speed
   2 - 30 km/h, high speed 2 - 90 km/h, turn angle 5 - 90 degrees, turn slope 1 - 255 (shown x 10), turn time
   5 - 180 s. Past the maximum: the largest value each field's bits hold; the turn slope's 8 bits hold no more than 255. */
static const struct {
    text_id_t label;
    int field;         // A_*
    int part, shift, bits; // where aprs_decode() reads it
    int min, max;
    int scale;         // shown as value x scale
    const char *unit;
} smart_rows[] = {
    {TEXT_APRS_SLOW_RATE, A_SLOW, 1, 14, 7, 1, 100, 1, "min"},
    {TEXT_APRS_FAST_RATE, A_FAST, 0, 16, 8, 10, 180, 1, "s"},
    {TEXT_APRS_LOW_SPEED, A_LOW, 0, 24, 5, 2, 30, 1, "km/h"},
    {TEXT_APRS_HIGH_SPEED, A_HIGH, 1, 7, 7, 2, 90, 1, "km/h"},
    {TEXT_APRS_TURN_ANGLE, A_ANGLE, 1, 0, 7, 5, 90, 1, "\xC2\xB0"},
    {TEXT_APRS_TURN_SLOPE, A_SLOPE, 0, 8, 8, 1, 255, 10, "\xC2\xB0/v"},
    {TEXT_APRS_TURN_TIME, A_TURN_TIME, 0, 0, 8, 5, 180, 1, "s"},
};

static void smart_put(size_t i, unsigned v)
{
    uint32_t *word = &settings.aprs_beaconing_settings_part1[smart_rows[i].part];
    uint32_t mask = ((1u << smart_rows[i].bits) - 1u) << smart_rows[i].shift;

    *word = (*word & ~mask) | ((v << smart_rows[i].shift) & mask);
}

static long smart_stored(size_t i)
{
    long f[A_N];

    aprs_decode(f);
    return f[smart_rows[i].field];
}

static const char *smart_shown(size_t i, int v)
{
    static char s[24];

    snprintf(s, sizeof(s), "%d%s", v * smart_rows[i].scale, smart_rows[i].unit);
    return s;
}

// A row's value after a key: shown and stored as want
static bool smart_is(size_t i, int want)
{
    return (strcmp(value(), smart_shown(i, want)) == 0) && (smart_stored(i) == want);
}

static void aprs_smart_ranges(void)
{
    fixture();
    settings.aprs_beaconing_settings_part1[0] = 4u << 29; // Smart, every smart beaconing value 0 (a new radio)
    settings.aprs_beaconing_settings_part1[1] = 0;
    open_list(&aprs_options);
    for (size_t i = 0; i < sizeof(smart_rows) / sizeof(smart_rows[0]); i++) {
        const char *name = text(smart_rows[i].label);
        int max_stored = (1 << smart_rows[i].bits) - 1;
        char what[96];
        bool shown;

        if (!go(smart_rows[i].label)) {
            continue;
        }
        // 0: shown as the minimum; LEFT keeps the minimum, RIGHT the one after it
        smart_put(i, 0);
        shown = strcmp(value(), smart_shown(i, smart_rows[i].min)) == 0;
        tap(UI_KEY_LEFT);
        snprintf(what, sizeof(what), "%s at 0: shown %s, LEFT keeps it", name, smart_shown(i, smart_rows[i].min));
        check(what, shown && smart_is(i, smart_rows[i].min));
        smart_put(i, 0);
        tap(UI_KEY_RIGHT);
        snprintf(what, sizeof(what), "%s at 0: RIGHT %s", name, smart_shown(i, smart_rows[i].min + 1));
        check(what, smart_is(i, smart_rows[i].min + 1));
        if (max_stored <= smart_rows[i].max) {
            continue;
        }
        // past the maximum: shown as the maximum; RIGHT keeps the maximum, LEFT the one before it
        smart_put(i, (unsigned)max_stored);
        shown = strcmp(value(), smart_shown(i, smart_rows[i].max)) == 0;
        tap(UI_KEY_RIGHT);
        snprintf(what, sizeof(what), "%s at %d: shown %s, RIGHT keeps it", name, max_stored,
                 smart_shown(i, smart_rows[i].max));
        check(what, shown && smart_is(i, smart_rows[i].max));
        smart_put(i, (unsigned)max_stored);
        tap(UI_KEY_LEFT);
        snprintf(what, sizeof(what), "%s at %d: LEFT %s", name, max_stored, smart_shown(i, smart_rows[i].max - 1));
        check(what, smart_is(i, smart_rows[i].max - 1));
    }
}

// LEFT on "Send via" at AFSK, the first choice: stays at AFSK
static void aprs_via_left(void)
{
    fixture();
    open_list(&aprs_options);
    go(TEXT_APRS_SEND_VIA);
    check_str("AFSK", value(), "AFSK");
    tap(UI_KEY_LEFT);
    check("LEFT at AFSK: AFSK, or the known jump to the last choice (All since #483), shown as stored",
          ((fake_aprs_via == APRS_VIA_AFSK) && (strcmp(value(), "AFSK") == 0)) ||
              ((fake_aprs_via == APRS_VIA_ALL) && (strcmp(value(), text(TEXT_ALL)) == 0)));
    check_str("LEFT at AFSK: AFSK", value(), "AFSK");
    check_int("LEFT at AFSK: stored AFSK", fake_aprs_via, APRS_VIA_AFSK);
}

// The display options: the "off" brightness under the day and night ones; the time zone in hours, quarters with SK2,
// -12 to +14; the frequencies hidden off / dual watch / all in one write; the theme and the language around
static void display(void)
{
    fixture();
    open_list(menus_quick_item(9)->target);
    go(TEXT_BRIGHTNESS_NIGHT);
    left(30); // 10 % steps down to 10 %, then 1 %
    check_str("night 1 %", value(), "1%");
    check_int("off under it: 0", settings.display_backlight_percentage_off, 0);
    check("the brightness applied", fake_brightness_applied > 0);
    check_value(TEXT_BRIGHTNESS_OFF, "0%");
    right(3);
    check_int("off stays under night", settings.display_backlight_percentage_off, 0);
    check_value(TEXT_TIMEZONE, "+0:00");
    tap(UI_KEY_RIGHT);
    check_str("+1 h", value(), "+1:00");
    sk2_tap(UI_KEY_RIGHT);
    check_str("+1:15 with SK2", value(), "+1:15");
    right(30);
    check_str("+14 h at most", value(), "+14:00");
    left(60);
    check_str("-12 h at least", value(), "-12:00");
    check_value(TEXT_TIME, text(TEXT_UTC));
    tap(UI_KEY_RIGHT);
    check("local time bit", settings.timezone & 0x80);
    check_value(TEXT_TIMEZONE, "-12:00");
    tap(UI_KEY_RIGHT);
    check("the zone keeps the local bit", (settings.timezone & 0x80) && ((settings.timezone & 0x7F) == 64 - 44));
    check_value(TEXT_HIDE_FREQUENCY, text(TEXT_OFF));
    int saves = fake_extra_saves;
    tap(UI_KEY_RIGHT);
    check_str("hide in dual watch", value(), text(TEXT_DUAL_WATCH));
    tap(UI_KEY_RIGHT);
    check_str("hide all", value(), text(TEXT_ALL));
    check("all: bit 4 alone", (fake_extra_bits & (EXTRA_OPTION_HIDE_FREQUENCY | EXTRA_OPTION_HIDE_FREQUENCY_DW)) ==
                                  EXTRA_OPTION_HIDE_FREQUENCY);
    check_int("one write a step", fake_extra_saves - saves, 2);
    check_value(TEXT_AUTO_TIMEZONE, text(TEXT_OFF));
    tap(UI_KEY_RIGHT);
    check("auto time zone bit", fake_extra_bits & EXTRA_OPTION_AUTO_TIMEZONE);
    check_value(TEXT_THEME, text(TEXT_AUTO));
    tap(UI_KEY_RIGHT);
    check("a theme chosen", fake_theme != THEME_ID_AUTO);
    int theme = fake_theme;
    tap(UI_KEY_RED);
    check("back: the theme kept", (fake_theme == theme) && (theme != THEME_ID_AUTO));
    open_list(menus_quick_item(6)->target);
    check_str("quick menu 6: the options", field("title"), text(TEXT_OPTIONS));
    go(TEXT_LANGUAGE_MENU);
    check_str("English", value(), "English");
    tap(UI_KEY_LEFT);
    check_str("LEFT from the first: the last", value(), "Deutsch");
    tap(UI_KEY_RIGHT);
    check_str("RIGHT from the last: the first", value(), "English");
}

// Every row of the five lists to its lowest and highest, with the plain keys and with SK2: no step leaves a value
// settings.c would put back at the next power on. Low first, so each row ends at its highest (the brightness under
// day and night, the APO "with RF" behind the APO, are free when their turn comes); then with SK2 from the far end
// again, so its steps cross the inside of the range. The PIN switches ask for a PIN.
static void ranges(void)
{
    const ui_list_t *lists[] = {&sound_options, &general_options, &radio_options, &aprs_options,
                                menus_quick_item(9)->target};

    fixture();
    for (size_t l = 0; l < sizeof(lists) / sizeof(lists[0]); l++) {
        open_list(lists[l]);
        int count = atoi(field("count"));
        for (int i = 0; i < count; i++) {
            const ui_item_t *item = &lists[l]->items[i];
            bool pin = (item->label == TEXT_LOCK_PIN) || (item->label == TEXT_BOOT_PIN);
            char what[96];

            snprintf(what, sizeof(what), "%s row %d", text(lists[l]->title), i);
            check_str(what, row(), text(item->label));
            check_int(what, atoi(field("sel")), i);
            for (int pass = 0; !pin && (item->type != UI_ITEM_LIST) && (item->type != UI_ITEM_SCREEN) && (pass < 4);
                 pass++) {
                uint8_t key = (pass & 1) ? UI_KEY_RIGHT : UI_KEY_LEFT; // plain LEFT, RIGHT; SK2 LEFT, RIGHT
                const char *bad = NULL;
                int n;

                for (n = 0; (n < 420) && !bad; n++) { // the user power: 410 steps of 10 with SK2
                    if (pass >= 2) {
                        sk2_tap(key);
                    } else {
                        tap(key);
                    }
                    bad = out_of_range();
                }
                if ((item->label == TEXT_USER_POWER) && (pass >= 2)) { // 0 .. 4100 in steps of 10: both ends reached
                    check_int((key == UI_KEY_LEFT) ? "user power: SK2 down to 0" : "user power: SK2 up to 4100",
                              settings.user_power, (key == UI_KEY_LEFT) ? 0 : 4100);
                }
                if (bad) {
                    printf("FAIL %s, %s: %s%s step %d: %s, out of settings.c's range\n", text(lists[l]->title),
                           text(item->label), (pass >= 2) ? "SK2+" : "", (key == UI_KEY_LEFT) ? "LEFT" : "RIGHT", n,
                           bad);
                    failures++;
                }
            }
            tap(UI_KEY_DOWN);
        }
        tap(UI_KEY_RED);
        check("each list left with the back key", ui_top_screen() == &fake_home);
    }
}

// #521: every row numbered from 1, its number before its name
static void row_numbers(void)
{
    char what[64];

    fixture();
    open_list(&general_options);
    go(TEXT_KEY_LONG);
    int at = atoi(field("sel"));
    screen();
    snprintf(what, sizeof(what), "%d", at + 1);
    check_str("the selected row: its number", screen_row_number(text(TEXT_KEY_LONG)), what);
    tap(UI_KEY_DOWN);
    screen();
    snprintf(what, sizeof(what), "%d", at + 2);
    check_str("the next row: the next number", screen_row_number(row()), what);
}

// #521: a digit jumps to the row of that number; two digits within 0.5 s are one number while there is such a row,
// else the last digit starts a new one; 0 alone, or a number past the last row, moves nothing
static void digit_jump(void)
{
    fixture();
    open_list(&general_options);
    int count = atoi(field("count"));
    check("general options: 12 rows or more", count >= 12);
    tap(digit_key(3));
    check_str("3: the 3rd row", field("sel"), "2");
    tap(digit_key(1));
    tap(digit_key(2));
    check_str("1 then 2 at once: the 12th row", field("sel"), "11");
    fake_advance_ms(600);
    tap(digit_key(1));
    fake_advance_ms(600);
    tap(digit_key(2));
    check_str("1, 0.6 s, then 2: the 2nd row", field("sel"), "1");
    fake_advance_ms(600);
    tap(digit_key(0));
    check_str("0 alone: nothing", field("sel"), "1");
    fake_advance_ms(600);
    tap(digit_key(9));
    tap(digit_key(9));
    check_str("9 then 9 (no 99th row): the 9th", field("sel"), "8");
    check("the digits change no value", ui_top_screen() == &list_screen);
}

// The main menu: * locks the keypad, # switches the PTT lock
static void main_menu_keys(void)
{
    text_id_t line1 = TEXT_COUNT;
    const char *line2;

    fixture();
    open_list(&main_menu);
    tap(UI_KEY_HASH);
    check("#: the PTT locked", lock_screen_is_ptt_locked() && !lock_screen_is_keypad_locked());
    check("#: home, \"Locked\" a moment", (ui_top_screen() == &fake_home) && ui_unit_notice(&line1, &line2) &&
                                               (line1 == TEXT_LOCKED));
    tap(UI_KEY_RIGHT); // the bubble goes
    open_list(&main_menu);
    tap(UI_KEY_HASH);
    check("# again: unlocked", !lock_screen_is_ptt_locked());
    open_list(&main_menu);
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_STAR);
    check("*: the keypad locked", lock_screen_is_keypad_locked());
    check("home", ui_top_screen() == &fake_home);
    lock_screen_unlock();
    tap(UI_KEY_RIGHT);
    fake_cable_recent = true;
    open_list(&main_menu);
    tap(UI_KEY_STAR);
    check("*: not while the CPS is on the cable", !lock_screen_is_keypad_locked());
}

// A quick key keeps the main firmware's menu number (menuSystem.h, in the codeplug): each opens the same item, and back
static void quick_ids(void)
{
    static const struct {
        int menu;
        text_id_t label;
    } ids[] = {{1, TEXT_CONTACTS},        {2, TEXT_ZONE},           {3, TEXT_RADIO_INFO},     {4, TEXT_RSSI},
               {5, TEXT_LAST_HEARD},      {6, TEXT_OPTIONS},        {7, TEXT_GENERAL_OPTIONS}, {8, TEXT_RADIO_OPTIONS},
               {9, TEXT_DISPLAY_OPTIONS}, {10, TEXT_SOUND_OPTIONS}, {11, TEXT_SATELLITE},     {12, TEXT_GPS},
               {19, TEXT_CALIBRATION},    {23, TEXT_CHANNEL_DETAILS}, {24, TEXT_FIRMWARE_INFO}, {25, TEXT_APRS_OPTIONS},
               {26, TEXT_FM_RADIO}};
    int known = 0;

    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        const ui_item_t *item = menus_quick_item(ids[i].menu);
        char what[48];

        snprintf(what, sizeof(what), "quick menu %d", ids[i].menu);
        check(what, item && (item->label == ids[i].label) && (menus_quick_id(item) == ids[i].menu));
    }
    for (int menu = -1; menu < 64; menu++) {
        known += menus_quick_item(menu) != NULL;
    }
    check_int("no other menu number known", known, (int)(sizeof(ids) / sizeof(ids[0])));
    check_int("an item that is no quick menu", menus_quick_id(&general_options.items[0]), -1);
}

const scenario_t options_scenarios[] = {
    {"op_sound_rows", sound_rows},
    {"op_aprs_denoise", aprs_denoise_row},
    {"op_sound_silent", sound_silent},
    {"op_timeout_beep", timeout_beep},
    {"op_rx_agc", rx_agc},
    {"op_rx_beep", rx_beep},
    {"op_vox", vox},
    {"op_prompt", prompt},
    {"op_tx_tones", tx_tones},
    {"op_saved_on_change", saved_on_change},
    {"op_row_numbers", row_numbers},
    {"op_digit_jump", digit_jump},
    {"op_general", general_values},
    {"op_sat_elevation", sat_elevation},
    {"op_ssb_tx", ssb_tx},
    {"op_apo", apo},
    {"op_gps", gps_modes},
    {"op_radio", radio_values},
    {"op_power_to_all", power_to_all},
    {"op_aprs_fields", aprs_fields},
    {"op_aprs_via_left", aprs_via_left},
    {"op_aprs_smart_ranges", aprs_smart_ranges},
    {"op_display", display},
    {"op_ranges", ranges},
    {"op_main_menu_keys", main_menu_keys},
    {"op_quick_ids", quick_ids},
    {"op_p25_hang", p25_hang},
    {NULL, NULL},
};
