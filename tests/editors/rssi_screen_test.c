// The RSSI screen (src/app/rssi_screen.c, docs/manual.en.md "RSSI": "dBm (large), S meter, frequency and mode. *
// shows the raw signal and noise readings too"), opened from the main menu, over the receiver's readings (faked in
// screens_fakes.c), read every RSSI_SCREEN_REFRESH_MS (rssi_screen.h) and drawn again only when they changed. The S
// meter's scale is the widget's (s_meter.c: S1 at -121 dBm, 6 dB a unit, S9 at -73 dBm).
#include "harness.h"
#include "screens_fakes.h"
#include "sms_fakes.h"

#include "list_screen.h"
#include "menus.h"
#include "rssi_screen.h"

static bool on_rssi(void) { return ui_top_screen() == &rssi_screen; }

// A frequency as drawn: its large digits and the small ones after them, or whole
static bool freq_shown(const char *want)
{
    char joined[64];

    for (int i = 0; i < shown_count; i++) {
        if (strcmp(shown[i].text, want) == 0) {
            return true;
        }
        if (i + 1 < shown_count) {
            snprintf(joined, sizeof(joined), "%s%s", shown[i].text, shown[i + 1].text);
            if (strcmp(joined, want) == 0) {
                return true;
            }
        }
    }
    return false;
}

static void on_channel(uint8_t mode, uint32_t rx)
{
    fake_radio_has_channel = true;
    fake_radio_channel = fm_test_channel("", rx, rx);
    fake_radio_channel.mode = mode;
}

// The main menu, then RSSI on it (main menu: RSSI, a screen)
static void open_rssi(void)
{
    screens_fakes_reset();
    ui_push(&list_screen, (void *)&main_menu);
    ui_push(&rssi_screen, NULL);
    screen_if_asked(); // its first frame
}

// Its readings: the dBm large, the S meter, the frequency and mode, the back key
static void rssi_shown(void)
{
    screens_fakes_reset();
    on_channel(CODEPLUG_MODE_FM, 14550000);
    fake_rx_dbm = -103;
    ui_push(&list_screen, (void *)&main_menu);
    ui_push(&rssi_screen, NULL);
    screen_if_asked();
    check("the title: RSSI", screen_has("RSSI"));
    check("the value: -103 dBm", screen_has("-103") && screen_has("dBm"));
    check("S4 at -103 dBm", screen_has("S4"));
    check("the mode: FM", screen_has("FM") && !screen_has("DMR"));
    check("the frequency", freq_shown("145.50000") && screen_has("MHz"));
    check_str("the right key: Back", soft_right(), "Back");
    check("no raw values without *", !screen_has("S/N  0 / 0"));

    fake_rx_dbm = -53; // S9 + 20 dB
    timer();
    screen_if_asked();
    check("-53 dBm: S9 +20dB", screen_has("-53") && screen_has("S9") && screen_has("+20dB"));
}

// A DMR channel: DMR on the mode's box
static void rssi_dmr(void)
{
    screens_fakes_reset();
    on_channel(CODEPLUG_MODE_DMR, 43910000);
    fake_rx_dbm = -80;
    ui_push(&rssi_screen, NULL);
    screen_if_asked();
    check("the mode: DMR", screen_has("DMR") && !screen_has("FM"));
    check("its frequency", freq_shown("439.10000"));
}

// No channel: no mode, no frequency; the value still shown
static void rssi_no_channel(void)
{
    open_rssi();
    fake_rx_dbm = -121;
    timer();
    screen_if_asked();
    check("no channel: the value", screen_has("-121") && screen_has("S1"));
    check("no channel: no mode", !screen_has("FM") && !screen_has("DMR"));
    check("no channel: no frequency", !screen_has("MHz"));
}

// Read every RSSI_SCREEN_REFRESH_MS; drawn again only when a reading changed
static void rssi_refresh(void)
{
    open_rssi();
    on_channel(CODEPLUG_MODE_FM, 14550000);
    fake_rx_dbm = -110;
    timer();
    screen_if_asked();
    int reads = fake_rx_reads;
    int32_t in = (int32_t)(ui_unit_timer_due() - fake_now_ms());
    check("read again in RSSI_SCREEN_REFRESH_MS", ui_unit_timer_running() && (in > RSSI_SCREEN_REFRESH_MS - 20) &&
                                                      (in <= RSSI_SCREEN_REFRESH_MS));
    (void)ui_unit_redraw_asked();
    timer();
    check("read", fake_rx_reads == reads + 1);
    check("unchanged: not drawn again", !ui_unit_redraw_asked());
    check("and read again later", ui_unit_timer_running());

    fake_rx_dbm = -98;
    timer();
    check("the signal changed: drawn again", ui_unit_redraw_asked());
    screen();
    check("the new value", screen_has("-98") && !screen_has("-110"));

    fake_rx_open = true; // the squelch opens at the same level
    timer();
    check("the squelch opened: drawn again", ui_unit_redraw_asked());
    fake_rx_raw = 140;
    timer();
    check("the raw reading changed: drawn again", ui_unit_redraw_asked());

    ui_event_t battery = {.type = UI_EVENT_DATA, .what = UI_DATA_BATTERY};
    beep = ui_unit_event(&battery);
    check("the battery: drawn again", ui_unit_redraw_asked());
}

// *: the raw signal and noise readings too; * again: not
static void rssi_raw(void)
{
    open_rssi();
    fake_rx_raw = 120;
    fake_rx_noise = 30;
    timer();
    screen_if_asked();
    check("no raw values yet", !screen_has("S/N  120 / 30"));
    tap(UI_KEY_STAR);
    check("*: drawn again", screen_if_asked());
    check("*: the raw signal and noise", screen_has("S/N  120 / 30"));
    check("*: still the RSSI screen", on_rssi());
    fake_rx_raw = 125;
    timer();
    screen_if_asked();
    check("the raw readings follow", screen_has("S/N  125 / 30"));
    tap(UI_KEY_STAR);
    check("* again: drawn again", screen_if_asked());
    check("* again: not shown", !screen_has("S/N  125 / 30"));
}

// The left or right key: back to the menu; the right key held: home
static void rssi_back(void)
{
    open_rssi();
    tap(UI_KEY_GREEN);
    check("the left key: back to the menu", (ui_top_screen() == &list_screen) && (ui_unit_depth() == 2));

    ui_push(&rssi_screen, NULL);
    press(UI_KEY_RED);
    check("the right key: back on its release, not its press", on_rssi());
    release(UI_KEY_RED);
    check("the right key: back to the menu", (ui_top_screen() == &list_screen) && (ui_unit_depth() == 2));

    ui_push(&rssi_screen, NULL);
    tap(UI_KEY_UP);
    tap(UI_KEY_5);
    check("other keys: stays", on_rssi());
    hold(UI_KEY_RED);
    check("the right key held: home", ui_unit_depth() == 1);
}

// A channel in another mode (M17): the mode's box says what is received
static void rssi_mode_m17(void)
{
    open_rssi();
    on_channel(CODEPLUG_MODE_M17, 43300000);
    timer();
    screen_if_asked();
    check("an M17 channel: M17 on the mode's box, not FM", screen_has("M17") && !screen_has("FM"));
}

const scenario_t rssi_screen_scenarios[] = {
    {"rssi_shown", rssi_shown},
    {"rssi_dmr", rssi_dmr},
    {"rssi_no_channel", rssi_no_channel},
    {"rssi_refresh", rssi_refresh},
    {"rssi_raw", rssi_raw},
    {"rssi_back", rssi_back},
    {"rssi_mode_m17", rssi_mode_m17},
    {NULL, NULL},
};
