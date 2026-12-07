// The channel and VFO quick menus (src/app/quick_menu.c; docs/manual.en.md "Channel quick menu", "VFO quick menu"):
// LEFT / RIGHT change a row's value at once; the menu key is OK (keeps the changes or does the row's action), the
// back key is Cancel (puts back the values of when the menu was opened). quick_menu_describe() is the screen's own
// test interface (the selected row and its value), the drawn texts are checked too.
#include <stdlib.h>

#include "harness.h"
#include "channel_details.h"
#include "quick_menu.h"
#include "settings.h"

enum { C_DUAL_WATCH, C_DETAILS, C_TO_VFO, C_FROM_VFO, C_FILTER, C_DMR_FILTER, C_CC_SCAN, C_TS_FILTER, C_TALKAROUND,
       C_DIST_SORT, C_LOCKOUT, C_ADD_TO_ZONE, C_ROWS };
enum { V_DUAL_WATCH, V_DETAILS, V_VFO_AB, V_SWAP, V_RX_TO_TX, V_TX_TO_RX, V_FILTER, V_DMR_FILTER, V_CC_SCAN,
       V_TS_FILTER, V_TO_NEW, V_TONE_SCAN, V_SCAN_LOW, V_SCAN_HIGH, V_LOCKOUT, V_ROWS };

#define BIT_DISTANCE_SORT (1UL << 20) // settings.bitfield_options (quick_menu.c)

static int at;

static const char *field(const char *name)
{
    static char out[256];
    static char found[64];
    size_t length = strlen(name);

    if (!quick_menu_describe(out, sizeof(out))) {
        return NULL;
    }
    for (char *line = out; *line;) {
        char *end = strchr(line, '\n');

        if ((strncmp(line, name, length) == 0) && (line[length] == '=')) {
            int n = (int)((end ? end : line + strlen(line)) - (line + length + 1));

            snprintf(found, sizeof(found), "%.*s", n, line + length + 1);
            return found;
        }
        line = end ? end + 1 : line + strlen(line);
    }
    return NULL;
}

static const char *row_value(void) { return field("value"); }
static const char *row_name(void) { return field("row"); }

static void opened(void)
{
    const char *sel = field("sel");

    at = sel ? atoi(sel) : 0;
    flash_snapshot();
    fw_writes = 0;
}

static void open_channel_menu(int number)
{
    home_channel(number);
    quick_menu_open_channel();
    opened();
}

static void open_vfo_menu(int vfo)
{
    home_vfo(vfo);
    quick_menu_open_vfo();
    opened();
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

static bool in_menu(void)
{
    return field("sel") != NULL;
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

/* ---- the rows ---- */

static void channel_rows(void)
{
    open_channel_menu(2);
    check_str("title", field("title"), "Channel quick menu");
    check_str("12 rows", field("count"), "12");
    check_str("dual watch first", row_name(), text(TEXT_DUAL_WATCH));
    check_str("dual watch off", row_value(), text(TEXT_OFF));
    screen();
    check_str("drawn title", screen_title(), text(TEXT_QUICK_MENU));
    check("position 1/12", screen_has("1/12"));
    check_str("OK", soft_left(), text(TEXT_UI_OK));
    check_str("Cancel", soft_right(), text(TEXT_UI_CANCEL));
    check_str("drawn: the filter", screen_value(text(TEXT_FILTER)), text(TEXT_NONE));
    check("drawn: the details row", screen_has(text(TEXT_CHANNEL_DETAILS)));
    go(C_TO_VFO);
    check_str("channel to VFO", row_name(), text(TEXT_CHANNELTOVFO));
    go(C_FROM_VFO);
    check_str("VFO to channel", row_name(), text(TEXT_VFOTOCHANNEL));
    go(C_FILTER);
    check_str("filter none", row_value(), text(TEXT_NONE));
    go(C_DMR_FILTER);
    check_str("DMR filter none", row_value(), text(TEXT_NONE));
    go(C_CC_SCAN);
    check_str("CC scan on (no CC filter)", row_value(), text(TEXT_ON));
    go(C_TS_FILTER);
    check_str("TS filter off", row_value(), text(TEXT_OFF));
    go(C_TALKAROUND);
    check_str("talkaround off on a repeater channel", row_value(), text(TEXT_OFF));
    go(C_DIST_SORT);
    check_str("distance sort: not in all channels", row_value(), text(TEXT_N_A));
    go(C_LOCKOUT);
    check_str("lockout off", row_value(), text(TEXT_OFF));
    go(C_ADD_TO_ZONE);
    check_str("add to zone", row_name(), text(TEXT_ADD_TO_ZONE));
    check_str("add to zone: no value", row_value(), "");
    screen();
    check("position 12/12", screen_has("12/12"));
    tap(UI_KEY_DOWN);
    check_str("DOWN on the last: the first", field("sel"), "0");
    tap(UI_KEY_UP);
    check_str("UP on the first: the last", field("sel"), "11");
    check_int("looking writes nothing", fw_writes, 0);
}

static void vfo_rows(void)
{
    open_vfo_menu(0);
    check_str("VFO title", field("title"), "VFO quick menu");
    check_str("15 rows", field("count"), "15");
    go(V_VFO_AB);
    check_str("VFO A", row_name(), "VFO A");
    go(V_SWAP);
    check_str("swap", row_name(), "Tx <--> Rx");
    go(V_RX_TO_TX);
    check_str("rx to tx", row_name(), "Rx --> Tx");
    go(V_TX_TO_RX);
    check_str("tx to rx", row_name(), "Tx --> Rx");
    go(V_TO_NEW);
    check_str("VFO to new channel", row_name(), text(TEXT_VFOTONEWCHANNEL));
    go(V_TONE_SCAN);
    check_str("tone scan: all", row_value(), text(TEXT_ALL));
    go(V_SCAN_LOW);
    check_str("scan low none", row_value(), text(TEXT_NONE));
    go(V_SCAN_HIGH);
    check_str("scan high none", row_value(), text(TEXT_NONE));
    go(V_LOCKOUT);
    screen();
    check("position 15/15", screen_has("15/15"));
    check_str("drawn: the lockout", screen_value(text(TEXT_SCAN_LOCKOUT)), text(TEXT_OFF));
}

/* ---- OK keeps, Cancel puts back ---- */

static void change_everything(void)
{
    go(C_DUAL_WATCH);
    tap(UI_KEY_RIGHT);
    check_str("dual watch wanted on", row_value(), text(TEXT_ON));
    check("dual watch only on OK", !fake_dual_watch);
    go(C_FILTER);
    tap(UI_KEY_RIGHT);
    check_str("filter CTCSS|DCS", row_value(), "CTCSS|DCS");
    go(C_DMR_FILTER);
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_RIGHT);
    check_str("DMR filter Ct", row_value(), "Ct");
    go(C_CC_SCAN);
    tap(UI_KEY_LEFT);
    check_str("CC scan off", row_value(), text(TEXT_OFF));
    go(C_TS_FILTER);
    tap(UI_KEY_RIGHT);
    check_str("TS filter on", row_value(), text(TEXT_ON));
    go(C_TALKAROUND);
    tap(UI_KEY_RIGHT);
    check_str("talkaround on", row_value(), text(TEXT_ON));
    check("talkaround in use at once", quick_menu_talkaround());
    go(C_DIST_SORT);
    tap(UI_KEY_RIGHT);
    check_str("distance sort on", row_value(), text(TEXT_ON));
    go(C_LOCKOUT);
    tap(UI_KEY_RIGHT);
    check_str("lockout temp", row_value(), text(TEXT_LOCKOUT_TEMP));
    check("lockout at once", fake_lockout == LOCKOUT_TEMP);
}

static void cancel_restores(void)
{
    add_zone();
    settings.current_zone = 0; // Zone A
    open_channel_menu(2);
    settings_t was = settings;
    change_everything();
    tap(UI_KEY_RED); // Cancel
    check("cancel: the menu closed", !in_menu() && (ui_unit_depth() == 1));
    check_int("cancel: filter back", settings.analog_filter_level, was.analog_filter_level);
    check_int("cancel: DMR filter back", settings.dmr_destination_filter, was.dmr_destination_filter);
    check_int("cancel: CC / TS filters back", settings.dmr_cc_ts_filter, was.dmr_cc_ts_filter);
    check_int("cancel: distance sort back", (long)(settings.bitfield_options & BIT_DISTANCE_SORT), 0);
    check("cancel: talkaround back", !quick_menu_talkaround());
    check("cancel: lockout written back", fake_lockout == LOCKOUT_OFF);
    check("cancel: the dual watch not switched", !fake_dual_watch && (fake_dual_watch_sets == 0));
    check("cancel: the settings as when opened", memcmp(&settings, &was, sizeof(settings)) == 0);
    check_int("cancel: the codeplug not written", fw_writes, 0);

    open_channel_menu(2); // held: home, put back too
    change_everything();
    hold(UI_KEY_RED);
    check("held back: home", ui_unit_depth() == 1);
    check("held back: the settings as when opened", memcmp(&settings, &was, sizeof(settings)) == 0);
    check("held back: lockout back", fake_lockout == LOCKOUT_OFF);
}

static void ok_keeps(void)
{
    add_zone();
    settings.current_zone = 0;
    open_channel_menu(2);
    change_everything();
    int saves = fake_settings_saves;
    press(UI_KEY_GREEN);
    release(UI_KEY_GREEN);
    check("OK: the menu closed", !in_menu());
    check("OK: the dual watch on", fake_dual_watch && (fake_dual_watch_sets == 1));
    check_int("OK: filter kept", settings.analog_filter_level, 1);
    check_int("OK: DMR filter kept", settings.dmr_destination_filter, 2);
    check_int("OK: CC filter on, TS filter on", settings.dmr_cc_ts_filter, 0x03);
    check("OK: distance sort kept", (settings.bitfield_options & BIT_DISTANCE_SORT) != 0);
    check("OK: talkaround kept", quick_menu_talkaround());
    check("OK: lockout kept", fake_lockout == LOCKOUT_TEMP);
    check("OK: the settings saved", (fake_settings_saves > saves) && !fake_settings_dirty);

    open_channel_menu(2); // and off again, with OK
    go(C_DUAL_WATCH);
    tap(UI_KEY_LEFT);
    go(C_FILTER);
    tap(UI_KEY_LEFT);
    go(C_TALKAROUND);
    tap(UI_KEY_LEFT);
    go(C_DIST_SORT);
    tap(UI_KEY_LEFT);
    press(UI_KEY_GREEN);
    check("OK: the dual watch off", !fake_dual_watch);
    check("OK: talkaround off", !quick_menu_talkaround());
    check("OK: distance sort off", (settings.bitfield_options & BIT_DISTANCE_SORT) == 0);
    check_int("OK: filter none", settings.analog_filter_level, 0);
}

/* ---- limits ---- */

static void dmr_filter_limits(void)
{
    open_channel_menu(2);
    go(C_DMR_FILTER);
    for (int i = 0; i < 6; i++) {
        tap(UI_KEY_RIGHT);
    }
    check_str("DMR filter stops at TGL", row_value(), "TGL");
    rotary(-1);
    check_str("the knob: back to Ct", row_value(), "Ct");
    rotary(-5);
    check_str("DMR filter stops at none", row_value(), text(TEXT_NONE));
    repeat(UI_KEY_RIGHT);
    check_str("held RIGHT: TG", row_value(), "TG");
    settings.dmr_destination_filter = 9; // out of range in the settings: none
    check_str("out of range: none", row_value(), text(TEXT_NONE));
    tap(UI_KEY_LEFT);
    check_int("out of range, LEFT: stays", settings.dmr_destination_filter, 9);
    tap(UI_KEY_RIGHT);
    check_int("out of range, RIGHT: TG", settings.dmr_destination_filter, 1);
}

static void talkaround_simplex(void)
{
    open_channel_menu(1); // simplex: no talkaround
    go(C_TALKAROUND);
    check_str("simplex: talkaround N/A", row_value(), text(TEXT_N_A));
    tap(UI_KEY_RIGHT);
    check("simplex: talkaround stays off", !quick_menu_talkaround());
    go(C_DIST_SORT);
    tap(UI_KEY_RIGHT);
    check("all channels: no distance sort", (settings.bitfield_options & BIT_DISTANCE_SORT) == 0);
    tap(UI_KEY_RED);
}

// Talkaround is for the channel it was turned on for (audit C-28): the channel screen asks quick_menu_talkaround() for
// each channel it puts on the radio. The main firmware turns it off with a channel change and a scan (OpenDM32
// uiChannelMode.c), so another repeater channel is not worked direct on its output
static void talkaround_channel(void)
{
    open_channel_menu(2);
    go(C_TALKAROUND);
    tap(UI_KEY_RIGHT);
    press(UI_KEY_GREEN);
    release(UI_KEY_GREEN);
    check("channel 2: talkaround on", quick_menu_talkaround());
    home_channel(3); // another repeater channel
    check("another channel: talkaround off", !quick_menu_talkaround());
    open_channel_menu(3);
    go(C_TALKAROUND);
    check_str("another channel's menu: talkaround off", row_value(), text(TEXT_OFF));
    tap(UI_KEY_RED); // Cancel
    check("cancel there: still off", !quick_menu_talkaround());
    home_channel(2);
    check("back on channel 2: still off", !quick_menu_talkaround());
}

static void lockout_states(void)
{
    open_channel_menu(2);
    go(C_LOCKOUT);
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_RIGHT);
    check_str("lockout permanent", row_value(), text(TEXT_LOCKOUT_SAVED));
    tap(UI_KEY_RIGHT);
    check("lockout stops at permanent", fake_lockout == LOCKOUT_PERMANENT);
    tap(UI_KEY_LEFT);
    check("lockout: the key beep", beep == SOUND_KEY);
    fake_lockout_fails = true;
    tap(UI_KEY_LEFT);
    check("lockout refused: the error beep", beep == SOUND_ERROR);
    check("lockout refused: kept", fake_lockout == LOCKOUT_TEMP);
    tap(UI_KEY_RED);
    check("cancel with the list full: the lockout stays", fake_lockout == LOCKOUT_TEMP);
    fake_lockout_fails = false;
    open_channel_menu(2);
    go(C_LOCKOUT);
    tap(UI_KEY_LEFT);
    tap(UI_KEY_LEFT);
    check("lockout stops at off", fake_lockout == LOCKOUT_OFF);
    tap(UI_KEY_RED);
    check("cancel: back to temp", fake_lockout == LOCKOUT_TEMP);
}

/* ---- the actions ---- */

static void details_row(void)
{
    open_channel_menu(2);
    go(C_DETAILS);
    press(UI_KEY_GREEN);
    check("the channel details instead of the menu", ui_top_screen() == &channel_details_screen);
    check_int("the menu replaced", ui_unit_depth(), 2);
}

static void channel_to_vfo(void)
{
    open_channel_menu(2);
    fake_vfos[0].name[0] = 'V';
    go(C_TO_VFO);
    press(UI_KEY_GREEN);
    check("channel to VFO: the frequencies", (fake_vfos[0].rx_freq == 43910000) && (fake_vfos[0].tx_freq == 43010000));
    check("channel to VFO: the mode and power",
          (fake_vfos[0].mode == CODEPLUG_MODE_DMR) && (fake_vfos[0].libre_dmr_power == 3));
    check("channel to VFO: the name kept", fake_vfos[0].name[0] == 'V');
    check_int("channel to VFO: the VFO saved", fake_vfo_saves, 1);
    check_int("channel to VFO: the VFO screen shown", fake_vfo_shown, 1);
    check("channel to VFO: the menu closed", !in_menu());
    check("channel to VFO: only the VFO written", flash_changed_only(VFO_RECORD(0), 56, NULL));

    open_channel_menu(0); // no channel: nothing
    go(C_TO_VFO);
    press(UI_KEY_GREEN);
    check_int("no channel: no copy", fake_vfo_saves, 1);
}

static void vfo_to_channel(void)
{
    codeplug_channel_t was;

    codeplug_get_channel(2, &was);
    open_channel_menu(2);
    go(C_FROM_VFO);
    press(UI_KEY_GREEN);
    screen();
    check("asks first", screen_has(text(TEXT_OVERWRITE_QM)) && screen_has(text(TEXT_PLEASE_CONFIRM)));
    check_str("asks: Yes", soft_left(), text(TEXT_YES));
    check_str("asks: No", soft_right(), text(TEXT_NO));
    tap(UI_KEY_RIGHT); // other keys: nothing
    press(UI_KEY_RED);
    release(UI_KEY_RED); // No
    check("no: still in the menu", in_menu());
    check_int("no: nothing written", fw_writes, 0);
    press(UI_KEY_GREEN);
    press(UI_KEY_GREEN); // yes
    check("yes: the menu closed", !in_menu());
    check("yes: only channel 2's octets after the name", flash_changed_only(CHANNEL_RECORD(2) + 16, 40, NULL));
    codeplug_channel_t c;
    codeplug_get_channel(2, &c);
    check("yes: the VFO's frequencies", (c.rx_freq == 14500000) && (c.tx_freq == 14500000));
    check("yes: FM", c.mode == CODEPLUG_MODE_FM);
    check("yes: the channel's name kept", memcmp(c.name, was.name, 16) == 0);

    open_channel_menu(0); // no channel: nothing written
    go(C_FROM_VFO);
    press(UI_KEY_GREEN);
    press(UI_KEY_GREEN);
    check_int("no channel: nothing written", fw_writes, 0);
}

static void vfo_to_new_channel(void)
{
    settings.tx_power_level = 4;
    open_vfo_menu(1);
    go(V_TO_NEW);
    press(UI_KEY_GREEN);
    screen();
    check("asks first: new channel", screen_has(text(TEXT_NEW_CHANNEL)));
    press(UI_KEY_GREEN);
    check("the menu closed", !in_menu());
    check("channel 4 made", codeplug_channel_in_use(4));
    codeplug_channel_t c;
    codeplug_get_channel(4, &c);
    check("named New channel 4", (memcmp(c.name, "New channel 4", 13) == 0) && ((uint8_t)c.name[13] == 0xFF));
    check("the VFO's frequency and mode", (c.rx_freq == 43300000) && (c.mode == CODEPLUG_MODE_DMR));
    check_int("the default power", c.libre_dmr_power, 5);
    check_int("all channels: no zone changed", fake_zone_changed, 0);
    check_int("back to the channel screen", fake_vfo_left, 1);

    add_zone(); // a zone in use: the new channel appended to it
    settings.current_zone = 0;
    open_vfo_menu(0);
    go(V_TO_NEW);
    press(UI_KEY_GREEN);
    press(UI_KEY_GREEN);
    codeplug_zone_t zone;
    codeplug_get_zone(0, &zone);
    check("channel 5 made", codeplug_channel_in_use(5));
    check("appended to the zone", (zone.channel_count == 3) && (zone.channels[2] == 5));
    check_int("the channel screen told", fake_zone_changed, 1);
}

static void vfo_frequencies(void)
{
    fake_vfos[0].tx_freq = 14560000;
    open_vfo_menu(0);
    go(V_SWAP);
    press(UI_KEY_GREEN);
    check("swap", (fake_vfos[0].rx_freq == 14560000) && (fake_vfos[0].tx_freq == 14500000));
    check("swap: the VFO saved", (fake_vfo_saves == 1) && flash_changed_only(VFO_RECORD(0), 56, NULL));
    open_vfo_menu(0);
    go(V_RX_TO_TX);
    press(UI_KEY_GREEN);
    check("rx to tx", fake_vfos[0].tx_freq == 14560000);
    fake_vfos[0].tx_freq = 14400000;
    open_vfo_menu(0);
    go(V_TX_TO_RX);
    press(UI_KEY_GREEN);
    check("tx to rx", fake_vfos[0].rx_freq == 14400000);
    check_int("each saved", fake_vfo_saves, 3);

    open_vfo_menu(0);
    go(V_VFO_AB);
    tap(UI_KEY_RIGHT);
    check_int("VFO B", settings.current_vfo_number, 1);
    tap(UI_KEY_RED);
    check_int("cancel: VFO A again", settings.current_vfo_number, 0);
    open_vfo_menu(1);
    go(V_VFO_AB);
    check_str("on VFO B: its name", row_name(), "VFO B");
}

static void scan_limits(void)
{
    open_vfo_menu(0); // 145.000 MHz
    go(V_SCAN_LOW);
    tap(UI_KEY_RIGHT);
    check_str("scan low = RX", row_value(), "145.000");
    check_int("scan low set", (long)settings.vfo_scan_low[0], 14500000);
    tap(UI_KEY_LEFT);
    check_str("LEFT: none again", row_value(), text(TEXT_NONE));
    press(UI_KEY_GREEN); // OK: the RX frequency, as RIGHT
    check_int("OK: scan low set", (long)settings.vfo_scan_low[0], 14500000);
    check("OK: the menu closed", !in_menu());
    check("OK: saved", !fake_settings_dirty);

    fake_vfos[0].rx_freq = 14400000; // a high limit under the low one: they swap
    open_vfo_menu(0);
    go(V_SCAN_HIGH);
    tap(UI_KEY_RIGHT);
    check("crossed: swapped", (settings.vfo_scan_low[0] == 14400000) && (settings.vfo_scan_high[0] == 14500000));
    check_str("the high limit shown", row_value(), "145.000");
    check_int("VFO B's limits untouched", (long)(settings.vfo_scan_low[1] | settings.vfo_scan_high[1]), 0);
    tap(UI_KEY_LEFT);
    check_int("LEFT: the high limit cleared", (long)settings.vfo_scan_high[0], 0);
    press(UI_KEY_GREEN);
    check_int("OK on the high limit: the RX frequency", (long)settings.vfo_scan_high[0], 14400000);
}

// The manual: Cancel "puts back the values of when the menu was opened"; the scan limits are values of the menu too
static void scan_limit_cancel(void)
{
    settings.vfo_scan_low[0] = 14400000;
    open_vfo_menu(0);
    go(V_SCAN_LOW);
    tap(UI_KEY_LEFT); // cleared
    go(V_SCAN_HIGH);
    tap(UI_KEY_RIGHT); // set
    tap(UI_KEY_RED);   // Cancel
    check_int("cancel: the scan low limit back", (long)settings.vfo_scan_low[0], 14400000);
    check_int("cancel: the scan high limit back", (long)settings.vfo_scan_high[0], 0);
}

static void tone_scan(void)
{
    open_vfo_menu(0); // FM
    go(V_TONE_SCAN);
    tap(UI_KEY_RIGHT);
    check_str("tone scan CTCSS", row_value(), "CTCSS");
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_RIGHT);
    check_str("tone scan stops at iDCS", row_value(), "iDCS");
    tap(UI_KEY_LEFT);
    check_str("tone scan DCS", row_value(), "DCS");
    press(UI_KEY_GREEN);
    check("tone scan: the menu closed", !in_menu());
    check_int("tone scan started for DCS", fake_tone_scan, 2);

    open_vfo_menu(0);
    go(V_TONE_SCAN);
    check_str("tone scan type kept between menus", row_value(), "DCS");
    tap(UI_KEY_RED);
    open_vfo_menu(1); // DMR: no tone scan
    go(V_TONE_SCAN);
    check_str("DMR: tone scan N/A", row_value(), text(TEXT_N_A));
    tap(UI_KEY_LEFT);
    fake_tone_scan = -1;
    press(UI_KEY_GREEN);
    check("DMR: OK closes the menu", !in_menu());
    check_int("DMR: no tone scan", fake_tone_scan, -1);
}

static void add_to_zone(void)
{
    open_channel_menu(2);
    go(C_ADD_TO_ZONE);
    press(UI_KEY_GREEN);
    check("add to zone: the menu closed", !in_menu());
    check_int("add to zone: the zone list for channel 2", fake_zone_list_channel, 2);

    open_channel_menu(0);
    go(C_ADD_TO_ZONE);
    press(UI_KEY_GREEN);
    release(UI_KEY_GREEN);
    check("no channel: the error beep", beep == SOUND_ERROR);
}

static void place_kept(void)
{
    char out[64];

    open_channel_menu(2);
    go(C_TS_FILTER);
    tap(UI_KEY_RED);
    open_channel_menu(2);
    check_str("opens where it was left", field("sel"), "7");
    tap(UI_KEY_RED);
    open_vfo_menu(0);
    check_str("the VFO menu its own place", field("sel"), "0");
    ui_push(&channel_details_screen, NULL);
    check("another screen on top: no description", !quick_menu_describe(out, sizeof(out)));
}

static void rotary_rows(void)
{
    open_channel_menu(2);
    go(C_FILTER);
    rotary(2);
    check_str("the knob changes the value", row_value(), "CTCSS|DCS");
    check_str("the knob does not move", field("sel"), "4");
}

const scenario_t quick_menu_scenarios[] = {
    {"qm_channel_rows", channel_rows},
    {"qm_vfo_rows", vfo_rows},
    {"qm_cancel", cancel_restores},
    {"qm_ok", ok_keeps},
    {"qm_dmr_filter", dmr_filter_limits},
    {"qm_simplex", talkaround_simplex},
    {"qm_talkaround_channel", talkaround_channel},
    {"qm_lockout", lockout_states},
    {"qm_details", details_row},
    {"qm_channel_to_vfo", channel_to_vfo},
    {"qm_vfo_to_channel", vfo_to_channel},
    {"qm_vfo_to_new", vfo_to_new_channel},
    {"qm_vfo_frequencies", vfo_frequencies},
    {"qm_scan_limits", scan_limits},
    {"qm_scan_limit_cancel", scan_limit_cancel},
    {"qm_tone_scan", tone_scan},
    {"qm_add_to_zone", add_to_zone},
    {"qm_place", place_kept},
    {"qm_rotary", rotary_rows},
    {NULL, NULL},
};
