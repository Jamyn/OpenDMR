// The channel grid (channel_grid.c, channel_details.c, channel_actions.c, channel_value.c; docs/manual.en.md "Editing
// (hold the menu key)"): the knob changes a tile at once, written when the grid is left or at the power off; the menu
// key opens its value page (OK / Undo) or does its action. channel_grid_describe() is the screen's test interface.
#include <stddef.h>
#include <stdlib.h>

#include "harness.h"
#include "channel_details.h"
#include "channel_grid.h"
#include "channel_value.h"
#include "channel_actions.h"
#include "settings.h"
#include "widgets.h"

#define BIT_DUAL_WATCH    (1UL << 10) // settings.bitfield_options (channel_actions.c)
#define BIT_DISTANCE_SORT (1UL << 20)
#define CARDS             2 // RX and TX: the grid's first two items

#define OFF(field) ((uint32_t)offsetof(codeplug_channel_t, field))

// A field of channel_grid_describe(); NULL when another screen is on top
static const char *field(const char *name)
{
    static char out[256];
    static char found[64];

    if (!channel_grid_describe(out, sizeof(out))) {
        return NULL;
    }
    snprintf(found, sizeof(found), "%s", described_field(out, name));
    return found;
}

static const char *tile(void) { return field("row"); }
static const char *tile_value(void) { return field("value"); }
static int sel(void) { return field("sel") ? atoi(field("sel")) : -1; }
static bool on_grid(void) { return ui_top_screen() == &channel_grid_screen; }

static void opened(void)
{
    flash_snapshot();
    fw_writes = 0;
}

static void open_channel(int number)
{
    home_channel(number);
    ui_push(&channel_grid_screen, NULL);
    opened();
}

static void open_vfo(int vfo)
{
    home_vfo(vfo);
    ui_push(&channel_grid_screen, NULL);
    opened();
}

// RIGHT (the next item as they are read, round at the end) until the tile named label is selected
static bool go(const char *label)
{
    int count = field("count") ? atoi(field("count")) : 0;

    for (int i = 0; i <= count; i++) {
        if (tile() && (strcmp(tile(), label) == 0)) {
            return true;
        }
        tap(UI_KEY_RIGHT);
    }
    printf("FAIL no tile \"%s\"\n", label);
    failures++;
    return false;
}

static bool go_text(text_id_t label) { return go(text(label)); }

// UP from the first row of tiles: TX, then RX
static void go_card(bool tx)
{
    for (int i = 0; (i < 20) && (sel() != (tx ? 1 : 0)); i++) {
        tap(UI_KEY_UP);
    }
}

// The tiles' labels in their order, "," between (the grid left on its first tile)
static const char *tiles(void)
{
    static char out[512];
    int count = atoi(field("count"));

    out[0] = '\0';
    for (int i = 0; (i < 64) && (sel() != CARDS); i++) {
        tap(UI_KEY_RIGHT);
    }
    for (int i = CARDS; i < count; i++) {
        snprintf(out + strlen(out), sizeof(out) - strlen(out), "%s%s", (i > CARDS) ? "," : "", tile());
        tap(UI_KEY_RIGHT);
    }
    return out;
}

// The index of the tile named label (-1: none), the selection left where it was
static int index_of(const char *label)
{
    int was = sel();
    int count = atoi(field("count"));
    int found = -1;

    for (int i = 0; i < count; i++) {
        if (strcmp(tile(), label) == 0) {
            found = sel();
        }
        tap(UI_KEY_RIGHT);
    }
    for (int i = 0; (i < 64) && (sel() != was); i++) {
        tap(UI_KEY_RIGHT);
    }
    return found;
}

// A zone of its own (the codeplug's zone 0, channels 1 and 2) before "all channels": the distance sort and the zone
// a new channel joins need one
static void add_zone(void)
{
    uint8_t in_use[32] = {0x01};
    uint8_t zone[176];

    memset(zone, 0, sizeof(zone));
    memset(zone, 0xFF, 16);
    memcpy(zone, "Zone A", 6);
    zone[16] = 1;
    zone[18] = 2;
    fw_put(0x8010, in_use, sizeof(in_use));
    fw_put(0x8030, zone, sizeof(zone));
    codeplug_init();
}

static codeplug_channel_t stored(int number)
{
    codeplug_channel_t c;

    codeplug_get_channel(number, &c);
    return c;
}

static void set_mode(int number, uint8_t mode)
{
    codeplug_channel_t c = stored(number);

    c.mode = mode;
    codeplug_write_channel(number, &c);
}

/* ---- the screen ---- */

// Opened on the first tile: the name, mode and Edit tag over the cards, the hint bar
static void grid_open(void)
{
    open_channel(2);
    check("the grid on top", on_grid());
    check_int("on the first tile", sel(), CARDS);
    check_str("the first tile: power", tile(), text(TEXT_CHANNEL_POWER));
    screen();
    check("the name", screen_has("Repeater DMR"));
    check("its mode", screen_has("DMR"));
    check("the Edit tag", screen_has(text(TEXT_UI_EDIT)));
    check("the cards: RX, TX", screen_has(text(TEXT_UI_RX)) && screen_has(text(TEXT_UI_TX)));
    check("the RX card: MHz", screen_has("MHz"));
    check("the TX card: its offset", screen_has("-9M"));
    check("a tile: its label and value", screen_has(text(TEXT_CHANNEL_POWER)) && screen_has(bars_power_label(2)));
    check_str("the menu key: Edit", soft_left(), text(TEXT_UI_EDIT));
    check_str("the knob: Change", soft_right(), text(TEXT_UI_CHANGE));
    check("the arrows: Move", hint_has(text(TEXT_UI_MOVE)));
    check_int("looking writes nothing", fw_writes, 0);
}

// The arrows: LEFT / RIGHT one after the other, round at the ends; UP / DOWN a column, UP from the first row of tiles
// TX, then RX
static void arrows(void)
{
    open_channel(2);
    int count = atoi(field("count"));
    tap(UI_KEY_RIGHT);
    check_int("RIGHT: the next tile", sel(), CARDS + 1);
    tap(UI_KEY_DOWN);
    check_int("DOWN: the same column a row down", sel(), CARDS + 4);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    check_int("UP from the first row of tiles: TX", sel(), 1);
    check_str("TX: its offset", tile(), "TX-9M");
    tap(UI_KEY_UP);
    check_int("UP again: RX", sel(), 0);
    check_str("RX", tile(), "RX");
    tap(UI_KEY_LEFT);
    check_int("LEFT on RX: round to the last tile", sel(), count - 1);
    tap(UI_KEY_RIGHT);
    check_int("RIGHT on the last: RX", sel(), 0);
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_RIGHT);
    check_int("RIGHT from TX: the first tile", sel(), CARDS);
    rotary(1);
    check_int("the knob does not move", sel(), CARDS);
}

// channel_grid_describe(), what the command line reads (cli_ui.c): sel, count, row, value of a tile or card; false
// with another screen on top
static void describe(void)
{
    char out[256];

    char want[128];

    open_channel(3); // FM repeater: 13 tiles of its own, 6 shared, Direct, 4 actions
    check("on top: described", channel_grid_describe(out, sizeof(out)));
    snprintf(want, sizeof(want), "sel=2\ncount=26\nrow=Power\nvalue=%s\n", text(TEXT_FROM_MASTER));
    check_str("a tile's lines", out, want);
    go_card(false);
    channel_grid_describe(out, sizeof(out));
    check_str("the RX card's", out, "sel=0\ncount=26\nrow=RX\nvalue=145.50000\n");
    tap(UI_KEY_DOWN);
    channel_grid_describe(out, sizeof(out));
    check_str("the TX card's: its offset after TX", out, "sel=1\ncount=26\nrow=TX-0.600M\nvalue=144.90000\n");
    tap(UI_KEY_DOWN);
    press(UI_KEY_GREEN); // the value page
    check("the value page on top: not described", !channel_grid_describe(out, sizeof(out)));
    tap(UI_KEY_RED);
    check("back: described again", channel_grid_describe(out, sizeof(out)));
    ui_push(&channel_details_screen, NULL);
    check("the details on top: not described", !channel_grid_describe(out, sizeof(out)));
}

/* ---- the tiles of each mode ---- */

// The tiles of use in the mode only (docs/manual.en.md: "only those of use in the channel's mode"), then the radio's
// settings and the actions; Direct only on a repeater channel, Dist sort only in a zone, Tone scan only on FM
#define OWN_FM     "Power,Mode,Squelch,BW,Tone,Tone(TX),Step,TOT,VOX,Zone Skip,All Skip,Rx Only,APRS"
#define SHARED     "Dual,Filter,DMR filt,CC Scan,TS Filter,Lockout"
#define CH_ACTIONS "Add zone,To VFO,Write ch,Details"
#define VFO_OWN    "VFO,Tone scan,Scan lo,Scan hi,Tx <-> Rx,Rx -> Tx,Tx -> Rx,New chan,Details"

// The list of tiles ends with end
static bool ends_with(const char *list, const char *end)
{
    size_t n = strlen(list);
    size_t m = strlen(end);

    return (n >= m) && (strcmp(list + n - m, end) == 0);
}

static void tiles_channel(void)
{
    open_channel(1); // FM simplex, all channels
    check_str("FM simplex", tiles(), OWN_FM "," SHARED "," CH_ACTIONS);
    tap(UI_KEY_RED);
    open_channel(2); // DMR repeater (its own tiles in cg_tiles_no_tone)
    const char *t = tiles();
    check("DMR repeater: Direct", ends_with(t, ",APRS," SHARED ",Direct," CH_ACTIONS));
    check("DMR: Timeslot, CC, Contact, TG list", strstr(t, ",Timeslot,CC,Contact,TG Lst,") != NULL);
    check("DMR: no squelch, no bandwidth", !strstr(t, "Squelch") && !strstr(t, "BW"));
    tap(UI_KEY_RED);
    add_zone();
    settings.current_zone = 0;
    open_channel(3); // FM repeater in a zone
    check_str("FM repeater in a zone: Direct, Dist sort", tiles(), OWN_FM "," SHARED ",Direct,Dist sort," CH_ACTIONS);
    tap(UI_KEY_RED);

    set_mode(1, CODEPLUG_MODE_NXDN);
    open_channel(1);
    t = tiles();
    check("NXDN: Rate", strstr(t, ",Rate,") != NULL);
    check("NXDN: no Trunking", strstr(t, "Trunking") == NULL);
    tap(UI_KEY_RED);
    set_mode(1, CODEPLUG_MODE_P25);
    open_channel(1);
    t = tiles();
    check("P25: Trunking", strstr(t, ",Trunking,") != NULL);
    check("P25: no Rate", strstr(t, "Rate") == NULL);
}

static void tiles_vfo(void)
{
    open_vfo(0); // FM
    check_str("VFO A, FM: its power tile too, Tone scan", tiles(), OWN_FM "," SHARED "," VFO_OWN);
    tap(UI_KEY_RED);
    open_vfo(1); // DMR: no tone scan
    check("VFO B, DMR: no Tone scan",
          ends_with(tiles(), ",APRS," SHARED ",VFO,Scan lo,Scan hi,Tx <-> Rx,Rx -> Tx,Tx -> Rx,New chan,Details"));
    tap(UI_KEY_RED);
    home_channel(0); // no channel: nothing to change, no actions
    ui_push(&channel_grid_screen, NULL);
    check("no channel: no action tile", strstr(tiles(), "Details") == NULL);
}

// The tone tiles are of use on FM only (channel_details.c format_css() shows N/A in every other mode); the manual:
// "only those of use in the channel's mode"
static void tiles_no_tone(void)
{
    open_channel(2);
    check_int("a DMR channel: no Tone tile", index_of(text(TEXT_UI_TONE)), -1);
    check_int("a DMR channel: no Tone(TX) tile", index_of("Tone(TX)"), -1);
    tap(UI_KEY_RED);
    open_vfo(1);
    check_int("a DMR VFO: no Tone tile", index_of(text(TEXT_UI_TONE)), -1);
    tap(UI_KEY_RED);
    set_mode(1, CODEPLUG_MODE_AM);
    open_channel(1);
    check_int("an AM channel: no Tone(TX) tile", index_of("Tone(TX)"), -1);
}

// The manual: the tiles a channel and a VFO share are "in the same places" on both
static void same_places(void)
{
    static const char *const shared[] = {"Dual", "Filter", "DMR filt", "CC Scan", "TS Filter", "Lockout"};
    char what[64];

    for (int pair = 0; pair < 2; pair++) { // FM: channel 1 and VFO A; DMR: channel 2 and VFO B
        int places[6];

        open_channel(pair ? 2 : 1);
        for (int i = 0; i < 6; i++) {
            places[i] = index_of(shared[i]);
        }
        tap(UI_KEY_RED);
        open_vfo(pair);
        for (int i = 0; i < 6; i++) {
            snprintf(what, sizeof(what), "%s: %s at the channel's place", pair ? "DMR" : "FM", shared[i]);
            check_int(what, index_of(shared[i]), places[i]);
        }
        tap(UI_KEY_RED);
    }
}

/* ---- the frequency cards ---- */

// The knob on RX: a step of the channel's (2.5 kHz), TX the same offset with it; past the band: not taken
static void rx_knob(void)
{
    open_channel(1); // 146.52 simplex
    go_card(false);
    rotary(2);
    check_str("RX two steps up", tile_value(), "146.52500");
    check("TX with it", home_channel_edit()->tx_freq == 14652500);
    rotary(-3);
    check_str("RX three down", tile_value(), "146.51750");
    tap(UI_KEY_RED);
    check("left: both written", (stored(1).rx_freq == 14651750) && (stored(1).tx_freq == 14651750));

    open_channel(2); // 439.1 / 430.1: the offset kept
    go_card(false);
    rotary(4);
    check("repeater: RX up 10 kHz", home_channel_edit()->rx_freq == 43911000);
    check("repeater: TX up 10 kHz, -9 MHz kept", home_channel_edit()->tx_freq == 43011000);
    tap(UI_KEY_RED);

    open_channel(1);
    home_channel_edit()->rx_freq = 18000000; // 180 MHz, the band's end: a step up is past it
    home_channel_edit()->tx_freq = 18000000;
    go_card(false);
    rotary(1);
    check("past the band: RX not taken", home_channel_edit()->rx_freq == 18000000);
}

// The knob on TX: the next repeater shift (0, 0.6, 1.0 ... 9.4 MHz either way), the card shows it
static void tx_knob(void)
{
    open_channel(1); // simplex
    go_card(true);
    check_str("simplex: TX, no offset", tile(), "TX");
    rotary(1);
    check_str("+0.6 MHz", tile(), "TX+0.600M");
    check_str("TX 147.12", tile_value(), "147.12000");
    rotary(1);
    check_str("+1 MHz", tile(), "TX+1M");
    rotary(-3);
    check_str("-0.6 MHz", tile(), "TX-0.600M");
    screen();
    check("the TX card shows the offset", screen_has("-0.600M"));
    rotary(-20);
    check_str("stops at -9.4 MHz", tile(), "TX-9.400M");
    check("RX not moved", home_channel_edit()->rx_freq == 14652000);
    tap(UI_KEY_RED);
    check_int("left: the shift written", (long)stored(1).tx_freq, 13712000);

    open_channel(2); // -9 MHz: the next shift from there
    go_card(true);
    rotary(1);
    check_str("from -9 MHz, up: -7.6 MHz", tile(), "TX-7.600M");
}

// Digits or the menu key type a frequency on a card: LEFT a digit back, the menu key or the 8th digit sets it, the
// back key cancels; RX typed keeps the offset
static void card_typing(void)
{
    open_channel(2); // 439.1 / 430.1
    go_card(false);
    tap(UI_KEY_0);
    check("0 first: no typing (no frequency under 100 MHz)", channel_details_frequency_entry(false) == NULL);
    type("4392");
    check("typing", channel_details_frequency_entry(false) != NULL);
    screen();
    check_str("typing: the menu key OK", soft_left(), text(TEXT_UI_OK));
    check_str("typing: the back key Cancel", soft_right(), text(TEXT_UI_CANCEL));
    rotary(3);
    tap(UI_KEY_DOWN);
    check("typing: the knob and the arrows do nothing", (sel() == 0) && (home_channel_edit()->rx_freq == 43910000));
    tap(UI_KEY_LEFT);
    type("2");
    press(UI_KEY_GREEN); // 439.2, zeros after
    release(UI_KEY_GREEN);
    check("set: RX 439.2", home_channel_edit()->rx_freq == 43920000);
    check("set: TX the same offset", home_channel_edit()->tx_freq == 43020000);
    check("set: typing ended, still on the grid", on_grid() && (channel_details_frequency_entry(false) == NULL));

    tap(UI_KEY_DOWN); // TX
    type("43050000"); // the 8th digit sets it
    check("TX typed: 430.5", home_channel_edit()->tx_freq == 43050000);
    check("TX typed: RX stays", home_channel_edit()->rx_freq == 43920000);
    check_str("the offset shown", tile(), "TX-8.700M");

    type("44");
    tap(UI_KEY_RED); // cancels the typing, not the grid
    check("back while typing: still on the grid", on_grid());
    check("back while typing: nothing set", home_channel_edit()->tx_freq == 43050000);
    check("back while typing: typing ended", channel_details_frequency_entry(true) == NULL);

    press(UI_KEY_GREEN); // the menu key starts it too
    release(UI_KEY_GREEN);
    check("the menu key: typing", channel_details_frequency_entry(true) != NULL);
    press(UI_KEY_GREEN); // nothing typed: ends it
    release(UI_KEY_GREEN);
    check("the menu key again, nothing typed: ended", channel_details_frequency_entry(true) == NULL);
    check("nothing typed: still on the grid", on_grid());

    type("9"); // 900 MHz: not in a band
    tap(UI_KEY_GREEN);
    check("out of band: the error beep", beep == SOUND_ERROR);
    tap(UI_KEY_RED);
    check("out of band: TX kept", home_channel_edit()->tx_freq == 43050000);
    tap(UI_KEY_RED);
    check("left: home", ui_unit_depth() == 1);
    check("left: both written", (stored(2).rx_freq == 43920000) && (stored(2).tx_freq == 43050000));
}

/* ---- tiles: at once, written when left ---- */

// The knob on a tile: in use at once; the channel written once, when the grid is left (its octets only), the radio's
// settings saved then too; held back (home) the same
static void saved_on_leave(void)
{
    open_channel(2);
    rotary(1); // power 3 -> 4
    check_str("power up: shown", tile_value(), bars_power_label(3));
    check_int("in use at once", home_channel_edit()->libre_dmr_power, 4);
    go_text(TEXT_FILTER);
    rotary(1);
    check_int("filter at once", settings.analog_filter_level, 1);
    check_int("nothing written while on the grid", fw_writes, 0);
    int saves = fake_settings_saves;
    tap(UI_KEY_RED);
    check("left: home", ui_unit_depth() == 1);
    check("left: only channel 2's power written",
          flash_changed_only(CHANNEL_RECORD(2) + OFF(libre_dmr_power), 1, NULL));
    check_int("left: power 4 stored", stored(2).libre_dmr_power, 4);
    check("left: the settings saved", (fake_settings_saves == saves + 1) && !fake_settings_dirty);

    open_channel(2);
    go_text(TEXT_TOT);
    rotary(-1);
    hold(UI_KEY_RED);
    check("held back: home", ui_unit_depth() == 1);
    check_int("held back: written", stored(2).tot, 3);

    open_channel(2);
    rotary(1);
    rotary(-1);
    tap(UI_KEY_RED);
    check_int("changed back: nothing written", fw_writes, 0);
}

// Switched off on the grid: written as leaving it does
static void power_off(void)
{
    open_channel(2);
    go_text(TEXT_COLOUR_CODE);
    rotary(2);
    fw_power_off();
    check_int("power off: the colour code written", stored(2).tx_colour, 3);
    tap(UI_KEY_RED);
    int writes = fw_writes;
    fw_power_off();
    check_int("power off after leaving: nothing more", fw_writes, writes);
}

// The radio's settings on their tiles (were the quick menu's rows): each in use at once, on and off again
static void shared_tiles(void)
{
    add_zone();
    settings.current_zone = 0; // Zone A
    open_channel(2);
    go("Dual");
    rotary(1);
    check_str("dual watch on", tile_value(), text(TEXT_ON));
    check("dual watch at once", fake_dual_watch && (fake_dual_watch_sets == 1));
    go_text(TEXT_FILTER);
    rotary(1);
    check_str("filter: tone", tile_value(), text(TEXT_UI_TONE));
    go_text(TEXT_DMR_FILTER);
    rotary(2);
    check_str("DMR filter Ct", tile_value(), "Ct");
    go_text(TEXT_DMR_CC_SCAN);
    rotary(-1);
    check_str("CC scan off", tile_value(), text(TEXT_OFF));
    go_text(TEXT_DMR_TS_FILTER);
    rotary(1);
    check_str("TS filter on", tile_value(), text(TEXT_ON));
    go_text(TEXT_TALKAROUND);
    rotary(1);
    check_str("talkaround on", tile_value(), text(TEXT_ON));
    check("talkaround in use at once", channel_actions_talkaround());
    go_text(TEXT_DISTANCE_SORT);
    rotary(1);
    check_str("distance sort on", tile_value(), text(TEXT_ON));
    tap(UI_KEY_RED);
    check_int("kept: filter", settings.analog_filter_level, 1);
    check_int("kept: DMR filter", settings.dmr_destination_filter, 2);
    check_int("kept: CC filter on, TS filter on", settings.dmr_cc_ts_filter, 0x03);
    check("kept: distance sort", (settings.bitfield_options & BIT_DISTANCE_SORT) != 0);
    check("kept: saved", !fake_settings_dirty);

    open_channel(2); // and off again
    go("Dual");
    rotary(-1);
    go_text(TEXT_FILTER);
    rotary(-1);
    go_text(TEXT_TALKAROUND);
    rotary(-1);
    go_text(TEXT_DISTANCE_SORT);
    rotary(-1);
    tap(UI_KEY_RED);
    check("off: the dual watch", !fake_dual_watch);
    check("off: talkaround", !channel_actions_talkaround());
    check("off: distance sort", (settings.bitfield_options & BIT_DISTANCE_SORT) == 0);
    check_int("off: filter none", settings.analog_filter_level, 0);
}

static void dmr_filter_limits(void)
{
    open_channel(2);
    go_text(TEXT_DMR_FILTER);
    rotary(6);
    check_str("DMR filter stops at TGL", tile_value(), "TGL");
    rotary(-1);
    check_str("the knob: back to Ct", tile_value(), "Ct");
    rotary(-5);
    check_str("DMR filter stops at none", tile_value(), text(TEXT_NONE));
    settings.dmr_destination_filter = 9; // out of range in the settings: none
    check_str("out of range: none", tile_value(), text(TEXT_NONE));
    rotary(-1);
    check_int("out of range, down: stays", settings.dmr_destination_filter, 9);
    rotary(1);
    check_int("out of range, up: TG", settings.dmr_destination_filter, 1);
}

// Direct (talkaround) only on a repeater channel; Dist sort only in a zone
static void simplex(void)
{
    open_channel(1); // simplex, all channels
    check_int("simplex: no Direct tile", index_of(text(TEXT_TALKAROUND)), -1);
    check_int("all channels: no Dist sort tile", index_of(text(TEXT_DISTANCE_SORT)), -1);
    check("simplex: talkaround off", !channel_actions_talkaround());
}

// Talkaround is for the channel it was turned on for (audit C-28): the channel screen asks channel_actions_talkaround()
// for each channel it puts on the radio. The main firmware turns it off with a channel change and a scan (OpenDM32
// uiChannelMode.c), so another repeater channel is not worked direct on its output
static void talkaround_channel(void)
{
    open_channel(2);
    go_text(TEXT_TALKAROUND);
    rotary(1);
    tap(UI_KEY_RED);
    check("channel 2: talkaround on", channel_actions_talkaround());
    home_channel(3); // another repeater channel
    check("another channel: talkaround off", !channel_actions_talkaround());
    open_channel(3);
    go_text(TEXT_TALKAROUND);
    check_str("another channel's grid: talkaround off", tile_value(), text(TEXT_OFF));
    tap(UI_KEY_RED);
    home_channel(2);
    check("back on channel 2: still off", !channel_actions_talkaround());
}

static void lockout_states(void)
{
    open_channel(2);
    go_text(TEXT_SCAN_LOCKOUT);
    rotary(1);
    check_str("lockout temp", tile_value(), text(TEXT_LOCKOUT_TEMP));
    check("lockout at once", fake_lockout == LOCKOUT_TEMP);
    rotary(1);
    check_str("lockout permanent", tile_value(), text(TEXT_LOCKOUT_SAVED));
    rotary(1);
    check("lockout stops at permanent", fake_lockout == LOCKOUT_PERMANENT);
    rotary(-1);
    check("lockout: the key beep", beep == SOUND_KEY);
    fake_lockout_fails = true;
    rotary(-1);
    check("lockout refused: the error beep", beep == SOUND_ERROR);
    check("lockout refused: kept", fake_lockout == LOCKOUT_TEMP);
    fake_lockout_fails = false;
    rotary(-2);
    check("lockout stops at off", fake_lockout == LOCKOUT_OFF);
}

// The TX knob steps from TX's offset as it is now, a typed frequency's too (PR #553)
static void tx_knob_typed(void)
{
    open_channel(1); // simplex
    go_card(true);
    type("14752000");
    check_str("typed: +1 MHz", tile(), "TX+1M");
    rotary(1);
    check_str("typed +1 MHz, up: +1.5 MHz", tile(), "TX+1.500M");
}

// An offset that is no repeater shift steps from simplex, as a screen just opened does (PR #553's choice)
static void tx_knob_off_table(void)
{
    open_channel(1);
    go_card(true);
    type("14752000");
    tap(UI_KEY_RED);

    open_channel(1); // opened at +1 MHz
    go_card(true);
    type("14732000");
    check_str("typed: +0.8 MHz", tile(), "TX+0.800M");
    rotary(1);
    check_str("off the table, up: +0.6 MHz", tile(), "TX+0.600M");
}

// The Lockout tile writes the channel's skip flag itself: leaving after another change keeps it (PR #554)
static void lockout_kept(void)
{
    codeplug_channel_t c;

    fake_lockout_stores = true;
    open_channel(2);
    go_text(TEXT_SCAN_LOCKOUT);
    rotary(2);
    check("added: stored at once", (stored(2).flag4 & FAKE_ALL_SKIP) != 0);
    go_text(TEXT_TOT);
    rotary(-1);
    tap(UI_KEY_RED);
    check("added: kept after another change", (stored(2).flag4 & FAKE_ALL_SKIP) != 0);

    c = stored(2);
    c.flag4 |= FAKE_ALL_SKIP;
    check("seed", codeplug_write_channel(2, &c));
    fake_lockout = LOCKOUT_PERMANENT;
    open_channel(2);
    go_text(TEXT_SCAN_LOCKOUT);
    rotary(-2);
    check("removed: stored at once", (stored(2).flag4 & FAKE_ALL_SKIP) == 0);
    go_text(TEXT_TOT);
    rotary(-1);
    tap(UI_KEY_RED);
    check("removed: still off after another change", (stored(2).flag4 & FAKE_ALL_SKIP) == 0);
}

// VFO A / B changed on the grid: the next change is the new VFO's (PR #555)
static void vfo_switch(void)
{
    codeplug_channel_t a, b;

    for (int i = 0; i < 2; i++) {
        fake_vfos[i].mode = CODEPLUG_MODE_FM;
        fake_vfos[i].sql = i ? 15 : 8;
        check("seed", codeplug_write_vfo(i, &fake_vfos[i]));
    }
    open_vfo(0);
    go("VFO");
    rotary(1);
    check_int("VFO B selected", settings.current_vfo_number, 1);
    go_text(TEXT_SQUELCH);
    rotary(1);
    tap(UI_KEY_RED);
    check("read", codeplug_read_vfo(0, &a) && codeplug_read_vfo(1, &b));
    check_int("VFO A's squelch kept", a.sql, 8);
    check_int("VFO B's squelch changed", b.sql, 16);
}

/* ---- the value page ---- */

// The menu key on a tile: its value page (OK keeps, the back key puts back the value it had, held: home, kept)
static void value_page(void)
{
    char place[16];

    open_channel(2);
    snprintf(place, sizeof(place), "1/%d", atoi(field("count")) - CARDS);
    press(UI_KEY_GREEN);
    check("the menu key: the value page", ui_top_screen() == &channel_value_screen);
    screen();
    check_str("its title: the tile", screen_title(), text(TEXT_CHANNEL_POWER));
    check("its place: 1 of the tiles", screen_has(place));
    check("whose: the channel", screen_has("Repeater DMR"));
    check_str("OK", soft_left(), text(TEXT_UI_OK));
    check_str("Undo", soft_right(), text(TEXT_UI_UNDO));
    rotary(2);
    tap(UI_KEY_RIGHT);
    check_int("the knob and RIGHT: at once", home_channel_edit()->libre_dmr_power, 6);
    screen();
    check("the value shown", screen_has(bars_power_label(5)));
    press(UI_KEY_GREEN); // OK
    release(UI_KEY_GREEN);
    check("OK: back on the grid", on_grid());
    check_int("OK: the power kept", home_channel_edit()->libre_dmr_power, 6);
    check_int("OK: written", stored(2).libre_dmr_power, 6);
    check_int("OK: the grid on its tile", sel(), CARDS);

    flash_snapshot();
    press(UI_KEY_GREEN);
    rotary(-4);
    tap(UI_KEY_LEFT);
    check_int("changed again", home_channel_edit()->libre_dmr_power, 1);
    tap(UI_KEY_RED); // Undo
    check("Undo: back on the grid", on_grid());
    check_int("Undo: the power as it was", home_channel_edit()->libre_dmr_power, 6);
    check("Undo: nothing written", flash_changed_only(0, 0, NULL));

    press(UI_KEY_GREEN);
    rotary(1);
    hold(UI_KEY_RED); // held: home, kept
    check("held back: home", ui_unit_depth() == 1);
    check_int("held back: kept and written", stored(2).libre_dmr_power, 7);
}

// Undo on the radio's settings' tiles: the settings, the dual watch and talkaround as they were; the dual watch on
// before stays on; a VFO's tile
static void value_undo(void)
{
    open_channel(2);
    go_text(TEXT_FILTER);
    press(UI_KEY_GREEN);
    rotary(1);
    check_int("filter: tone at once", settings.analog_filter_level, 1);
    tap(UI_KEY_RED);
    check_int("Undo: filter none again", settings.analog_filter_level, 0);

    go("Dual");
    press(UI_KEY_GREEN);
    rotary(1);
    check("dual watch on at once", fake_dual_watch);
    tap(UI_KEY_RED);
    check("Undo: dual watch off again", !fake_dual_watch && !(settings.bitfield_options & BIT_DUAL_WATCH));

    go_text(TEXT_TALKAROUND);
    press(UI_KEY_GREEN);
    rotary(1);
    check("talkaround on at once", channel_actions_talkaround());
    tap(UI_KEY_RED);
    check("Undo: talkaround off again", !channel_actions_talkaround());

    go("Dual"); // on, then another tile's page undone: it stays on
    rotary(1);
    go_text(TEXT_DMR_CC_SCAN);
    press(UI_KEY_GREEN);
    rotary(-1);
    tap(UI_KEY_RED);
    check("another tile undone: the dual watch still on", fake_dual_watch);
    check("another tile undone: CC scan on again", !(settings.dmr_cc_ts_filter & 0x01));
    tap(UI_KEY_RED);

    open_vfo(0);
    go_text(TEXT_SQUELCH);
    press(UI_KEY_GREEN);
    rotary(3);
    tap(UI_KEY_RED);
    check_int("a VFO's tile undone: its squelch as it was", fake_vfos[0].sql, 10);
}

// The lockout is written as it changes (lockouts.c); Undo on its page puts it back as the others' values
static void value_lockout_undo(void)
{
    open_channel(2);
    go_text(TEXT_SCAN_LOCKOUT);
    press(UI_KEY_GREEN);
    rotary(1);
    check("lockout temp at once", fake_lockout == LOCKOUT_TEMP);
    tap(UI_KEY_RED);
    check("Undo: the lockout off again", fake_lockout == LOCKOUT_OFF);
}

// Back on the grid from a value page or the details: the same tile; a grid opened again: the first
static void place_kept(void)
{
    open_channel(2);
    go_text(TEXT_TOT);
    int at = sel();
    press(UI_KEY_GREEN);
    press(UI_KEY_GREEN);
    check_int("from the value page: the same tile", sel(), at);
    go(text(TEXT_TILE_DETAILS));
    at = sel();
    press(UI_KEY_GREEN);
    tap(UI_KEY_RED);
    check("from the details: the grid", on_grid());
    check_int("from the details: the same tile", sel(), at);
    tap(UI_KEY_RED);
    open_channel(2);
    check_int("opened again: the first tile", sel(), CARDS);
}

/* ---- the actions (a chevron: the menu key does them) ---- */

static void details_tile(void)
{
    open_channel(2);
    go(text(TEXT_TILE_DETAILS));
    press(UI_KEY_GREEN);
    check("the channel details over the grid", ui_top_screen() == &channel_details_screen);
    check_int("the grid under it", ui_unit_depth(), 3);
}

static void channel_to_vfo(void)
{
    open_channel(2);
    fake_vfos[0].name[0] = 'V';
    go_text(TEXT_CHANNELTOVFO);
    press(UI_KEY_GREEN);
    check("channel to VFO: the frequencies", (fake_vfos[0].rx_freq == 43910000) && (fake_vfos[0].tx_freq == 43010000));
    check("channel to VFO: the mode and power",
          (fake_vfos[0].mode == CODEPLUG_MODE_DMR) && (fake_vfos[0].libre_dmr_power == 3));
    check("channel to VFO: the name kept", fake_vfos[0].name[0] == 'V');
    check_int("channel to VFO: the VFO saved", fake_vfo_saves, 1);
    check_int("channel to VFO: the VFO screen shown", fake_vfo_shown, 1);
    check("channel to VFO: the grid closed", !on_grid() && (ui_unit_depth() == 1));
    check("channel to VFO: only the VFO written", flash_changed_only(VFO_RECORD(0), 56, NULL));

    open_channel(2); // a change on the grid first: written when the grid closes, then copied
    rotary(1);
    go_text(TEXT_CHANNELTOVFO);
    press(UI_KEY_GREEN);
    check_int("changed first: the channel written", stored(2).libre_dmr_power, 4);
    check_int("changed first: the VFO has it", fake_vfos[0].libre_dmr_power, 4);
}

static void vfo_to_channel(void)
{
    codeplug_channel_t was = stored(2);

    open_channel(2);
    go_text(TEXT_VFOTOCHANNEL);
    press(UI_KEY_GREEN);
    screen();
    check("asks first: overwrite?", screen_has(text(TEXT_OVERWRITE_QM)) && screen_has(text(TEXT_PLEASE_CONFIRM)));
    check_str("asks: its title", screen_title(), text(TEXT_VFOTOCHANNEL));
    check_str("asks: Yes", soft_left(), text(TEXT_YES));
    check_str("asks: No", soft_right(), text(TEXT_NO));
    tap(UI_KEY_RIGHT); // other keys: nothing
    rotary(1);
    press(UI_KEY_RED);
    release(UI_KEY_RED); // No
    check("no: still on the grid", on_grid());
    check_str("no: on the tile", tile(), text(TEXT_VFOTOCHANNEL));
    check_int("no: nothing written", fw_writes, 0);
    press(UI_KEY_GREEN);
    press(UI_KEY_GREEN); // yes
    check("yes: the grid closed", !on_grid());
    check("yes: only channel 2's octets after the name", flash_changed_only(CHANNEL_RECORD(2) + 16, 40, NULL));
    codeplug_channel_t c = stored(2);
    check("yes: the VFO's frequencies", (c.rx_freq == 14500000) && (c.tx_freq == 14500000));
    check("yes: FM", c.mode == CODEPLUG_MODE_FM);
    check("yes: the channel's name kept", memcmp(c.name, was.name, 16) == 0);
}

static void vfo_to_new_channel(void)
{
    settings.tx_power_level = 4;
    open_vfo(1);
    go_text(TEXT_VFOTONEWCHANNEL);
    press(UI_KEY_GREEN);
    screen();
    check("asks first: new channel", screen_has(text(TEXT_NEW_CHANNEL)));
    press(UI_KEY_GREEN);
    check("the grid closed", !on_grid());
    check("channel 4 made", codeplug_channel_in_use(4));
    codeplug_channel_t c = stored(4);
    check("named New channel 4", (memcmp(c.name, "New channel 4", 13) == 0) && ((uint8_t)c.name[13] == 0xFF));
    check("the VFO's frequency and mode", (c.rx_freq == 43300000) && (c.mode == CODEPLUG_MODE_DMR));
    check_int("the default power", c.libre_dmr_power, 5);
    check_int("all channels: no zone changed", fake_zone_changed, 0);
    check_int("back to the channel screen", fake_vfo_left, 1);

    add_zone(); // a zone in use: the new channel appended to it
    settings.current_zone = 0;
    open_vfo(0);
    go_text(TEXT_VFOTONEWCHANNEL);
    press(UI_KEY_GREEN);
    press(UI_KEY_GREEN);
    codeplug_zone_t zone;
    codeplug_get_zone(0, &zone);
    check("channel 5 made", codeplug_channel_in_use(5));
    check("appended to the zone", (zone.channel_count == 3) && (zone.channels[2] == 5));
    check_int("the channel screen told", fake_zone_changed, 1);
}

// Tx <-> Rx, Rx -> Tx, Tx -> Rx: done on the VFO the grid edits, seen on its cards at once, the VFO saved
static void vfo_frequencies(void)
{
    fake_vfos[0].tx_freq = 14560000;
    open_vfo(0);
    go("Tx <-> Rx");
    press(UI_KEY_GREEN);
    check("swap", (fake_vfos[0].rx_freq == 14560000) && (fake_vfos[0].tx_freq == 14500000));
    check("swap: still on the grid", on_grid());
    check("swap: saved, the VFO only", (fake_vfo_saves == 1) && flash_changed_only(VFO_RECORD(0), 56, NULL));
    go_card(false);
    check_str("swap: the RX card", tile_value(), "145.60000");
    go("Rx -> Tx");
    press(UI_KEY_GREEN);
    check("rx to tx", fake_vfos[0].tx_freq == 14560000);
    fake_vfos[0].tx_freq = 14400000;
    go("Tx -> Rx");
    press(UI_KEY_GREEN);
    check("tx to rx", fake_vfos[0].rx_freq == 14400000);
    check_int("each saved", fake_vfo_saves, 3);

    go("VFO");
    check_str("VFO A", tile_value(), "A");
    rotary(1);
    check_int("the knob: VFO B", settings.current_vfo_number, 1);
    check_str("VFO B", tile_value(), "B");
}

// Scan lo / hi: the menu key, the RX frequency; the knob down: none again; crossed limits swap
static void scan_limits(void)
{
    open_vfo(0); // 145.000 MHz
    go_text(TEXT_SCAN_LOW);
    press(UI_KEY_GREEN);
    check("the menu key: no value page, still the grid", on_grid());
    check_int("scan low = RX", (long)settings.vfo_scan_low[0], 14500000);
    check_str("shown", tile_value(), "145.000");
    rotary(-1);
    check_str("the knob down: none", tile_value(), text(TEXT_NONE));
    rotary(1);
    check_int("the knob up: the RX frequency", (long)settings.vfo_scan_low[0], 14500000);
    tap(UI_KEY_RED);
    check("left: saved", !fake_settings_dirty);

    fake_vfos[0].rx_freq = 14400000; // a high limit under the low one: they swap
    open_vfo(0);
    go_text(TEXT_SCAN_HIGH);
    press(UI_KEY_GREEN);
    check("crossed: swapped", (settings.vfo_scan_low[0] == 14400000) && (settings.vfo_scan_high[0] == 14500000));
    check_str("the high limit shown", tile_value(), "145.000");
    check_int("VFO B's limits untouched", (long)(settings.vfo_scan_low[1] | settings.vfo_scan_high[1]), 0);
    rotary(-1);
    check_int("the knob down: the high limit cleared", (long)settings.vfo_scan_high[0], 0);
}

static void tone_scan(void)
{
    open_vfo(0); // FM
    go_text(TEXT_TONE_SCAN);
    check_str("tone scan: all", tile_value(), text(TEXT_ALL));
    rotary(1);
    check_str("tone scan CTCSS", tile_value(), "CTCSS");
    rotary(3);
    check_str("tone scan stops at iDCS", tile_value(), "iDCS");
    rotary(-1);
    check_str("tone scan DCS", tile_value(), "DCS");
    press(UI_KEY_GREEN);
    check("tone scan: the grid closed", !on_grid());
    check_int("tone scan started for DCS", fake_tone_scan, 2);

    open_vfo(0);
    go_text(TEXT_TONE_SCAN);
    check_str("tone scan type kept between grids", tile_value(), "DCS");
}

static void add_to_zone(void)
{
    open_channel(2);
    go(text(TEXT_TILE_ADD_TO_ZONE));
    check_str("add to zone: no value", tile_value(), "");
    press(UI_KEY_GREEN);
    check("add to zone: the grid closed", !on_grid());
    check_int("add to zone: the zone list for channel 2", fake_zone_list_channel, 2);
}

const scenario_t channel_grid_scenarios[] = {
    {"cg_open", grid_open},
    {"cg_arrows", arrows},
    {"cg_describe", describe},
    {"cg_tiles_channel", tiles_channel},
    {"cg_tiles_vfo", tiles_vfo},
    {"cg_tiles_no_tone", tiles_no_tone},
    {"cg_same_places", same_places},
    {"cg_rx_knob", rx_knob},
    {"cg_tx_knob", tx_knob},
    {"cg_card_typing", card_typing},
    {"cg_saved", saved_on_leave},
    {"cg_power_off", power_off},
    {"cg_shared_tiles", shared_tiles},
    {"cg_dmr_filter", dmr_filter_limits},
    {"cg_simplex", simplex},
    {"cg_talkaround_channel", talkaround_channel},
    {"cg_lockout", lockout_states},
    {"cg_value_page", value_page},
    {"cg_value_undo", value_undo},
    {"cg_value_lockout_undo", value_lockout_undo},
    {"cg_place", place_kept},
    {"cg_details", details_tile},
    {"cg_channel_to_vfo", channel_to_vfo},
    {"cg_vfo_to_channel", vfo_to_channel},
    {"cg_vfo_to_new", vfo_to_new_channel},
    {"cg_vfo_frequencies", vfo_frequencies},
    {"cg_scan_limits", scan_limits},
    {"cg_tone_scan", tone_scan},
    {"cg_add_to_zone", add_to_zone},
    {"cg_tx_knob_typed", tx_knob_typed},
    {"cg_tx_knob_off_table", tx_knob_off_table},
    {"cg_lockout_kept", lockout_kept},
    {"cg_vfo_switch", vfo_switch},
    {NULL, NULL},
};
