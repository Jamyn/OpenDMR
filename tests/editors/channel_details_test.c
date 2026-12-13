// The channel details (src/app/channel_details.c; docs/manual.en.md "Channel details"): the channel of the home
// screen edited row by row, each change in use at once and written once when the screen is left (the back key, held:
// home) or at the power off; no OK / Cancel since #521.
// The fixture's channel 2 is DMR (439.1 / 430.1 MHz, CC 1, power 3, TOT 4), channel 1 FM simplex, channel 3 FM.
#include <stddef.h>
#include <stdio.h>

#include "harness.h"
#include "channel_details.h"
#include "tones.h"
#include "widgets.h"
#include "list_screen.h"
#include "vfo_screen.h"

// The rows, in the screen's order (channel_details.c ITEM_x). go() counts key taps by them, so when upstream adds,
// removes or moves a row, update this: open_channel() says so if the count differs, cd_row_order names the row
enum {
    NAME, RX, TX, MODE, DMR_ID, COLOUR_CODE, TIMESLOT, TG_LIST, CONTACT, RX_CSS, TX_CSS, BANDWIDTH, STEP, TOT,
    RX_ONLY, P25_TRUNK, NXDN_RATE, ZONE_SKIP, ALL_SKIP, VOX, POWER, SQUELCH, BEEP, ECO, TA_TS1, TA_TS2, APRS,
    FORCE_DMO, ROWS
};

#define OFF(field) ((uint32_t)offsetof(codeplug_channel_t, field))
#define TONE    "Tone"     // the tone rows (format_css()): the receive one, the transmit one
#define TONE_TX "Tone(TX)"


static int at; // the row selected

// "row/ROWS", the position the title shows on row (0: the first)
static const char *position(int row)
{
    static char text_out[16];

    snprintf(text_out, sizeof(text_out), "%d/%d", row + 1, ROWS);
    return text_out;
}

// A screen with another number of rows than the enum: every later go() lands on the wrong row, so say why first
static void rows_as_enum(void)
{
    int row, count;

    screen();
    for (int i = 0; i < shown_count; i++) {
        if ((sscanf(shown[i].text, "%d/%d", &row, &count) == 2) && (row == 1) && (count != ROWS)) {
            printf("FAIL channel_details.c shows %d rows, the enum at the top of channel_details_test.c %d: update it "
                   "in ITEM_x order\n", count, ROWS);
            failures++;
        }
    }
}

static codeplug_channel_t stored(int number)
{
    codeplug_channel_t c;

    codeplug_get_channel(number, &c);
    return c;
}

static void open_channel(int number)
{
    home_channel(number);
    ui_push(&channel_details_screen, NULL);
    at = NAME;
    rows_as_enum();
    flash_snapshot();
    fw_writes = 0;
}

static void go(int row)
{
    for (; at < row; at++) {
        tap(UI_KEY_DOWN);
    }
    for (; at > row; at--) {
        tap(UI_KEY_UP);
    }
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

static const char *value(const char *label)
{
    screen();
    return screen_value(label);
}

static bool on_details(void)
{
    return ui_top_screen() == &channel_details_screen;
}

// Left with the back key: home, and only the octets [from, from + length) of the channel's record changed
static void save_only(const char *what, int number, uint32_t from, uint32_t length)
{
    char label[96];
    int count = 0;

    tap(UI_KEY_RED);
    snprintf(label, sizeof(label), "%s: the back key goes home", what);
    check(label, ui_unit_depth() == 1);
    snprintf(label, sizeof(label), "%s: only the edited octets of channel %d written", what, number);
    check(label, flash_changed_only(CHANNEL_RECORD(number) + from, length, &count));
    snprintf(label, sizeof(label), "%s: something written", what);
    check(label, count > 0);
}

/* ---- what is shown ---- */

// Each row's name, walked on a DMR channel: a row added, removed or moved upstream is named here instead of through the
// checks that then edit the wrong row
static void row_order(void)
{
    static const text_id_t names[ROWS] = {
        [NAME] = TEXT_NAME, [RX] = TEXT_RX, [TX] = TEXT_TX, [MODE] = TEXT_MODE, [DMR_ID] = TEXT_DMR_ID,
        [COLOUR_CODE] = TEXT_COLOUR_CODE, [TIMESLOT] = TEXT_TIMESLOT, [TG_LIST] = TEXT_TG_LIST,
        [CONTACT] = TEXT_CONTACT, [RX_CSS] = TEXT_UI_TONE, [TX_CSS] = TEXT_COUNT, [BANDWIDTH] = TEXT_BANDWIDTH,
        [STEP] = TEXT_STEPFREQ, [TOT] = TEXT_TOT, [RX_ONLY] = TEXT_RX_ONLY, [P25_TRUNK] = TEXT_P25_TRUNK_FOLLOW,
        [NXDN_RATE] = TEXT_NXDN_RATE, [ZONE_SKIP] = TEXT_ZONE_SKIP, [ALL_SKIP] = TEXT_ALL_SKIP, [VOX] = TEXT_VOX,
        [POWER] = TEXT_CHANNEL_POWER,
        [SQUELCH] = TEXT_SQUELCH, [BEEP] = TEXT_BEEP, [ECO] = TEXT_ECO, [TA_TS1] = TEXT_TRANSMITTALKERALIASTS1,
        [TA_TS2] = TEXT_TRANSMITTALKERALIASTS2, [APRS] = TEXT_APRS, [FORCE_DMO] = TEXT_DMR_FORCE_DMO,
    };

    open_channel(2);
    for (int row = 0; row < ROWS; row++) {
        const char *want = (row == TX_CSS) ? TONE_TX : text(names[row]);
        const char *got = NULL;
        char what[96];

        go(row);
        screen();
        for (int line = 0; line < LIST_VIEW_ROWS; line++) {
            if (list_row_index(line, row, ROWS) == row) {
                got = screen_row_name(line);
            }
        }
        snprintf(what, sizeof(what), "row %d of the enum (%s): its name on the screen", row + 1, position(row));
        check_str(what, got, want);
    }
}

static void rows_shown(void)
{
    open_channel(2);
    screen();
    check_str("title", screen_title(), text(TEXT_CHANNEL_DETAILS));
    check("position: the first row", screen_has(position(NAME)));
    check_str("name", screen_value(text(TEXT_NAME)), "Repeater DMR");
    check_str("rx", screen_value(text(TEXT_RX)), "439.10000MHz");
    check_str("tx", screen_value(text(TEXT_TX)), "430.10000MHz");
    check_str("mode", screen_value(text(TEXT_MODE)), "DMR");
    check_str("no channel DMR ID", screen_value(text(TEXT_DMR_ID)), text(TEXT_NONE));
    check_str("no menu key hint", soft_left(), "");
    check_str("on the name: Back", soft_right(), text(TEXT_UI_BACK));

    go(COLOUR_CODE);
    check_str("colour code", value(text(TEXT_COLOUR_CODE)), "1");
    check_str("timeslot", screen_value(text(TEXT_TIMESLOT)), "1");
    check_str("no TG list", screen_value(text(TEXT_TG_LIST)), text(TEXT_NONE));
    check_str("contact by name", screen_value(text(TEXT_CONTACT)), "World");
    go(BANDWIDTH);
    check_str("DMR: tones not used", value(TONE), text(TEXT_N_A));
    check_str("DMR: no bandwidth choice", screen_value(text(TEXT_BANDWIDTH)), text(TEXT_N_A));
    go(TOT);
    check_str("TOT in 15 s units", value(text(TEXT_TOT)), "60s");
    check_str("step, no zeros after the point", screen_value(text(TEXT_STEPFREQ)), "2.5kHz");
    check_str("rx only", screen_value(text(TEXT_RX_ONLY)), text(TEXT_OFF));
    go(SQUELCH);
    check_str("power level 3", value(text(TEXT_CHANNEL_POWER)), bars_power_label(2));
    check_str("DMR: no squelch", screen_value(text(TEXT_SQUELCH)), text(TEXT_N_A));
    check_str("beep on", screen_value(text(TEXT_BEEP)), text(TEXT_ON));
    check_str("eco on", screen_value(text(TEXT_ECO)), text(TEXT_ON));
    check_str("vox off", screen_value(text(TEXT_VOX)), text(TEXT_OFF));
    go(FORCE_DMO);
    screen();
    check("position: the last row", screen_has(position(FORCE_DMO)));
    check_str("talker alias TS1 off", screen_value(text(TEXT_TRANSMITTALKERALIASTS1)), text(TEXT_OFF));
    check_str("DMR: the APRS configuration too (#269), none", screen_value(text(TEXT_APRS)), text(TEXT_NONE));
    check_str("force DMO off", screen_value(text(TEXT_DMR_FORCE_DMO)), text(TEXT_OFF));
    tap(UI_KEY_DOWN);
    screen();
    check("DOWN on the last row: the first", screen_has(position(NAME)));
    tap(UI_KEY_UP);
    screen();
    check("UP on the first row: the last", screen_has(position(FORCE_DMO)));
    check_int("looking writes nothing", fw_writes, 0);
}

static void fm_rows_shown(void)
{
    open_channel(3);
    screen();
    check_str("FM: no DMR ID", screen_value(text(TEXT_DMR_ID)), text(TEXT_N_A));
    check_str("FM: no colour code", screen_value(text(TEXT_COLOUR_CODE)), text(TEXT_N_A));
    check_str("FM: no timeslot", screen_value(text(TEXT_TIMESLOT)), text(TEXT_N_A));
    go(RX_CSS);
    check_str("FM: the receive CTCSS", value(TONE), "88.5Hz");
    check_str("FM: no transmit tone", screen_value(TONE_TX), text(TEXT_NONE));
    check_str("FM: 12.5 kHz", screen_value(text(TEXT_BANDWIDTH)), "12.5kHz");
    check_str("FM: no TG list", screen_value(text(TEXT_TG_LIST)), text(TEXT_N_A));
    home_channel_edit()->tx_tone = TONES_DCS | 0x023;
    check_str("a DCS code", value(TONE_TX), "D023N");
    go(SQUELCH);
    check_str("FM: squelch 10 is 45 %", value(text(TEXT_SQUELCH)), "45%");
    check_str("power from the settings", screen_value(text(TEXT_CHANNEL_POWER)), text(TEXT_FROM_MASTER));
    go(APRS);
    check_str("FM: no APRS configuration", value(text(TEXT_APRS)), text(TEXT_NONE));
    check_str("FM: no talker alias", screen_value(text(TEXT_TRANSMITTALKERALIASTS2)), text(TEXT_N_A));
    check_str("FM: no force DMO", screen_value(text(TEXT_DMR_FORCE_DMO)), text(TEXT_N_A));
    go(TOT);
    check_str("TOT off", value(text(TEXT_TOT)), text(TEXT_OFF));
}

/* ---- save and back ---- */

static void save_colour_code(void)
{
    open_channel(2);
    go(COLOUR_CODE);
    right(2);
    check_str("colour code 3", value(text(TEXT_COLOUR_CODE)), "3");
    check_str("changed: no OK", soft_left(), "");
    check_str("changed: the knob, no Cancel", soft_right(), text(TEXT_UI_CHANGE));
    check_int("nothing written before it is left", fw_writes, 0);
    save_only("colour code", 2, OFF(tx_colour), 1);
    check_int("colour code saved", stored(2).tx_colour, 3);
}

// The back key keeps what changed: in use on the home screen's channel, written once; held (home) the same
static void back_writes(void)
{
    open_channel(2);
    go(COLOUR_CODE);
    right(3);
    go(TOT);
    left(2);
    go(POWER);
    right(1);
    check("in use at once", (home_channel_edit()->tx_colour == 4) && (home_channel_edit()->tot == 2) &&
                                (home_channel_edit()->libre_dmr_power == 4));
    save_only("back", 2, OFF(libre_dmr_power), OFF(tx_colour) + 1 - OFF(libre_dmr_power));
    codeplug_channel_t c = stored(2);
    check("back: all three written", (c.tx_colour == 4) && (c.tot == 2) && (c.libre_dmr_power == 4));

    open_channel(2);
    go(COLOUR_CODE);
    right(1);
    hold(UI_KEY_RED); // held: home
    check("held back: home", ui_unit_depth() == 1);
    check_int("held back: written", stored(2).tx_colour, 5);
}

// Changed and changed back: nothing written; the menu key does not leave (it ends the name's typing)
static void back_unchanged(void)
{
    open_channel(2);
    go(COLOUR_CODE);
    right(1);
    left(1);
    press(UI_KEY_GREEN);
    release(UI_KEY_GREEN);
    check("the menu key: still on the details", on_details());
    tap(UI_KEY_RED);
    check("back: home", ui_unit_depth() == 1);
    check_int("nothing changed: nothing written", fw_writes, 0);
}

/* ---- value limits ---- */

static void colour_code_limits(void)
{
    open_channel(2);
    go(COLOUR_CODE);
    left(3);
    check_str("colour code stops at 0", value(text(TEXT_COLOUR_CODE)), "0");
    right(20);
    check_str("colour code stops at 15", value(text(TEXT_COLOUR_CODE)), "15");
    rotary(-3);
    check_str("the knob: 3 down", value(text(TEXT_COLOUR_CODE)), "12");
    repeat(UI_KEY_RIGHT);
    check_str("held RIGHT: one up", value(text(TEXT_COLOUR_CODE)), "13");
    save_only("colour code limits", 2, OFF(tx_colour), 1);
    check_int("colour code 13 saved", stored(2).tx_colour, 13);
}

static void squelch_limits(void)
{
    open_channel(1);
    go(SQUELCH);
    left(15);
    check_str("squelch 0: the settings' one", value(text(TEXT_SQUELCH)), text(TEXT_FROM_MASTER));
    right(1);
    check_str("squelch 1: 0 %", value(text(TEXT_SQUELCH)), "0%");
    right(40);
    check_str("squelch stops at 21: 100 %", value(text(TEXT_SQUELCH)), "100%");
    save_only("squelch", 1, OFF(sql), 1);
    check_int("squelch 21 saved", stored(1).sql, 21);

    open_channel(2);
    go(SQUELCH);
    right(3);
    check_int("DMR: the squelch does not change", home_channel_edit()->sql, 10);
}

static void power_limits(void)
{
    open_channel(2);
    go(POWER);
    right(20);
    check_str("power stops at 10: user power", value(text(TEXT_CHANNEL_POWER)), bars_power_label(9));
    left(20);
    check_str("power 0: the settings' one", value(text(TEXT_CHANNEL_POWER)), text(TEXT_FROM_MASTER));
    right(1);
    check_str("power 1: the lowest", value(text(TEXT_CHANNEL_POWER)), bars_power_label(0));
    save_only("power", 2, OFF(libre_dmr_power), 1);
    check_int("power 1 saved", stored(2).libre_dmr_power, 1);
}

static void tot_limits(void)
{
    open_channel(2);
    go(TOT);
    left(10);
    check_str("TOT stops at 0: off", value(text(TEXT_TOT)), text(TEXT_OFF));
    right(300);
    check_str("TOT stops at 255 (3825 s)", value(text(TEXT_TOT)), "3825s");
    save_only("TOT", 2, OFF(tot), 1);
    check_int("TOT 255 saved", stored(2).tot, 255);
}

static void step_limits(void)
{
    open_channel(1);
    go(STEP);
    left(1);
    check_str("step stops at the first", value(text(TEXT_STEPFREQ)), "2.5kHz");
    right(1);
    check_str("step 5 kHz", value(text(TEXT_STEPFREQ)), "5kHz");
    right(1);
    check_str("step 6.25 kHz", value(text(TEXT_STEPFREQ)), "6.25kHz");
    right(10);
    check_str("step stops at 50 kHz", value(text(TEXT_STEPFREQ)), "50kHz");
    save_only("step", 1, OFF(vfo_flag5), 1);
    check_int("step 7 in the high nibble", stored(1).vfo_flag5 >> 4, 7);
}

// USB and LSB have their own steps, 0.1 - 10 kHz (#471): to or from USB / LSB the step goes to the first of the other
// list; between USB and LSB the same step stays
static void ssb_step(void)
{
    open_channel(1);
    go(STEP);
    left(10);
    right(3);
    check_str("FM: step 10 kHz", value(text(TEXT_STEPFREQ)), "10kHz");
    go(MODE);
    right(2); // FM, AM, USB
    check_str("mode USB", value(text(TEXT_MODE)), "USB");
    go(STEP);
    check_str("USB: the first SSB step", value(text(TEXT_STEPFREQ)), "0.1kHz");
    check_int("USB: step index 0", home_channel_edit()->vfo_flag5 >> 4, 0);
    left(1);
    check_str("USB: LEFT stops at 0.1 kHz", value(text(TEXT_STEPFREQ)), "0.1kHz");
    right(2);
    check_str("USB: RIGHT 2 steps, 1 kHz", value(text(TEXT_STEPFREQ)), "1kHz");
    check_int("USB: step index 2", home_channel_edit()->vfo_flag5 >> 4, 2);
    go(MODE);
    right(1);
    check_str("mode LSB", value(text(TEXT_MODE)), "LSB");
    go(STEP);
    check_str("LSB: the USB step kept", value(text(TEXT_STEPFREQ)), "1kHz");
    right(10);
    check_str("LSB: RIGHT stops at 10 kHz", value(text(TEXT_STEPFREQ)), "10kHz");
    go(MODE);
    left(3); // LSB, USB, AM, FM
    check_str("mode FM", value(text(TEXT_MODE)), "FM");
    go(STEP);
    check_str("FM: the first step again", value(text(TEXT_STEPFREQ)), "2.5kHz");
    check_int("FM: step index 0 again", home_channel_edit()->vfo_flag5 >> 4, 0);
    right(1); // the stored step was the first: a change, so the save writes
    check_str("FM: RIGHT, 5 kHz", value(text(TEXT_STEPFREQ)), "5kHz");
    save_only("step", 1, OFF(vfo_flag5), 1);
    check_int("FM: step index 1 saved in the high nibble", stored(1).vfo_flag5 >> 4, 1);
}

/* ---- the channel DMR ID: libre_dmr_flag1 0x80, the ID in rx_signaling, arts_interval, encrypt (codeplug.h) ---- */

static void dmr_id_round_trip(void)
{
    open_channel(2);
    go(DMR_ID);
    type("3101234");
    screen();
    check("typing: the label of the entry", screen_has(text(TEXT_DMR_ID)));
    check_str("typing: OK", soft_left(), text(TEXT_UI_OK));
    check_str("typing: LEFT deletes", soft_right(), text(TEXT_UI_DELETE));
    press(UI_KEY_GREEN); // the menu key takes the number
    release(UI_KEY_GREEN);
    check("the number taken: still on the details", on_details());
    check_str("the channel DMR ID shown", value(text(TEXT_DMR_ID)), "3101234");
    save_only("DMR ID", 2, OFF(libre_dmr_flag1), 4);
    check("flag 0x80 set", (flash_byte(CHANNEL_RECORD(2) + OFF(libre_dmr_flag1)) & 0x80) != 0);
    check_int("rx_signaling: bits 23 - 16", flash_byte(CHANNEL_RECORD(2) + OFF(rx_signaling)), 0x2F);
    check_int("arts_interval: bits 15 - 8", flash_byte(CHANNEL_RECORD(2) + OFF(arts_interval)), 0x52);
    check_int("encrypt: bits 7 - 0", flash_byte(CHANNEL_RECORD(2) + OFF(encrypt)), 0x32);
    codeplug_init(); // read back as at start
    codeplug_channel_t c = stored(2);
    check_int("the channel DMR ID read back", (long)codeplug_channel_dmr_id(&c), 3101234);

    // 0: none again, the default bytes 0x001600
    open_channel(2);
    go(DMR_ID);
    type("0");
    press(UI_KEY_GREEN);
    check_str("0: no channel DMR ID", value(text(TEXT_DMR_ID)), text(TEXT_NONE));
    save_only("DMR ID 0", 2, OFF(libre_dmr_flag1), 4);
    c = stored(2);
    check_int("0: flag 0x80 cleared", c.libre_dmr_flag1 & 0x80, 0);
    check("0: the default bytes", (c.rx_signaling == 0x00) && (c.arts_interval == 0x16) && (c.encrypt == 0x00));
}

static void dmr_id_limits(void)
{
    open_channel(2);
    go(DMR_ID);
    type("16777215"); // the 8th digit sets it
    check_str("16777215 taken", value(text(TEXT_DMR_ID)), "16777215");
    check("taken: the ack beep", beep == SOUND_ACK);
    type("16777216");
    check("16777216 refused: the error beep", beep == SOUND_ERROR);
    screen();
    check("refused: still typing", screen_has(text(TEXT_UI_DELETE)));
    check_int("refused: the ID kept", (long)codeplug_channel_dmr_id(home_channel_edit()), 16777215);
    tap(UI_KEY_6); // the last digit again: refused again
    tap(UI_KEY_LEFT);
    tap(UI_KEY_LEFT);
    type("09"); // 1677709
    press(UI_KEY_GREEN);
    check_str("LEFT deletes a digit", value(text(TEXT_DMR_ID)), "1677709");
    type("55");
    tap(UI_KEY_RED); // cancels the typing, not the screen
    check("the right key cancels the typing", on_details());
    check_str("cancelled typing: the ID kept", value(text(TEXT_DMR_ID)), "1677709");
    save_only("DMR ID limits", 2, OFF(libre_dmr_flag1), 4);
    codeplug_channel_t c = stored(2);
    check_int("1677709 saved", (long)codeplug_channel_dmr_id(&c), 1677709);

    open_channel(1); // FM: no DMR ID to type
    go(DMR_ID);
    type("123");
    screen();
    check("FM: digits type no DMR ID", !screen_has(text(TEXT_UI_DELETE)));
    check_int("FM: nothing set", (long)codeplug_channel_dmr_id(home_channel_edit()), 0);
}

/* ---- frequencies ---- */

static void frequencies(void)
{
    open_channel(1);
    go(RX);
    tap(UI_KEY_0);
    screen();
    check("no frequency below 100 MHz: 0 types nothing", !screen_has(text(TEXT_UI_DELETE)));
    type("1445"); // 144.5 MHz, the menu key fills the rest with zeros
    screen();
    check("Rx typed: MHz shown", screen_has("MHz"));
    check("Rx typed: its label", screen_has(text(TEXT_UI_RX)));
    press(UI_KEY_GREEN);
    check_str("Rx 144.50000 MHz", value(text(TEXT_RX)), "144.50000MHz");
    type("9"); // 900 MHz: out of the bands
    tap(UI_KEY_GREEN);
    check("out of band: the error beep", beep == SOUND_ERROR);
    tap(UI_KEY_RED);
    check_str("out of band: Rx kept", value(text(TEXT_RX)), "144.50000MHz");
    go(TX);
    type("14460000"); // the 8th digit sets it
    check_str("Tx 144.60000 MHz", value(text(TEXT_TX)), "144.60000MHz");
    save_only("frequencies", 1, OFF(rx_freq), 8);
    codeplug_channel_t c = stored(1);
    check("frequencies saved", (c.rx_freq == 14450000) && (c.tx_freq == 14460000));
}

// LEFT / RIGHT on Rx / Tx: Tx = Rx plus the next repeater shift (0, 0.6, 1.0, 1.5 ... 9.4 MHz, either way)
static void repeater_shift(void)
{
    open_channel(1); // 146.52 simplex
    go(TX);
    right(1);
    check_str("+0.6 MHz", value(text(TEXT_TX)), "147.12000MHz");
    right(1);
    check_str("+1.0 MHz", value(text(TEXT_TX)), "147.52000MHz");
    left(3);
    check_str("-0.6 MHz", value(text(TEXT_TX)), "145.92000MHz");
    right(1);
    check_str("back to simplex", value(text(TEXT_TX)), "146.52000MHz");
    left(11);
    check_str("-9.4 MHz", value(text(TEXT_TX)), "137.12000MHz");
    left(1);
    check_str("no shift past the last", value(text(TEXT_TX)), "137.12000MHz");
    save_only("shift", 1, OFF(tx_freq), 4);
    check_int("back: the shift written", (long)stored(1).tx_freq, 13712000);

    open_channel(1);
    go(TX);
    right(11);
    check_str("the written shift: back to simplex", value(text(TEXT_TX)), "146.52000MHz");
    home_channel_edit()->rx_freq = 17950000; // 179.5 MHz: +0.6 is past the band's end (180 MHz)
    go(RX);
    right(1);
    check_str("a shift out of the band is not taken", value(text(TEXT_TX)), "146.52000MHz");
}

/* ---- flags and choices ---- */

static void flags(void)
{
    open_channel(2);
    go(TIMESLOT);
    right(1);
    check_str("timeslot 2", value(text(TEXT_TIMESLOT)), "2");
    go(RX_ONLY);
    right(1);
    check_str("rx only", value(text(TEXT_RX_ONLY)), text(TEXT_ON));
    go(ZONE_SKIP);
    right(1);
    check_str("zone skip", value(text(TEXT_ZONE_SKIP)), text(TEXT_ON));
    go(ALL_SKIP);
    right(1);
    check_str("all skip", value(text(TEXT_ALL_SKIP)), text(TEXT_ON));
    go(VOX);
    right(1);
    check_str("vox", value(text(TEXT_VOX)), text(TEXT_ON));
    go(BEEP);
    left(1);
    check_str("beep off", value(text(TEXT_BEEP)), text(TEXT_OFF));
    go(ECO);
    left(1);
    check_str("eco off", value(text(TEXT_ECO)), text(TEXT_OFF));
    go(TA_TS1);
    right(5);
    check_str("talker alias TS1: both, the last", value(text(TEXT_TRANSMITTALKERALIASTS1)), text(TEXT_BOTH));
    go(TA_TS2);
    right(1);
    check_str("talker alias TS2: APRS", value(text(TEXT_TRANSMITTALKERALIASTS2)), text(TEXT_APRS));
    go(FORCE_DMO);
    right(1);
    check_str("force DMO", value(text(TEXT_DMR_FORCE_DMO)), text(TEXT_ON));
    save_only("flags", 2, OFF(libre_dmr_flag1), OFF(flag4) + 1 - OFF(libre_dmr_flag1));
    codeplug_channel_t c = stored(2);
    check_int("flag2: timeslot 2", c.flag2, 0x40);
    check_int("flag4: vox, zone skip, all skip, rx only", c.flag4, 0x40 | 0x20 | 0x10 | 0x04);
    check_int("libre_dmr_flag1: no beep, no eco, force DMO", c.libre_dmr_flag1, 0x40 | 0x20 | 0x04);
    check_int("flag1: talker alias TS1 both, TS2 APRS", c.flag1, 0x03 | (0x01 << 2));
    check("the rest of the channel kept", (c.tx_colour == 1) && (c.libre_dmr_power == 3) && (c.tot == 4));

    open_channel(2); // and off again
    go(TIMESLOT);
    left(1);
    go(RX_ONLY);
    left(1);
    go(ZONE_SKIP);
    left(1);
    go(ALL_SKIP);
    left(1);
    go(VOX);
    left(1);
    go(BEEP);
    right(1);
    go(ECO);
    right(1);
    go(TA_TS1);
    left(5);
    go(TA_TS2);
    left(1);
    go(FORCE_DMO);
    left(1);
    tap(UI_KEY_RED);
    c = stored(2);
    check("all off again", (c.flag2 == 0) && (c.flag4 == 0) && (c.libre_dmr_flag1 == 0) && (c.flag1 == 0));
}

static void bandwidth_and_tones(void)
{
    open_channel(3);
    go(RX_CSS);
    right(1);
    check_str("Rx CTCSS: the next tone", value(TONE), "91.5Hz");
    repeat(UI_KEY_RIGHT);
    check_str("held: 5 tones on", value(TONE), "107.2Hz");
    go(TX_CSS);
    right(1);
    check_str("Tx CTCSS: the first tone", value(TONE_TX), "67.0Hz");
    left(1);
    check_str("Tx CTCSS: none again", value(TONE_TX), text(TEXT_NONE));
    go(BANDWIDTH);
    right(1);
    check_str("25 kHz", value(text(TEXT_BANDWIDTH)), "25kHz");
    save_only("tones and bandwidth", 3, OFF(rx_tone), OFF(flag4) + 1 - OFF(rx_tone));
    codeplug_channel_t c = stored(3);
    check_int("Rx tone 107.2 Hz", c.rx_tone, 1072);
    check_int("no Tx tone", c.tx_tone, CODEPLUG_CSS_NONE);
    check_int("25 kHz bit", c.flag4 & 0x02, 0x02);

    // DMR is 12.5 kHz: the mode switched to DMR clears the bit
    open_channel(3);
    go(MODE);
    right(4); // FM, AM, USB, LSB, DMR
    check_str("mode DMR", value(text(TEXT_MODE)), "DMR");
    check_int("DMR: 25 kHz cleared", home_channel_edit()->flag4 & 0x02, 0);
    go(RX_CSS);
    right(1);
    check_int("DMR: the tone does not change", home_channel_edit()->rx_tone, 1072);
    go(BANDWIDTH);
    right(1);
    check_int("DMR: 25 kHz not set", home_channel_edit()->flag4 & 0x02, 0);
    go(COLOUR_CODE);
    right(1);
    check_str("DMR from FM: the colour code steps", value(text(TEXT_COLOUR_CODE)), "1");
}

static void mode_values(void)
{
    open_channel(1);
    go(MODE);
    right(1);
    check_str("FM -> AM", value(text(TEXT_MODE)), "AM");
    left(2);
    check_str("FM <- D-STAR (wraps)", value(text(TEXT_MODE)), "D-STAR");
    go(COLOUR_CODE);
    check_str("D-STAR: simplex at first", value("RPT"), "DIRECT");
    right(1);
    check_str("D-STAR: via the settings' repeater", value("RPT"), "VA3BPF B");
    snprintf(fake_dstar_repeater, sizeof(fake_dstar_repeater), "-");
    check_str("D-STAR: no repeater set", value("RPT"), "-");
    snprintf(fake_dstar_repeater, sizeof(fake_dstar_repeater), "VA3BPF B");
    go(BANDWIDTH);
    check_str("D-STAR: 12.5 kHz", value(text(TEXT_BANDWIDTH)), "12.5kHz");
    check_str("D-STAR: no tone", screen_value(TONE), text(TEXT_N_A));
    go(MODE);
    left(1);
    check_str("D-STAR <- YSF", value(text(TEXT_MODE)), "YSF");
    go(COLOUR_CODE);
    check_str("YSF: DG-ID, not D-STAR's route bit", value("DG-ID"), "0");
    right(1);
    repeat(UI_KEY_RIGHT); // held: 10
    check_str("YSF: DG-ID 11", value("DG-ID"), "11");
    right(100);
    check_str("YSF: DG-ID stops at 99", value("DG-ID"), "99");
    go(BANDWIDTH);
    check_str("YSF: 12.5 kHz", value(text(TEXT_BANDWIDTH)), "12.5kHz");
    check_str("YSF: no tone", screen_value(TONE), text(TEXT_N_A));
    check_str("YSF: no transmit tone", screen_value(TONE_TX), text(TEXT_N_A));
    go(MODE);
    left(1);
    go(COLOUR_CODE);
    check_str("M17: CAN from another mode's byte", value("CAN"), "0");
    right(20);
    check_str("M17: CAN stops at 15", value("CAN"), "15");
    go(MODE);
    left(1);
    go(COLOUR_CODE);
    check_str("NXDN: the RAN from the CAN's byte", value("RAN"), "15");
    left(20);
    check_str("NXDN: RAN 0 receives all", value("RAN"), "0 (All)");
    repeat(UI_KEY_RIGHT); // held: 8
    check_str("NXDN: RAN 8", value("RAN"), "8");
    right(100);
    check_str("NXDN: RAN stops at 63", value("RAN"), "63");
    go(BANDWIDTH);
    check_str("NXDN48: 6.25 kHz", value(text(TEXT_BANDWIDTH)), "6.25kHz");
    go(NXDN_RATE); // #510: NXDN96 (flag3 0x02), received only, through the 12.5 kHz IF
    check_str("NXDN: NXDN48 at first", value(text(TEXT_NXDN_RATE)), "NXDN48");
    right(1);
    check_str("NXDN: RIGHT, NXDN96", value(text(TEXT_NXDN_RATE)), "NXDN96");
    check_int("NXDN96: flag3 0x02", home_channel_edit()->flag3 & CODEPLUG_FLAG3_NXDN96, CODEPLUG_FLAG3_NXDN96);
    check("NXDN96: receive only", codeplug_channel_rx_only(home_channel_edit()));
    go(BANDWIDTH);
    check_str("NXDN96: 12.5 kHz", value(text(TEXT_BANDWIDTH)), "12.5kHz");
    go(NXDN_RATE);
    left(1);
    check_str("NXDN: LEFT, NXDN48 again", value(text(TEXT_NXDN_RATE)), "NXDN48");
    go(MODE);
    left(1);
    go(COLOUR_CODE);
    check_str("P25: the default NAC", value("NAC"), "293");
    right(1);
    check_str("P25: NAC + 1", value("NAC"), "294");
    repeat(UI_KEY_RIGHT);
    check_str("P25: held, NAC + 0x10", value("NAC"), "2A4");
    repeat(UI_KEY_LEFT);
    left(0x294 + 5);
    check_str("P25: NAC stops at 0", value("NAC"), "000");
    for (int i = 0; i < 300; i++) {
        repeat(UI_KEY_RIGHT);
    }
    check_str("P25: NAC stops at FFF", value("NAC"), "FFF");
    left(0xFFF - 0xF7E);
    check_str("P25: F7E receives any", value("NAC"), "F7E (All)");
    go(NXDN_RATE);
    right(1);
    check_str("P25: no rate", value(text(TEXT_NXDN_RATE)), text(TEXT_N_A));
    check_int("P25: flag3's NXDN96 bit not set", home_channel_edit()->flag3 & CODEPLUG_FLAG3_NXDN96, 0);
    tap(UI_KEY_RED);
    check_int("back: written as P25", stored(1).mode, CODEPLUG_MODE_P25);
}

static void lists_by_name(void)
{
    open_channel(2);
    go(TG_LIST);
    right(1);
    check_str("TG list by name", value(text(TEXT_TG_LIST)), "Local");
    right(1);
    check_str("TG list: no more lists", value(text(TEXT_TG_LIST)), "Local");
    go(CONTACT);
    right(1);
    check_str("contact: the next", value(text(TEXT_CONTACT)), "USA");
    right(5);
    check_str("contact: stops at the last", value(text(TEXT_CONTACT)), "Bob");
    left(3);
    check_str("contact: none before the first", value(text(TEXT_CONTACT)), text(TEXT_NONE));
    right(1);
    save_only("lists", 2, OFF(rx_group_list), OFF(contact) + 2 - OFF(rx_group_list));
    codeplug_channel_t c = stored(2);
    check("TG list 1, contact 1 saved", (c.rx_group_list == 1) && (c.contact == 1));

    open_channel(2); // a TG list or contact number not in the codeplug: the number shown
    home_channel_edit()->rx_group_list = 9;
    home_channel_edit()->contact = CODEPLUG_CONTACTS_MAX + 5;
    go(TG_LIST);
    check_str("TG list not in the codeplug: its number", value(text(TEXT_TG_LIST)), "9");
    check_str("contact not in the codeplug: its number", screen_value(text(TEXT_CONTACT)), "1029");
    tap(UI_KEY_RED);

    open_channel(1); // FM: the APRS configuration
    go(APRS);
    right(1);
    check_str("APRS configuration by name", value(text(TEXT_APRS)), "APRS1");
    right(1);
    check_str("APRS: no more configurations", value(text(TEXT_APRS)), "APRS1");
    go(VOX);
    check_str("APRS: no VOX", value(text(TEXT_VOX)), text(TEXT_N_A));
    go(RX_CSS); // its voice uses the tones, as the CPS sets them (#400, fixed by #406)
    check("APRS: the tone shown", strcmp(value(TONE), text(TEXT_N_A)) != 0);
    right(1);
    check_int("APRS: the tone changed", home_channel_edit()->rx_tone, 670);
    check_str("APRS: the tone changed, shown", value(TONE), "67.0Hz");
    go(TG_LIST);
    right(1);
    check_int("FM: no TG list", home_channel_edit()->rx_group_list, 0);
    go(CONTACT);
    right(1);
    check_int("FM: no contact", home_channel_edit()->contact, 0);
    tap(UI_KEY_RED);
    check_int("APRS configuration 1 saved", stored(1).aprs_config_index, 1);
    check_int("APRS: its tone saved", stored(1).rx_tone, 670);

    open_channel(1);
    home_channel_edit()->aprs_config_index = 5; // not in the codeplug: its number
    go(APRS);
    check_str("APRS configuration not in the codeplug", value(text(TEXT_APRS)), "5");
}

// A channel's contact deleted from the contacts menu (its slot free, the name 0xFF): its number, as for one not in
// the codeplug, not an empty value
static void deleted_contact(void)
{
    codeplug_delete_contact(3);
    open_channel(2);
    home_channel_edit()->contact = 3;
    go(CONTACT);
    check_str("a deleted contact: its number", value(text(TEXT_CONTACT)), "3");
}

/* ---- the name ---- */

static void name_edit(void)
{
    open_channel(1); // "Simplex FM", the cursor after it
    tap(UI_KEY_2);   // a
    tap(UI_KEY_2);   // b (tapped again)
    timer();         // taken
    tap(UI_KEY_3);   // d
    check_str("letters typed", value(text(TEXT_NAME)), "Simplex FMbd");
    sk2_tap(UI_KEY_LEFT); // deletes the d
    check_str("SK2 + LEFT deletes", value(text(TEXT_NAME)), "Simplex FMb");
    rotary(1);
    check_str("the knob does not change the name", value(text(TEXT_NAME)), "Simplex FMb");
    save_only("name", 1, OFF(name), CODEPLUG_NAME_LENGTH);
    codeplug_channel_t c = stored(1);
    check("name saved, 0xFF filled", (memcmp(c.name, "Simplex FMb", 11) == 0) && ((uint8_t)c.name[11] == 0xFF));

    open_channel(1); // no empty name, as the CPS
    for (int i = 0; i < 12; i++) {
        sk2_tap(UI_KEY_LEFT);
    }
    check_str("all deleted", value(text(TEXT_NAME)), "");
    press(UI_KEY_GREEN);
    check("empty name: the menu key ends the typing, still on the details", on_details());
    check_int("empty name: nothing written", fw_writes, 0);
    tap(UI_KEY_RED);
    check("then back", !on_details());
    check_int("back: the empty name not taken, nothing written", fw_writes, 0);
}

/* ---- the VFO, no channel, power off ---- */

static void vfo_details(void)
{
    home_vfo(1);
    fake_vfos[1].libre_dmr_power = 3;
    ui_push(&channel_details_screen, NULL);
    at = NAME;
    flash_snapshot();
    screen();
    check_str("VFO B: its name", screen_value(text(TEXT_NAME)), "VFO B");
    tap(UI_KEY_2);
    check_str("VFO: the name is not edited", value(text(TEXT_NAME)), "VFO B");
    check("VFO: 2 jumps to the 2nd row, Rx", screen_has(position(RX)));
    at = RX;
    go(POWER); // #521: a VFO has its own power, never the settings' one
    right(2);
    check_str("VFO: its own power", value(text(TEXT_CHANNEL_POWER)), bars_power_label(4));
    left(10);
    check_str("VFO: LEFT stops at the lowest", value(text(TEXT_CHANNEL_POWER)), bars_power_label(0));
    go(COLOUR_CODE);
    right(4);
    tap(UI_KEY_RED);
    check_int("VFO: saved by the VFO screen", fake_vfo_saves, 1);
    check("VFO: only its power and colour code written",
          flash_changed_only(VFO_RECORD(1) + OFF(libre_dmr_power), OFF(tx_colour) + 1 - OFF(libre_dmr_power), NULL));
    check_int("VFO: colour code 5", fake_vfos[1].tx_colour, 5);
    check_int("VFO: power 1", fake_vfos[1].libre_dmr_power, 1);

    home_vfo(0);
    ui_push(&channel_details_screen, NULL);
    screen();
    check_str("VFO A: its name", screen_value(text(TEXT_NAME)), "VFO A");
    check_int("the current ref of VFO A", channel_details_current_ref(), -1);
    home_channel(3);
    check_int("the current ref of channel 3", channel_details_current_ref(), 3);
}

// #516: a VFO's contact or TG list changed in its details forgets what was picked on it (tx_target_vfo_forget()), its
// timeslot changed is set as * sets it (tx_target_vfo_set_timeslot()); another change does neither, nor a channel's
#define VFO_FLAG2_TIMESLOT_2 0x40 // channel_details.c's FLAG2_TIMESLOT_2: flag2's timeslot 2 bit
static void vfo_target(void)
{
    home_vfo(1);
    memset(fake_vfo_forgets, 0, sizeof(fake_vfo_forgets));
    memset(fake_vfo_timeslot, 0, sizeof(fake_vfo_timeslot));
    ui_push(&channel_details_screen, NULL);
    at = NAME;
    go(COLOUR_CODE);
    right(1);
    tap(UI_KEY_RED);
    check("a colour code: nothing forgotten, no timeslot set",
          (fake_vfo_forgets[0] == 0) && (fake_vfo_forgets[1] == 0) && (fake_vfo_timeslot[1] == 0));

    uint16_t contact = fake_vfos[1].contact;
    ui_push(&channel_details_screen, NULL);
    at = NAME;
    go(CONTACT);
    right(1);
    tap(UI_KEY_RED);
    check("the contact changed", fake_vfos[1].contact != contact);
    check_int("the contact changed: VFO B's pick forgotten", fake_vfo_forgets[1], 1);
    check_int("the contact changed: VFO A's kept", fake_vfo_forgets[0], 0);
    check_int("the contact changed: no timeslot set", fake_vfo_timeslot[1], 0);

    ui_push(&channel_details_screen, NULL);
    at = NAME;
    go(TIMESLOT);
    right(1);
    tap(UI_KEY_RED);
    check_str("VFO B on timeslot 2", (fake_vfos[1].flag2 & VFO_FLAG2_TIMESLOT_2) ? "2" : "1", "2");
    check_int("the timeslot changed: set to 2", fake_vfo_timeslot[1], 2);
    check_int("the timeslot changed: nothing forgotten", fake_vfo_forgets[1], 1);
    ui_push(&channel_details_screen, NULL);
    at = NAME;
    go(TIMESLOT);
    left(1);
    tap(UI_KEY_RED);
    check_int("back to timeslot 1: set to 1", fake_vfo_timeslot[1], 1);

    uint8_t list = fake_vfos[1].rx_group_list;
    ui_push(&channel_details_screen, NULL);
    at = NAME;
    go(TG_LIST);
    right(1);
    tap(UI_KEY_RED);
    check("the TG list changed", fake_vfos[1].rx_group_list != list);
    check_int("the TG list changed: VFO B's pick forgotten", fake_vfo_forgets[1], 2);

    open_channel(2);
    go(CONTACT);
    right(1);
    tap(UI_KEY_RED);
    check("a channel's contact: no VFO's pick forgotten", (fake_vfo_forgets[0] == 0) && (fake_vfo_forgets[1] == 2));
}

static void no_channel(void)
{
    home_channel(0);
    ui_push(&channel_details_screen, NULL);
    screen();
    check("no channel: none shown", screen_has(text(TEXT_NONE)));
    check_str("no channel: Back only", soft_right(), text(TEXT_UI_BACK));
    check_str("no channel: no OK", soft_left(), "");
    tap(UI_KEY_RIGHT);
    press(UI_KEY_GREEN);
    tap(UI_KEY_RED);
    check("no channel: back", ui_top_screen() != &channel_details_screen);
    check_int("no channel: nothing written", fw_writes, 0);
}

// Switched off on the screen: written as leaving it does (the power off saver), then nothing more once left
static void power_off(void)
{
    open_channel(2);
    go(COLOUR_CODE);
    right(2);
    fw_power_off();
    check_int("power off: the channel written", stored(2).tx_colour, 3);
    check("power off: only its colour code", flash_changed_only(CHANNEL_RECORD(2) + OFF(tx_colour), 1, NULL));
    tap(UI_KEY_RED);

    home_vfo(0);
    ui_push(&channel_details_screen, NULL);
    at = NAME;
    flash_snapshot();
    go(SQUELCH);
    right(3);
    int saves = fake_vfo_saves;
    fw_power_off();
    check_int("power off: the VFO saved", fake_vfo_saves, saves + 1);
    check_int("power off: its squelch", fake_vfos[0].sql, 13);

    tap(UI_KEY_RED); // left: a power off now changes nothing
    saves = fake_vfo_saves;
    fw_power_off();
    check_int("power off after leaving: no VFO save", fake_vfo_saves, saves);
}

const scenario_t channel_details_scenarios[] = {
    {"cd_row_order", row_order},
    {"cd_rows", rows_shown},
    {"cd_fm_rows", fm_rows_shown},
    {"cd_save", save_colour_code},
    {"cd_back", back_writes},
    {"cd_back_unchanged", back_unchanged},
    {"cd_colour_code", colour_code_limits},
    {"cd_squelch", squelch_limits},
    {"cd_power", power_limits},
    {"cd_tot", tot_limits},
    {"cd_step", step_limits},
    {"cd_ssb_step", ssb_step},
    {"cd_dmr_id", dmr_id_round_trip},
    {"cd_dmr_id_limits", dmr_id_limits},
    {"cd_frequencies", frequencies},
    {"cd_shift", repeater_shift},
    {"cd_flags", flags},
    {"cd_tones", bandwidth_and_tones},
    {"cd_modes", mode_values},
    {"cd_lists", lists_by_name},
    {"cd_deleted_contact", deleted_contact},
    {"cd_name", name_edit},
    {"cd_vfo", vfo_details},
    {"cd_vfo_target", vfo_target}, // #516
    {"cd_no_channel", no_channel},
    {"cd_power_off", power_off},
    {NULL, NULL},
};
