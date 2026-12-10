// The CPS screen (src/app/cps_screen.c, docs/manual.en.md 13 "Writing the codeplug"): while the CPS reads or writes,
// the radio shows which part (channels, zones, contacts, ...) and how far, over every other screen, and goes back to
// it after the CPS's close. The requests come as cable_link.c passes them (cps_screen_transfer(), cps_screen_close());
// the screen goes over the others through the UI's event hook, as main.c screen_hooks() installs it.
#include <stdlib.h>

#include "harness.h"
#include "screens_fakes.h"

#include "cps_screen.h"
#include "hotspot_screen.h"
#include "list_screen.h"
#include "menus.h"
#include "widgets.h"

// cable_link.c CPS_ACCESS_x: the areas the CPS names
#define AREA_FLASH      1
#define AREA_EEPROM     2
#define AREA_MCU_ROM    5
#define AREA_RADIO_INFO 9

// The parts in the CPS's addresses (the data flash window; the CPS adds 0x20000 to its flash part on the DM-32), from
// the stores' own layouts, not from cps_screen.c's table
#define USER_CALLSIGN     0x000E0                         // codeplug.c ADDR_USER_CALLSIGN
#define CHANNELS_1        0x03780                         // codeplug.c ADDR_CHANNEL_HEADER_EEPROM: the bank of
#define CHANNELS_1_SIZE   (16 + (128 * 56))               // channels 1 - 128, 56 octets each after a 16 octet table
#define LAST_USED         0x06000                         // codeplug.c ADDR_LAST_USED
#define ZONES             0x08030                         // codeplug.c ADDR_ZONE_LIST
#define OPENGD77_CAL      0x10000                         // cable_link.c CPS_CALIBRATION
#define CHANNELS_129      (0x20000 + 0x7B1B0)             // codeplug.c FLASH_PART_OFFSET + ADDR_CHANNEL_HEADER_FLASH
#define CHANNELS_129_SIZE (7 * (16 + (128 * 56)))         // codeplug.c: 7 more banks of 128, each after its table
#define CONTACTS          (0x20000 + 0x87620)             // codeplug.c ADDR_CONTACTS
#define RX_GROUPS         (0x20000 + 0x8D620)             // codeplug.c ADDR_RX_GROUP_LENGTH
#define DMR_IDS           (0x20000 + 0x30000)             // dmr_ids.c LOCATION_1, cable_link.c DMR_IDS_AREA_1
#define DMR_IDS_SIZE      0x40000                         // dmr_ids.c AREA_1_SPACE, to cable_link.c DMR_IDS_AREA_1_END
#define DMR_IDS_2         (0x20000 + 0x8F400)             // dmr_ids.c LOCATION_2_N_FORMAT, in cable_link.c AREA_2
#define NO_PART           0x0C000                         // past the zones, under the OpenGD77 calibration
#define READ_MAX          1533                            // cable_link.c handle_read(): CABLE_LINK_BUFFER_SIZE - 3

// As main.c screen_hooks(): the hotspot's screen, then the CPS's, over all others
static bool app_hooks(const ui_event_t *ev)
{
    return hotspot_screen_hook(ev) || cps_screen_hook(ev);
}

static void start(void)
{
    screens_fakes_reset();
    ui_set_event_hook(app_hooks);
}

// The data event posted since, given to the UI as its task takes it; false: none was posted
static bool deliver(void)
{
    ui_event_t ev = {.type = UI_EVENT_DATA};
    bool posted = ui_unit_data_posted(&ev.what);

    if (posted) {
        beep = ui_unit_event(&ev);
    }
    return posted;
}

static bool on_cps(void) { return ui_top_screen() == &cps_screen; }

// The part's percentage drawn ("42%"); NULL: none. #414: the top bar always shows the battery's, not counted
static const char *percent_shown(void)
{
    for (int i = 0; i < shown_count; i++) {
        size_t n = strlen(shown[i].text);

        if ((shown[i].y >= WIDGET_STATUS_BAR_HEIGHT) && (n > 1) && (shown[i].text[n - 1] == '%')) {
            return shown[i].text;
        }
    }
    return NULL;
}

// One request of the CPS (no more than the cable takes), given to the UI; the screen drawn when it asks
static void request(int area, uint32_t address, uint32_t bytes, bool writing)
{
    check("a request the cable takes", bytes <= READ_MAX);
    cps_screen_transfer(area, address, bytes, writing);
    deliver();
    screen_if_asked();
}

// bytes from address in requests of block octets
static void requests(int area, uint32_t address, uint32_t bytes, uint32_t block, bool writing)
{
    for (uint32_t done = 0; done < bytes; done += block) {
        request(area, address + done, ((bytes - done) < block) ? (bytes - done) : block, writing);
    }
}

// The CPS's close ('C' 5), given to the UI
static void close_cps(void)
{
    cps_screen_close();
    deliver();
}

// A read from the channel screen: the screen comes with the first codeplug data, says what and how far
static void cps_read_shown(void)
{
    start();
    request(AREA_RADIO_INFO, 0, 64, false);
    check("the radio info read: no screen", !on_cps() && (ui_unit_depth() == 1));
    request(AREA_MCU_ROM, 0x1000, 64, false);
    check("the firmware's memory read: no screen", !on_cps());

    requests(AREA_EEPROM, CHANNELS_1, CHANNELS_1_SIZE / 2, CHANNELS_1_SIZE / 8, false);
    check("the first codeplug data: the CPS screen over the home screen", on_cps() && (ui_unit_depth() == 2));
    check("the title: CPS", screen_has("CPS"));
    check("reading", screen_has("Reading") && !screen_has("Writing"));
    check("the part: Channels", screen_has("Channels"));
    check_str("half the channels' part", percent_shown(), "50%");
    check("the bottom bar: keep the cable in", screen_has("Keep the cable in"));

    requests(AREA_EEPROM, CHANNELS_1 + (CHANNELS_1_SIZE / 2), CHANNELS_1_SIZE / 2, CHANNELS_1_SIZE / 8, false);
    check_str("the channels' part read to its end", percent_shown(), "100%");
}

// Each part of the codeplug by its address, the percentage of that part
static void cps_parts(void)
{
    static const struct {
        uint32_t address;
        const char *part;
    } parts[] = {
        {USER_CALLSIGN, "General settings"},   {CHANNELS_1 + 16, "Channels"}, {LAST_USED, "General settings"},
        {ZONES, "Zones"},                      {OPENGD77_CAL, "Calibration"}, {CHANNELS_129 + 16, "Channels"},
        {CONTACTS, "Contacts"},                {RX_GROUPS, "RX groups"},
    };
    char what[96];

    start();
    for (unsigned i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        request(AREA_FLASH, parts[i].address, 32, false);
        snprintf(what, sizeof(what), "0x%05X: %s", (unsigned)parts[i].address, parts[i].part);
        check(what, on_cps() && screen_has(parts[i].part));
        snprintf(what, sizeof(what), "0x%05X: a percentage", (unsigned)parts[i].address);
        check(what, percent_shown() != NULL);
    }
    requests(AREA_FLASH, CHANNELS_129, (CHANNELS_129_SIZE / 4) + 1, 1143, false); // 11 requests
    check_str("a quarter of channels 129 - 1024", percent_shown(), "25%");

    request(AREA_FLASH, NO_PART, 1024, false);
    check("an address in no part: Codeplug", screen_has("Codeplug"));
    check("no percentage for it", percent_shown() == NULL);
    check("still reading", screen_has("Reading"));
}

// A write: "Writing", the parts as for a read
static void cps_write_shown(void)
{
    start();
    request(AREA_FLASH, CONTACTS, 1024, true);
    check("a write: the CPS screen", on_cps());
    check("writing", screen_has("Writing") && !screen_has("Reading"));
    check("the contacts", screen_has("Contacts"));
    request(AREA_FLASH, CONTACTS, 1024, false);
    check("read back: reading", screen_has("Reading") && !screen_has("Writing"));
}

// Drawn again as the CPS goes on, not for each request: the percentage shown is the last one
static void cps_progress(void)
{
    int requests = 0;
    int posts = 0;
    int lagging = 0;

    start();
    for (uint32_t done = 0; done < CHANNELS_129_SIZE; done += 256) {
        uint32_t bytes = ((CHANNELS_129_SIZE - done) < 256) ? (CHANNELS_129_SIZE - done) : 256;

        cps_screen_transfer(AREA_FLASH, CHANNELS_129 + done, bytes, false);
        requests++;
        posts += deliver() ? 1 : 0;
        screen_if_asked();
        int read = (int)(((done + bytes) * 100) / CHANNELS_129_SIZE);
        const char *drawn = percent_shown();
        if (!drawn || (read - atoi(drawn) > 5) || (atoi(drawn) > read)) {
            printf("  %d %% read, %s drawn\n", read, drawn ? drawn : "nothing");
            lagging++;
        }
    }
    check("the percentage drawn as it goes, within 5 points", lagging == 0);
    check_str("the whole part read: drawn so", percent_shown(), "100%");
    check("drawn again as it goes", posts >= 10);
    check("not for each request of 256 octets", posts < (requests / 2));
}

// Keys do nothing while the CPS has the radio
static void cps_keys(void)
{
    static const uint8_t keys[] = {UI_KEY_GREEN, UI_KEY_RED, UI_KEY_UP, UI_KEY_DOWN, UI_KEY_1, UI_KEY_STAR};

    start();
    ui_push(&list_screen, (void *)&main_menu);
    request(AREA_FLASH, ZONES, 1024, false);
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        tap(keys[i]);
    }
    hold(UI_KEY_RED);
    hold(UI_KEY_GREEN);
    check("keys: the CPS screen stays, over the menu", on_cps() && (ui_unit_depth() == 3));
    rotary(2);
    check("the knob: still there", on_cps());
}

// After the close: a moment more, then back to the screen it covered
static void cps_close(void)
{
    start();
    ui_push(&list_screen, (void *)&main_menu);
    request(AREA_FLASH, ZONES, 1024, false);
    check("over the main menu", on_cps() && (ui_unit_depth() == 3));

    uint32_t closed_at = fake_now_ms();

    close_cps();
    check("closed: not gone at once", on_cps());
    check("closed: a time to go", ui_unit_timer_running());
    int32_t in = (int32_t)(ui_unit_timer_due() - closed_at);
    check("gone after a moment: 1 to 5 s", (in >= 1000) && (in <= 5000));
    timer();
    check("then back on the main menu", (ui_top_screen() == &list_screen) && (ui_unit_depth() == 2));
    check("the menu drawn again", screen_if_asked() && screen_has("Menu"));

    // A second read: the screen again
    request(AREA_FLASH, CONTACTS, 1024, false);
    check("a second read: the CPS screen again", on_cps());
    close_cps();
    timer();
    check("closed again: the menu", ui_top_screen() == &list_screen);
}

// More data during the moment after a close (the CPS reads again at once): the screen stays
static void cps_close_then_more(void)
{
    start();
    request(AREA_FLASH, ZONES, 1024, false);
    close_cps();
    request(AREA_FLASH, CONTACTS, 1024, true);
    timer();
    check("data after the close: the screen stays", on_cps());
    check("writing the contacts", screen_has("Writing") && screen_has("Contacts"));
    close_cps();
    timer();
    check("its own close: home", (ui_unit_depth() == 1) && !on_cps());
}

// The DMR ID database the CPS writes at dmr_ids.c's locations (cable_link.c DMR_IDS_AREA_1 and _2): its part
static void cps_dmr_ids(void)
{
    start();
    request(AREA_FLASH, DMR_IDS, 1024, true);
    check("the database's start: DMR ID database", screen_has("DMR ID database"));
    check_str("the database's start: 0%", percent_shown(), "0%");
    request(AREA_FLASH, DMR_IDS + (DMR_IDS_SIZE * 3 / 4), 1024, true);
    check("three quarters in: DMR ID database", screen_has("DMR ID database"));
    request(AREA_FLASH, CONTACTS, 1024, true); // another part between: the next frame drawn anew
    check("the contacts between", screen_has("Contacts") && !screen_has("DMR ID database"));
    request(AREA_FLASH, DMR_IDS_2, 1024, true);
    check("its second part (0xAF400): DMR ID database", screen_has("DMR ID database"));
}

// The CPS while the hotspot runs (manual 13: "The CPS works while the hotspot runs"): its screen over the hotspot's,
// the hotspot's events meanwhile; after the CPS's close and the hotspot's end, home again
static void cps_over_hotspot(void)
{
    ui_event_t hotspot_event = {.type = UI_EVENT_DATA, .what = UI_DATA_HOTSPOT};

    start();
    fake_hotspot_wanted = true;
    beep = ui_unit_event(&hotspot_event);
    check("the hotspot screen", (ui_top_screen() == &hotspot_screen) && (ui_unit_depth() == 2));
    request(AREA_FLASH, ZONES, 1024, false);
    check("the CPS screen over it", on_cps() && (ui_unit_depth() == 3));

    fake_hotspot.show = HOTSPOT_SHOW_RX; // a call through the hotspot meanwhile
    beep = ui_unit_event(&hotspot_event);
    check("a hotspot event: the hotspot screen not pushed again", ui_unit_depth() <= 3);

    close_cps();
    timer();
    fake_hotspot_running = false; // MMDVMHost silent for 20 s: ended
    fake_hotspot_wanted = false;
    beep = ui_unit_event(&hotspot_event);
    timer();
    tap(UI_KEY_RED);
    hold(UI_KEY_RED);
    check("both ended: home again", ui_unit_depth() == 1);
}

const scenario_t cps_screen_scenarios[] = {
    {"cps_read_shown", cps_read_shown},
    {"cps_parts", cps_parts},
    {"cps_write_shown", cps_write_shown},
    {"cps_progress", cps_progress},
    {"cps_keys", cps_keys},
    {"cps_close", cps_close},
    {"cps_close_then_more", cps_close_then_more},
    {"cps_dmr_ids", cps_dmr_ids},
    {"cps_over_hotspot", cps_over_hotspot},
    {NULL, NULL},
};
