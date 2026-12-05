// The DMR hotspot screen (src/app/hotspot_screen.c, docs/manual.en.md 13 "DMR hotspot (MMDVM)"): when the computer
// starts talking MMDVM the radio shows it and starts the hotspot; it shows the calls in and out or the host's IP
// address, the frequency and the power; it goes when the hotspot ends (MMDVMHost silent for 20 s; with BlueDV, the
// back key). The hotspot service is faked (screens_fakes.c): wanted, running, its status, its starts and stops.
#include "harness.h"
#include "screens_fakes.h"

#include "cps_screen.h"
#include "hotspot_screen.h"
#include "list_screen.h"
#include "menus.h"
#include "settings.h"

// As main.c screen_hooks() (not secured): the hotspot's screen, then the CPS's, over all others
static bool app_hooks(const ui_event_t *ev)
{
    return hotspot_screen_hook(ev) || cps_screen_hook(ev);
}

static void start(void)
{
    screens_fakes_reset();
    ui_set_event_hook(app_hooks);
}

// What hotspot.c posts: a host wants it, it ended, or what it shows changed
static void hotspot_event(void)
{
    ui_event_t ev = {.type = UI_EVENT_DATA, .what = UI_DATA_HOTSPOT};

    beep = ui_unit_event(&ev);
}

// What hotspot.c posts when what it shows changed; drawn only if the screen asks (as the UI task)
static void update(void)
{
    hotspot_event();
    screen_if_asked();
}

static bool on_hotspot(void) { return ui_top_screen() == &hotspot_screen; }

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

// The host talking MMDVM on 438.800 MHz RX, 431.200 MHz TX, colour code 1, 3W (the radio's level 4: manual 11 "Power
// levels: 50mW, 500mW, 1W, 2W, 3W ...")
static void host_set_up(void)
{
    fake_hotspot.show = HOTSPOT_SHOW_IDLE;
    fake_hotspot.rx_freq = 43880000;
    fake_hotspot.tx_freq = 43120000;
    fake_hotspot.colour_code = 1;
    fake_hotspot.power_level = 4;
}

static void open_hotspot(void)
{
    start();
    fake_hotspot_wanted = true;
    hotspot_event();
    screen_if_asked(); // its first frame
}

// No host: nothing; a host talking MMDVM: the screen, over any other, and the hotspot started once
static void hs_start(void)
{
    start();
    hotspot_event();
    check("not wanted: no screen", !on_hotspot() && (ui_unit_depth() == 1));
    check("not wanted: not started", !fake_hotspot_running);

    ui_push(&list_screen, (void *)&main_menu);
    fake_hotspot_wanted = true;
    hotspot_event();
    check("wanted: the hotspot screen over the main menu", on_hotspot() && (ui_unit_depth() == 3));
    check("wanted: the hotspot started", fake_hotspot_running && (fake_hotspot_starts == 1));
    hotspot_event();
    hotspot_event();
    check("more events: one hotspot screen", ui_unit_depth() == 3);
}

// Waiting for the host: the title, "Waiting", no power, no frequency
static void hs_waiting(void)
{
    open_hotspot();
    fake_hotspot.show = HOTSPOT_SHOW_WAITING;
    fake_hotspot.colour_code = 1;
    fake_hotspot.power_level = 4;
    update();
    check("the title: Hotspot", screen_has("Hotspot"));
    check("waiting for the host", screen_has("Waiting for Pi-Star"));
    check("DMR in the status bar", screen_has("DMR") && screen_has("CC1"));
    check("waiting: no power", !screen_has("3W"));
    check("waiting: no frequency", !screen_has("MHz"));
}

// Set up, no call: the host's IP address, the RX frequency, the power, the colour code
static void hs_idle(void)
{
    open_hotspot();
    host_set_up();
    fake_hotspot.colour_code = 7;
    snprintf(fake_hotspot.ip, sizeof(fake_hotspot.ip), "192.168.1.20");
    update();
    check("the host's IP address", screen_has("192.168.1.20"));
    check("the power: 3W", screen_has("3W"));
    check("the colour code: CC7", screen_has("CC7"));
    check("the RX frequency", freq_shown("438.80000") && screen_has("RX") && screen_has("MHz"));
    check("not the TX frequency", !freq_shown("431.20000"));

    fake_hotspot.power_level = 8;
    update();
    check("the power the host set: 10W", screen_has("10W"));
    fake_hotspot.pocsag = true;
    update();
    check("POCSAG", screen_has("<POCSAG>"));
}

// A call received, sent to the network: RX, the caller's ID, the talk group, the RX frequency
static void hs_rx_call(void)
{
    open_hotspot();
    host_set_up();
    fake_hotspot.show = HOTSPOT_SHOW_RX;
    fake_hotspot.source = 2345678;
    fake_hotspot.destination = 91;
    update();
    check("the caller's ID", screen_has("ID 2345678"));
    check("the talk group", screen_has("TG 91"));
    check("the RX frequency", freq_shown("438.80000") && !freq_shown("431.20000"));
    check("the power", screen_has("3W"));

    fake_hotspot.destination = 0; // no destination: no chip
    update();
    check("no destination: no TG", !screen_has("TG 0"));
}

// A call of the network, transmitted: TX, the ID, the private call, the TX frequency
static void hs_tx_call(void)
{
    open_hotspot();
    host_set_up();
    fake_hotspot.show = HOTSPOT_SHOW_TX;
    fake_hotspot.source = 3021234;
    fake_hotspot.destination = 1234567;
    fake_hotspot.private_call = true;
    update();
    check("the caller's ID", screen_has("ID 3021234"));
    check("a private call: PC", screen_has("PC 1234567") && !screen_has("TG 1234567"));
    check("transmitting: the TX frequency", freq_shown("431.20000") && !freq_shown("438.80000"));
    check("TX", screen_has("TX"));

    fake_hotspot.show = HOTSPOT_SHOW_CW; // MMDVMHost's CW ID, transmitted
    update();
    check("the CW ID", screen_has("<CW ID>"));
    check("the CW ID: the TX frequency", freq_shown("431.20000"));
}

// MMDVMHost's RF level left at 100 % (255): the hotspot transmits at the settings' power (hotspot.c, hotspot.h
// power_level -1); the screen shows the power (manual 13)
static void hs_settings_power(void)
{
    open_hotspot();
    host_set_up();
    fake_hotspot.power_level = -1;
    settings.tx_power_level = 6; // 5W (manual 11: 50mW, 500mW, 1W, 2W, 3W, 4W, 5W ...)
    update();
    check("the settings' power: 5W", screen_has("5W"));
    check("the frequency", freq_shown("438.80000"));
}

// With MMDVMHost the keys do nothing: it would not recover from a hotspot that went away
static void hs_keys_mmdvm(void)
{
    static const uint8_t keys[] = {UI_KEY_RED, UI_KEY_GREEN, UI_KEY_UP, UI_KEY_DOWN, UI_KEY_5, UI_KEY_HASH};

    open_hotspot();
    host_set_up();
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        tap(keys[i]);
    }
    hold(UI_KEY_RED);
    check("MMDVM: keys do nothing", on_hotspot() && (ui_unit_depth() == 2));
    check("MMDVM: the hotspot not stopped", fake_hotspot_stops == 0);
}

// BlueDV: the back key ends it; the screen goes when the hotspot has ended
static void hs_bluedv_back(void)
{
    open_hotspot();
    host_set_up();
    fake_hotspot.bluedv = true;
    tap(UI_KEY_GREEN);
    check("BlueDV: the left key does nothing", fake_hotspot_stops == 0);
    tap(UI_KEY_RED);
    check("BlueDV: the back key stops it", fake_hotspot_stops == 1);
    check("not gone before it ended", on_hotspot());
    fake_hotspot_running = false;
    fake_hotspot_wanted = false;
    hotspot_event();
    check("ended: home", !on_hotspot() && (ui_unit_depth() == 1));
}

// MMDVMHost silent for 20 s: the hotspot ends, the screen goes back to what it covered
static void hs_ended(void)
{
    start();
    ui_push(&list_screen, (void *)&main_menu);
    fake_hotspot_wanted = true;
    hotspot_event();
    host_set_up();
    ui_event_t battery = {.type = UI_EVENT_DATA, .what = UI_DATA_BATTERY};
    fake_hotspot_running = false;
    beep = ui_unit_event(&battery);
    check("another event: still shown", on_hotspot());
    fake_hotspot_wanted = false;
    hotspot_event();
    check("ended: back on the main menu", (ui_top_screen() == &list_screen) && (ui_unit_depth() == 2));
    hotspot_event();
    check("ended: not shown again", ui_top_screen() == &list_screen);
}

// A CPS read while the hotspot runs (manual 13: "The CPS works while the hotspot runs"), then calls through the
// hotspot; MMDVMHost silent for 20 s: the hotspot ends, home again
static void hs_after_cps(void)
{
    open_hotspot();
    host_set_up();
    cps_screen_transfer(1, 0x8030, 1024, false); // the zones (cable_link.c CPS_ACCESS_FLASH)
    ui_event_t cps = {.type = UI_EVENT_DATA};
    check("the CPS's data posted", ui_unit_data_posted(&cps.what));
    beep = ui_unit_event(&cps);
    check("the CPS screen over the hotspot's", (ui_top_screen() == &cps_screen) && (ui_unit_depth() == 3));
    cps_screen_close();
    check("the CPS's close posted", ui_unit_data_posted(&cps.what));
    beep = ui_unit_event(&cps);
    timer();
    check("the CPS closed: the hotspot screen again", on_hotspot() && (ui_unit_depth() == 2));

    fake_hotspot.show = HOTSPOT_SHOW_RX; // a call through the hotspot
    hotspot_event();
    check("a call: one hotspot screen", ui_unit_depth() == 2);
    fake_hotspot_running = false;
    fake_hotspot_wanted = false;
    hotspot_event();
    tap(UI_KEY_RED);
    hold(UI_KEY_RED);
    check("ended: home", ui_unit_depth() == 1);
}

// The hotspot ends (MMDVMHost silent for 20 s) while a CPS read is on top of its screen: after the CPS's close, home
static void hs_end_under_cps(void)
{
    ui_event_t cps = {.type = UI_EVENT_DATA};

    open_hotspot();
    host_set_up();
    cps_screen_transfer(1, 0x8030, 1024, false); // the zones (cable_link.c CPS_ACCESS_FLASH)
    check("the CPS's data posted", ui_unit_data_posted(&cps.what));
    beep = ui_unit_event(&cps);
    check("the CPS screen over the hotspot's", (ui_top_screen() == &cps_screen) && (ui_unit_depth() == 3));
    fake_hotspot_running = false;
    fake_hotspot_wanted = false;
    hotspot_event();
    check("the hotspot ended under the CPS screen: the CPS screen stays", ui_top_screen() == &cps_screen);
    cps_screen_close();
    check("the CPS's close posted", ui_unit_data_posted(&cps.what));
    beep = ui_unit_event(&cps);
    timer();
    check("the CPS screen gone after its close", (ui_top_screen() != &cps_screen) && (ui_unit_depth() <= 2));
    check("under it: the hotspot screen or home", on_hotspot() || (ui_unit_depth() == 1));
    tap(UI_KEY_RED);
    hold(UI_KEY_RED);
    check("both ended: home", ui_unit_depth() == 1);
}

// A screen under the hotspot's with its own channel (as the channel screen): the radio is the hotspot's while it runs
// (the UI leaves it alone), the screen's channel again once it ended
static codeplug_channel_t under_channel;
static const codeplug_channel_t *under_channel_of(void) { return &under_channel; }
static const ui_screen_t channel_home = {.channel = under_channel_of};

static void hs_channel_kept(void)
{
    start();
    under_channel = fm_test_channel("Home", 14652000, 14652000);
    ui_replace(&channel_home, NULL);
    fake_hotspot_wanted = true;
    int sets = fake_radio_sets;
    hotspot_event();
    check("the hotspot screen", on_hotspot());
    host_set_up();
    fake_hotspot.show = HOTSPOT_SHOW_RX;
    hotspot_event();
    tap(UI_KEY_GREEN);
    check("while it runs: the radio left to the hotspot", fake_radio_sets == sets);
    fake_hotspot_running = false;
    fake_hotspot_wanted = false;
    hotspot_event();
    check("ended: the home screen's channel to the radio again", (fake_radio_sets > sets) &&
                                                                   (fake_radio_set.rx_freq == 14652000));
}

const scenario_t hotspot_screen_scenarios[] = {
    {"hs_start", hs_start},
    {"hs_waiting", hs_waiting},
    {"hs_idle", hs_idle},
    {"hs_rx_call", hs_rx_call},
    {"hs_tx_call", hs_tx_call},
    {"hs_settings_power", hs_settings_power},
    {"hs_keys_mmdvm", hs_keys_mmdvm},
    {"hs_bluedv_back", hs_bluedv_back},
    {"hs_ended", hs_ended},
    {"hs_after_cps", hs_after_cps},
    {"hs_end_under_cps", hs_end_under_cps},
    {"hs_channel_kept", hs_channel_kept},
    {NULL, NULL},
};
