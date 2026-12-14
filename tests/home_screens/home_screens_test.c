// The channel and VFO home screens (src/app/channel_screen.c, src/app/vfo_screen.c) on the real UI stack: ui.c's loop
// (ui_unit.c), the list screen, the widgets, the frame buffer and the fonts, the key map, the TX target, the scan, the
// settings and the codeplug, read from a CPS image in the simulated flash. The keys come as the key driver posts them;
// what is checked is what the radio is tuned to, what the LCD shows, the beeps and what is written.
// Expected behaviour: docs/manual.en.md (1 Keys, 3 Channel mode, 4 VFO mode). Usage: home_screens <scenario>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "home_fakes.h"
#include "settings.h"
#include "keymap.h"
#include "radio.h"
#include "theme.h"
#include "tones.h"
#include "channel_screen.h"
#include "vfo_screen.h"
#include "scan.h"
#include "tx_target.h"
#include "extra_options.h"
#include "list_screen.h"
#include "number_entry.h"
#include "fm_radio.h"
#include "channel_details.h"
#include "channel_grid.h"
#include "last_heard.h"
#include "sound.h"
#include "fonts.h"
#include "menus.h"
#include "widgets.h"

extern volatile int channel_screen_zone; // channel_screen.c: what is shown, for dm32dbg.py
extern volatile int channel_screen_channel;

static int failures;

// HOME_SCREENS_DUMP=1: the texts of the last frame, to see what a screen shows (at each failed check and the end)
static void dump_shown(void)
{
    for (int i = 0; i < shown_count; i++) {
        printf("  %4d,%4d  %s\n", (int)shown[i].x, (int)shown[i].y, shown[i].text);
    }
}

#define CHECK(what, cond)                                                                                              \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            printf("FAIL %s: line %d\n", (what), __LINE__); /* words first: a known fault names them */                \
            if (getenv("HOME_SCREENS_DUMP")) {                                                                         \
                dump_shown();                                                                                          \
            }                                                                                                          \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

/* The codeplug: a CPS image (BCD frequencies and tones, 0xFF padded names, 16 channels a zone) */

#define ADDR_CHANNEL_BITMAP 0x3780
#define ADDR_CHANNELS       0x3790
#define ADDR_ZONE_IN_USE    0x8010
#define ADDR_ZONES          0x8030
#define ADDR_VFO_A          0x7590
#define ADDR_CONTACTS       (0x20000 + 0x87620)
#define ADDR_RX_GROUP_LEN   (0x20000 + 0x8D620)
#define ADDR_RX_GROUPS      (0x20000 + 0x8D6A0)
#define CSS_NONE            0xFFFF
#define DCS_023N            0x8023

typedef struct {
    const char *name;
    uint8_t mode;         // stored: 0 analog, 1 digital
    uint8_t opendmr_mode; // 0xA0 | 1 AM, 2 USB, 3 LSB; | 4 P25, 5 NXDN, 6 M17, 7 YSF
    uint32_t rx_bcd;
    uint32_t tx_bcd;
    uint16_t rx_tone; // BCD CTCSS, DCS flags, CSS_NONE
    uint16_t tx_tone;
    uint8_t colour; // DMR CC, P25 NAC low, NXDN RAN, M17 CAN, YSF DG-ID
    uint8_t flag2;  // 0x40 TS2
    uint8_t flag4;  // 0x02 25 kHz, 0x04 Rx only, 0x20 zone skip
    uint16_t contact;
    uint8_t rx_group;
    uint8_t sql;
    uint8_t power;
    uint8_t tag; // unused2: P25 0xA0 | NAC high nibble, YSF 0xB0
} raw_channel_t;

// Zone 0 "Local": 1 - 5; zone 1 "Digital": 6 - 10; then All channels (zone 2)
static const raw_channel_t channels[] = {
    {"Repeater A", 1, 0, 0x43912500, 0x43412500, CSS_NONE, CSS_NONE, 1, 0x40, 0, 1, 0, 0, 0, 0},
    {"Simplex FM", 0, 0, 0x14652000, 0x14652000, 0x0885, 0x0885, 0, 0, 0x02, 0, 0, 0, 0, 0},
    {"Air AM", 0, 0xA1, 0x11910000, 0x11910000, CSS_NONE, CSS_NONE, 0, 0, 0, 0, 0, 0, 0, 0},
    {"DCS Rpt", 0, 0, 0x14531000, 0x14471000, DCS_023N, DCS_023N, 0, 0, 0x04, 0, 0, 6, 3, 0},
    {"P25 Ch", 1, 0xA4, 0x44100000, 0x44100000, CSS_NONE, CSS_NONE, 0xA5, 0, 0, 1, 0, 0, 0, 0xA3},
    {"NXDN Ch", 1, 0xA5, 0x44200000, 0x44200000, CSS_NONE, CSS_NONE, 5, 0, 0, 2, 0, 0, 0, 0},
    {"M17 Ch", 1, 0xA6, 0x43300000, 0x43300000, CSS_NONE, CSS_NONE, 7, 0, 0, 0, 0, 0, 0, 0},
    {"YSF Ch", 1, 0xA7, 0x43500000, 0x43500000, CSS_NONE, CSS_NONE, 12, 0, 0, 0, 0, 0, 0, 0xB0},
    {"SSB Call", 0, 0xA2, 0x14430000, 0x14430000, CSS_NONE, CSS_NONE, 0, 0, 0, 0, 0, 0, 0, 0},
    {"DMR Group", 1, 0, 0x43870000, 0x43870000, CSS_NONE, CSS_NONE, 3, 0, 0, 0, 1, 0, 0, 0},
};
#define CHANNELS ((int)(sizeof(channels) / sizeof(channels[0])))

static void put_name(uint8_t *at, const char *name)
{
    memset(at, 0xFF, 16);
    memcpy(at, name, strlen(name));
}

static void put_channel(int number, const raw_channel_t *c)
{
    codeplug_channel_t r; // the 56 stored bytes have the layout of the struct

    memset(&r, 0, sizeof(r));
    put_name((uint8_t *)r.name, c->name);
    r.rx_freq = c->rx_bcd;
    r.tx_freq = c->tx_bcd;
    r.mode = c->mode;
    r.opendmr_mode = c->opendmr_mode;
    r.rx_tone = c->rx_tone;
    r.tx_tone = c->tx_tone;
    r.tx_colour = c->colour;
    r.flag2 = c->flag2;
    r.flag4 = c->flag4;
    r.contact = c->contact;
    r.rx_group_list = c->rx_group;
    r.sql = c->sql;
    r.libre_dmr_power = c->power;
    r.unused2 = c->tag;
    fw_put(ADDR_CHANNELS + ((uint32_t)(number - 1) * 56), &r, 56);
}

static void put_zone(int index, const char *name, int first, int count)
{
    uint8_t z[48];

    memset(z, 0, sizeof(z));
    put_name(z, name);
    for (int i = 0; i < count; i++) {
        z[16 + (2 * i)] = (uint8_t)(first + i);
    }
    fw_put(ADDR_ZONES + ((uint32_t)index * 48), z, sizeof(z));
}

static void put_contact(int index, const char *name, uint32_t id_bcd, uint8_t type, uint8_t ts_override)
{
    uint8_t c[24];

    memset(c, 0xFF, sizeof(c));
    put_name(c, name);
    c[16] = (uint8_t)(id_bcd >> 24); // byte swapped BCD
    c[17] = (uint8_t)(id_bcd >> 16);
    c[18] = (uint8_t)(id_bcd >> 8);
    c[19] = (uint8_t)id_bcd;
    c[20] = type;
    c[23] = ts_override;
    fw_put(ADDR_CONTACTS + ((uint32_t)(index - 1) * 24), c, sizeof(c));
}

static void build_codeplug(void)
{
    static const uint8_t bitmap[16] = {0xFF, 0x03};
    static const uint8_t zones[32] = {0x03};
    static const uint8_t group_len[1] = {3};

    fw_erase();
    for (int i = 0; i < CHANNELS; i++) {
        put_channel(i + 1, &channels[i]);
    }
    fw_put(ADDR_CHANNEL_BITMAP, bitmap, sizeof(bitmap));
    fw_put(ADDR_ZONE_IN_USE, zones, sizeof(zones));
    put_zone(0, "Local", 1, 5);
    put_zone(1, "Digital", 6, 5);
    put_contact(1, "Local 3100", 0x00003100, 0, 0x01);
    put_contact(2, "Worldwide", 0x00000091, 0, 0x01);
    fw_put(ADDR_RX_GROUP_LEN, group_len, sizeof(group_len));
    {
        uint8_t list[80];

        memset(list, 0, sizeof(list));
        put_name(list, "Group 1");
        list[16] = 1;
        list[18] = 2;
        fw_put(ADDR_RX_GROUPS, list, sizeof(list));
    }
}

/* Keys as the key driver posts them: the side keys held go with each event */

static void post(ui_event_type_t type, uint8_t key, uint8_t modifiers, bool long_press)
{
    ui_event_t ev = {.type = type, .key = key, .modifiers = modifiers, .long_press = long_press};

    (void)ui_post(&ev);
}

static uint8_t side_of(uint8_t modifiers)
{
    return (modifiers & UI_MODIFIER_SK2) ? UI_KEY_SK2 : UI_KEY_SK1;
}

static int sounds_before; // sounds played before the last key

// The melody was played for the last key (with its side keys)
static bool beeped(const int16_t *melody)
{
    for (int i = sounds_before; i < sounds; i++) {
        if (sound_history[i % 16] == melody) {
            return true;
        }
    }
    return false;
}

// A short press, with the side keys of modifiers held around it
static void tap_with(uint8_t key, uint8_t modifiers)
{
    sounds_before = sounds;
    if (modifiers) {
        post(UI_EVENT_KEY_PRESS, side_of(modifiers), modifiers, false);
    }
    post(UI_EVENT_KEY_PRESS, key, modifiers, false);
    post(UI_EVENT_KEY_RELEASE, key, modifiers, false);
    if (modifiers) {
        post(UI_EVENT_KEY_RELEASE, side_of(modifiers), 0, false);
    }
    ui_unit_run();
}

static void tap(uint8_t key)
{
    tap_with(key, 0);
}

// Held past the long press time
static void hold_with(uint8_t key, uint8_t modifiers)
{
    sounds_before = sounds;
    if (modifiers) {
        post(UI_EVENT_KEY_PRESS, side_of(modifiers), modifiers, false);
    }
    post(UI_EVENT_KEY_PRESS, key, modifiers, false);
    post(UI_EVENT_KEY_LONG, key, modifiers, false);
    post(UI_EVENT_KEY_RELEASE, key, modifiers, true);
    if (modifiers) {
        post(UI_EVENT_KEY_RELEASE, side_of(modifiers), 0, false);
    }
    ui_unit_run();
}

static void hold(uint8_t key)
{
    hold_with(key, 0);
}

static void knob(int steps)
{
    ui_event_t ev = {.type = UI_EVENT_ROTARY, .steps = (int16_t)steps};

    (void)ui_post(&ev);
    ui_unit_run();
}

static void data_event(uint16_t what)
{
    ui_event_t ev = {.type = UI_EVENT_DATA, .what = what};

    (void)ui_post(&ev);
    ui_unit_run();
}

static const uint8_t digit_keys[10] = {UI_KEY_0, UI_KEY_1, UI_KEY_2, UI_KEY_3, UI_KEY_4,
                                       UI_KEY_5, UI_KEY_6, UI_KEY_7, UI_KEY_8, UI_KEY_9};

static void type(const char *digits)
{
    for (const char *d = digits; *d; d++) {
        tap(digit_keys[*d - '0']);
    }
}

// The clock on by ms, the screen's timer events as they fall due
static void advance(uint32_t ms)
{
    uint32_t end = now_ms + ms;
    uint32_t due;

    while (ui_unit_timer_due(&due) && ((int32_t)(due - end) <= 0)) {
        if ((int32_t)(due - now_ms) > 0) {
            now_ms = due;
        }
        ui_unit_fire_timer();
    }
    now_ms = end;
}

/* Start: the codeplug, the settings, the key map and the theme as main.c has them, then the UI on a home screen */

static void (*codeplug_change)(void); // a scenario's own changes to the codeplug, made before it is read

static void start(const ui_screen_t *home)
{
    build_codeplug();
    if (codeplug_change) {
        codeplug_change();
    }
    codeplug_init();
    (void)settings_load(); // erased: the defaults
    keymap_load();         // none stored: the defaults
    theme_init();
    ui_start(home, NULL);
    ui_unit_begin();
    ui_unit_run();
}

static void start_channel(void)
{
    start(&channel_screen);
}

static const char *top_name(void)
{
    const ui_screen_t *t = ui_top_screen();

    return (t == &channel_screen) ? "channel" : (t == &vfo_screen) ? "vfo" : (t == &list_screen) ? "list" : "other";
}

static bool on(const char *name)
{
    return strcmp(top_name(), name) == 0;
}

// The LCD's pixels in rows [y0, y1), summed: changes when what it shows there does
static uint32_t lcd_rows_sum(int32_t y0, int32_t y1)
{
    uint32_t sum = 0;

    for (int32_t y = y0; y < y1; y++) {
        for (int32_t x = 0; x < 240; x++) {
            sum = (sum * 31u) + lcd_pixel(x, y);
        }
    }
    return sum;
}

/* Channel mode */

static void channel_shown(void)
{
    start_channel();
    CHECK("the channel screen is home", on("channel"));
    CHECK("the radio is tuned to channel 1 of zone Local", radio_tunes > 0 && radio_channel.rx_freq == 43912500);
    CHECK("its TX frequency is the codeplug's", radio_channel.tx_freq == 43412500);
    CHECK("its mode is DMR", radio_channel.mode == CODEPLUG_MODE_DMR);
    CHECK("its colour code is 1", codeplug_colour_code(&radio_channel) == 1);
    CHECK("its timeslot is 2 (the channel's)", (radio_channel.flag2 & 0x40) != 0);
    CHECK("the name is shown", shown_find("Repeater A") != NULL);
    CHECK("the zone and position are shown", shown_contains("Local") && shown_contains("1/5"));
    CHECK("the RX frequency is shown", shown_joined("439.12500"));
    CHECK("the TG is the channel's contact", shown_contains("Local 3100"));
    CHECK("TS and CC in the bottom bar", shown_contains("TS2") && shown_contains("CC1"));
    CHECK("the LCD was sent the frame", frames > 0 && lcd_pixels > 0);
    CHECK("the LCD shows the background outside the texts", lcd_pixel(2, 240) == theme_colour(THEME_COLOUR_BACKGROUND));
    uint32_t before = lcd_rows_sum(71, 100);
    tap(UI_KEY_UP);
    CHECK("another channel: the name's rows on the LCD change", lcd_rows_sum(71, 100) != before);
}

// The radio on the channel of the codeplug with that number (its frequencies and mode)
static bool tuned_to(int number)
{
    codeplug_channel_t c;

    return codeplug_get_channel(number, &c) && (radio_channel.rx_freq == c.rx_freq) &&
           (radio_channel.mode == c.mode) && (channel_screen_channel == number);
}

// UP until that channel of the zone shown
static void go_to(int number)
{
    for (int i = 0; (i < 12) && !tuned_to(number); i++) {
        tap(UI_KEY_UP);
    }
}

// Manual 3: "Go to channel N of the zone: type the number, then the menu key (back key cancels)"
static void channel_number(void)
{
    start_channel();
    type("3");
    CHECK("the number typed is shown in place of the name", shown_find("-> 3") != NULL);
    CHECK("typing alone doesn't change the channel", tuned_to(1));
    tap(UI_KEY_GREEN);
    CHECK("the menu key goes to channel 3 of the zone", tuned_to(3) && shown_find("Air AM"));
    CHECK("3/5 is shown", shown_contains("3/5"));
    CHECK("not the main menu", on("channel"));

    type("9");
    CHECK("9 is not in a zone of 5: error beep", last_sound == SOUND_ERROR);
    CHECK("and nothing is typed", channel_screen_typed() == 0 && !shown_contains("->"));
    type("12");
    CHECK("12 is not in a zone of 5: error beep", last_sound == SOUND_ERROR && channel_screen_typed() == 0);
    type("0");
    CHECK("0 is no channel: error beep", last_sound == SOUND_ERROR && channel_screen_typed() == 0);
    tap(UI_KEY_GREEN);
    CHECK("the menu key without a number: the main menu", on("list") && tuned_to(3));
    tap(UI_KEY_RED);

    type("5");
    CHECK("5 is typed", channel_screen_typed() == 5);
    tap(UI_KEY_RED);
    CHECK("the back key cancels the number", channel_screen_typed() == 0 && !shown_contains("->"));
    CHECK("and stays on channel 3 of the channel screen", on("channel") && tuned_to(3));
    tap(UI_KEY_GREEN);
    CHECK("the menu key after the cancel: the main menu, not channel 5", on("list") && tuned_to(3));
    tap(UI_KEY_RED);
    type("5");
    tap_with(UI_KEY_1, UI_MODIFIER_SK2);
    CHECK("SK2 + a digit is not part of the number", channel_screen_typed() == 5);
    tap(UI_KEY_GREEN);
    CHECK("the menu key goes to channel 5", tuned_to(5) && shown_find("P25 Ch"));
}

// Manual 3: UP / DOWN or the knob change channel; the lists wrap at the ends (manual 2)
static void channel_up_down(void)
{
    start_channel();
    tap(UI_KEY_DOWN);
    CHECK("DOWN on the first channel wraps to the last of the zone", tuned_to(5) && shown_contains("5/5"));
    tap(UI_KEY_UP);
    CHECK("UP on the last wraps to the first", tuned_to(1) && shown_find("Repeater A"));
    tap(UI_KEY_UP);
    CHECK("UP: the next channel", tuned_to(2) && shown_find("Simplex FM") && shown_contains("2/5"));
    knob(2);
    CHECK("the knob two steps on", tuned_to(4) && shown_find("DCS Rpt"));
    knob(-4);
    CHECK("the knob four steps back, round the start", tuned_to(5));
    post(UI_EVENT_KEY_PRESS, UI_KEY_UP, 0, false);
    post(UI_EVENT_KEY_REPEAT, UI_KEY_UP, 0, false);
    post(UI_EVENT_KEY_REPEAT, UI_KEY_UP, 0, false);
    post(UI_EVENT_KEY_RELEASE, UI_KEY_UP, 0, false);
    ui_unit_run();
    CHECK("UP held repeats", tuned_to(3));
}

// Manual 3: SK2 + UP / DOWN change zone; the zone is kept in the settings
static void channel_zone(void)
{
    start_channel();
    tap(UI_KEY_UP); // channel 2 of Local
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    CHECK("SK2 + UP: the next zone, Digital, on its first channel", tuned_to(6) && shown_contains("Digital  1/5"));
    CHECK("the zone is in the settings", settings.current_zone == 1);
    CHECK("SK2 + UP is not the channel's UP", channel_screen_zone == 1);
    tap(UI_KEY_UP);
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    CHECK("the last zone is All channels: the channels in use, no zone name", shown_contains("1/10") &&
                                                                                !shown_contains("Digital"));
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    CHECK("round to the first zone, on the channel it was left on", tuned_to(2) && shown_contains("Local  2/5"));
    tap_with(UI_KEY_DOWN, UI_MODIFIER_SK2);
    tap_with(UI_KEY_DOWN, UI_MODIFIER_SK2);
    CHECK("SK2 + DOWN twice: Digital, on its channel left", tuned_to(7) && shown_contains("Digital  2/5"));

    // The positions are written at power off and read again at the start
    fw_power_off();
    (void)settings_save_if_changed();
    codeplug_init();
    CHECK("Local's position after power off", codeplug_get_last_used_channel(0) == 1);
    CHECK("Digital's position after power off", codeplug_get_last_used_channel(1) == 1);
    settings.current_zone = 0;
    CHECK("the zone saved in the settings", settings_load() && settings.current_zone == 1);
}

// A zone's last used position past its end (the zone shortened by the CPS): its first channel
static void channel_zone_last_past_end(void)
{
    build_codeplug();
    codeplug_init();
    (void)settings_load();
    keymap_load();
    theme_init();
    codeplug_set_last_used_channel(0, 5); // Local has 5 channels: positions 0 to 4
    ui_start(&channel_screen, NULL);
    ui_unit_begin();
    ui_unit_run();
    CHECK("the first channel of Local", tuned_to(1) && shown_contains("Local  1/5"));
}

static void check_applied(int number, const char *what)
{
    codeplug_channel_t c;

    (void)codeplug_get_channel(number, &c);
    CHECK(what, tuned_to(number) && (radio_channel.tx_freq == c.tx_freq) && (radio_channel.rx_tone == c.rx_tone) &&
                    (radio_channel.tx_tone == c.tx_tone) && (radio_channel.flag4 == c.flag4) &&
                    (radio_channel.sql == c.sql));
}

// What the radio gets and the screen shows for each mode, from the CPS image
static void channel_modes(void)
{
    char row[80];

    start_channel();
    tap(UI_KEY_UP);
    check_applied(2, "FM: the channel as in the codeplug");
    CHECK("FM: 146.52 MHz and the CTCSS tone 88.5 Hz both ways", radio_channel.rx_freq == 14652000 &&
                                                                    radio_channel.rx_tone == 885 &&
                                                                    radio_channel.tx_tone == 885);
    CHECK("FM: the tone shown", shown_find("88.5Hz") != NULL);
    CHECK("FM: 25 kHz shown", shown_find("25K") != NULL && shown_find("FM") != NULL);
    // #480: a band's default squelch 11 (50 %)
    CHECK("FM: the band's default squelch, 11 (50 %), shown", shown_find("50%") != NULL);
    tap(UI_KEY_UP);
    check_applied(3, "AM: the channel as in the codeplug");
    CHECK("AM in the aviation band: receive only", shown_find("AM") && shown_find(text(TEXT_RX_ONLY)));
    tap(UI_KEY_UP);
    check_applied(4, "DCS: the channel as in the codeplug");
    CHECK("DCS: D023N both ways, its own squelch 6 (25 %)", radio_channel.rx_tone == DCS_023N &&
                                                               shown_find("D023N") && shown_find("25%"));
    CHECK("Rx only channel: no TX frequency", shown_find("--") != NULL);
    // va3bpf/OpenDMR#365: a channel set Rx Only shows that where its power would be, as the VFO screen does
    CHECK("Rx only channel: Rx Only shown, not its power; its own power byte 3 still the radio's",
          shown_find(text(TEXT_RX_ONLY)) && !shown_find("1W") && radio_channel.libre_dmr_power == 3);
    tap(UI_KEY_UP);
    check_applied(5, "P25: the channel as in the codeplug");
    CHECK("P25: its NAC 3A5 and the mode", codeplug_p25_nac(&radio_channel) == 0x3A5 && shown_find("P25") &&
                                               shown_contains("3A5"));
    p25_control = true;
    data_event(UI_DATA_SIGNAL);
    CHECK("P25: CC when the control channel is heard", shown_contains("CC  "));
    CHECK("P25: the contact's TG", shown_find("Local 3100") && shown_find("TG 3100"));

    tap_with(UI_KEY_UP, UI_MODIFIER_SK2); // Digital
    check_applied(6, "NXDN: the channel as in the codeplug");
    CHECK("NXDN: RAN 5, 6.25K, the contact", shown_find("RAN 5") && shown_find("6.25K") &&
                                                  shown_find("Worldwide"));
    tap(UI_KEY_UP);
    check_applied(7, "M17: the channel as in the codeplug");
    CHECK("M17: CAN 7 to ALL", shown_find("CAN 7") && shown_find(text(TEXT_ALL)) && m17_can_set == 7);
    tap(UI_KEY_UP);
    check_applied(8, "YSF: the channel as in the codeplug");
    CHECK("YSF: DG-ID 12", shown_find("DG-ID 12") && ysf_dgid_set == 12);
    tap(UI_KEY_UP);
    check_applied(9, "USB: the channel as in the codeplug");
    CHECK("USB: 3K, receive only", shown_find("USB") && shown_find("3K") && shown_find(text(TEXT_RX_ONLY)));
    tap(UI_KEY_UP);
    check_applied(10, "DMR with an RX group list: the channel as in the codeplug");
    CHECK("DMR: TS1 (the channel's), CC3", (radio_channel.flag2 & 0x40) == 0 && shown_find("TS1  CC3"));
    CHECK("DMR: the RX group list's first TG", shown_find("Local 3100") && dmr_tx_id == 3100);
    // the name's row: under the zone line, over the RX card, nothing else on it
    const shown_t *name = shown_find("DMR Group");
    const shown_t *zone = shown_find("Digital  5/5");
    const shown_t *rx = shown_find(text(TEXT_UI_RX));

    shown_row(name ? name->y : -1, row, sizeof(row));
    CHECK("the name on its row", name && zone && rx && (zone->y < name->y) && (name->y < rx->y) &&
                                     (strcmp(row, "DMR Group") == 0));
}

// Manual 1: "What the keys change on a channel is for now ... nothing is written into the codeplug"
static void channel_for_now(void)
{
    int writes;

    start_channel();
    writes = fw_writes;
    tap(UI_KEY_UP); // Simplex FM, squelch 50 % (#480: the band's default)
    tap(UI_KEY_RIGHT);
    CHECK("RIGHT on FM: squelch up to 55 %", shown_find("55%") && radio_channel.sql == 12);
    tap(UI_KEY_LEFT);
    tap(UI_KEY_LEFT);
    CHECK("LEFT twice: 45 %", shown_find("45%") && radio_channel.sql == 10);
    tap(UI_KEY_STAR);
    CHECK("* on FM: 12.5 kHz", shown_find("12.5K") && !(radio_channel.flag4 & 0x02));
    tap_with(UI_KEY_RIGHT, UI_MODIFIER_SK2);
    CHECK("SK2 + RIGHT: power up from 3W to 4W", shown_find("4W") && radio_channel.libre_dmr_power == 6);
    tap_with(UI_KEY_LEFT, UI_MODIFIER_SK2);
    tap_with(UI_KEY_LEFT, UI_MODIFIER_SK2);
    CHECK("SK2 + LEFT twice: 2W", shown_find("2W") && radio_channel.libre_dmr_power == 4);
    hold_with(UI_KEY_RIGHT, UI_MODIFIER_SK2);
    CHECK("SK2 + RIGHT held: the user power", shown_find("+W-") && radio_channel.libre_dmr_power == 10);
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    CHECK("SK1 + *: FM to AM", radio_channel.mode == CODEPLUG_MODE_AM && shown_find("AM"));
    tap(UI_KEY_DOWN);
    tap(UI_KEY_UP);
    check_applied(2, "another channel and back: the channel's own squelch, bandwidth, power and mode");
    CHECK("50 % and 25K again", shown_find("50%") && shown_find("25K") && shown_find("FM") && shown_find("3W"));

    tap(UI_KEY_DOWN); // Repeater A: DMR TS2
    tap(UI_KEY_STAR);
    CHECK("* on DMR: TS1", (radio_channel.flag2 & 0x40) == 0 && shown_find("TS1  CC1"));
    tap(UI_KEY_STAR);
    CHECK("* again: TS2", (radio_channel.flag2 & 0x40) != 0 && shown_find("TS2  CC1"));
    tap(UI_KEY_STAR);
    hold(UI_KEY_STAR);
    CHECK("* held: the channel's own timeslot again", (radio_channel.flag2 & 0x40) != 0);
    tap(UI_KEY_STAR);
    tap(UI_KEY_UP);
    tap(UI_KEY_DOWN);
    CHECK("another channel and back: the channel's TS2", (radio_channel.flag2 & 0x40) != 0);
    tap(UI_KEY_STAR);
    tap(UI_KEY_RED); // the VFO
    tap(UI_KEY_RED); // back
    CHECK("the VFO and back: the channel's TS2", on("channel") && (radio_channel.flag2 & 0x40) != 0);
    CHECK("nothing was written into the codeplug", fw_writes == writes);
}

// Manual 1 and 4: the back key goes to the VFO, there back to the channel; the home mode is kept in the settings
static void channel_vfo_toggle(void)
{
    start_channel();
    tap(UI_KEY_UP);
    tap(UI_KEY_RED);
    CHECK("back key: the VFO", on("vfo") && shown_find("VFO A"));
    CHECK("the radio on VFO A", radio_channel.rx_freq == vfo_screen_vfo(0)->rx_freq && vfo_screen_is_home());
    CHECK("VFO home in the settings", settings.initial_menu_number == VFO_SCREEN_MENU_VFO);
    tap(UI_KEY_RED);
    CHECK("back key again: the channel screen, the same channel", on("channel") && tuned_to(2));
    CHECK("channel home in the settings", settings.initial_menu_number == VFO_SCREEN_MENU_CHANNEL &&
                                              !vfo_screen_is_home());
}

// Manual 1 and 3 (#521): the menu key opens the main menu, held the channel grid; SK2 + menu key the channel details
static void channel_menus(void)
{
    char row[80];

    start_channel();
    tap(UI_KEY_GREEN);
    CHECK("menu key: the main menu", on("list") && shown_find("Menu") && shown_find("Zone"));
    CHECK("the radio stays on the channel under the menu", tuned_to(1));
    CHECK("the list's position", shown_contains("1/2"));
    tap(UI_KEY_DOWN);
    CHECK("DOWN in the menu: its second row", shown_contains("2/2"));
    shown_row(shown_find("RSSI") ? shown_find("RSSI")->y : -1, row, sizeof(row));
    CHECK("RSSI on its row", strstr(row, "RSSI") != NULL);
    tap(UI_KEY_DOWN);
    CHECK("DOWN on the last row wraps to the first (manual 2)", shown_contains("1/2"));
    tap(UI_KEY_UP);
    CHECK("UP on the first wraps to the last", shown_contains("2/2"));
    knob(-1);
    tap(UI_KEY_GREEN);
    CHECK("the menu key opens the row's page", !on("list") && !on("channel"));
    tap(UI_KEY_RED);
    CHECK("back: the menu", on("list"));
    tap(UI_KEY_RED);
    CHECK("back key: home again", on("channel") && shown_find("Repeater A"));
    tap(UI_KEY_GREEN);
    tap(UI_KEY_GREEN);
    hold(UI_KEY_RED);
    CHECK("back key held on a page: home", on("channel"));
    tap_with(UI_KEY_GREEN, UI_MODIFIER_SK2);
    CHECK("SK2 + menu key: the channel details", entered_screen == &channel_details_screen);
    tap(UI_KEY_RED);
    CHECK("back from them: the channel screen", on("channel"));
    hold(UI_KEY_RED);
    CHECK("back key held on the channel screen: still there", on("channel"));
}

static int notice_actions;

static void notice_action(void)
{
    notice_actions++;
}

// A notice over the channel screen: the next key only closes it (ui.h); the left key does its action
static void channel_notice(void)
{
    start_channel();
    (void)ui_notify(TEXT_ZONE, TEXT_COUNT, UI_NOTICE_INFO, 2000);
    ui_unit_run();
    CHECK("the notice shown over the channel", shown_find("Zone") && shown_find("Repeater A"));
    tap(UI_KEY_UP);
    CHECK("UP only closed it", tuned_to(1) && !shown_find("Zone"));
    tap(UI_KEY_UP);
    CHECK("then UP works", tuned_to(2));
    ui_set_notice_action(UI_NOTICE_MAIL, notice_action, TEXT_RSSI);
    (void)ui_notify_text(TEXT_ZONE, "VA3XYZ", UI_NOTICE_MAIL, 2000);
    ui_unit_run();
    CHECK("its own text and the action on the left soft key", shown_contains("VA3XYZ") && shown_find("RSSI"));
    tap(UI_KEY_GREEN);
    CHECK("the left key: its action, not the main menu", notice_actions == 1 && on("channel"));
    (void)ui_notify(TEXT_ZONE, TEXT_COUNT, UI_NOTICE_OK, 2000);
    knob(1);
    CHECK("the knob only closes it", tuned_to(2) && !shown_find("Zone"));
    (void)ui_notify(TEXT_ZONE, TEXT_COUNT, UI_NOTICE_TX, 2000);
    post(UI_EVENT_KEY_PRESS, UI_KEY_PTT, 0, false);
    ui_unit_run();
    CHECK("the PTT closes it and transmits", tx_opens == 1);
}

static void channel_ptt(void)
{
    start_channel();
    post(UI_EVENT_KEY_PRESS, UI_KEY_PTT, 0, false);
    post(UI_EVENT_KEY_RELEASE, UI_KEY_PTT, 0, false);
    ui_unit_run();
    CHECK("PTT: transmit with the zone line and the name", tx_opens == 1 && strcmp(tx_label, "Local  1/5") == 0 &&
                                                               strcmp(tx_title, "Repeater A") == 0);
    CHECK("on the channel the radio has", tx_channel.tx_freq == 43412500 && (tx_channel.flag2 & 0x40));
}

// The shortcuts of manual 1 on the channel screen
static void channel_shortcuts(void)
{
    start_channel();
    tap(UI_KEY_HASH);
    CHECK("# on DMR: the TG / private call entry", entered_screen == &number_entry_screen &&
                                                      entered_arg == NUMBER_ENTRY_TX_TARGET);
    tap(UI_KEY_RED);
    CHECK("back from it: the channel screen", on("channel"));
    tap_with(UI_KEY_HASH, UI_MODIFIER_SK2);
    CHECK("SK2 + # on DMR: the contact list", contact_list_opens == 1 && !contact_list_dtmf);
    hold(UI_KEY_HASH);
    CHECK("# held: reverse repeater, RX and TX swapped", radio_channel.rx_freq == 43412500 &&
                                                            radio_channel.tx_freq == 43912500);
    CHECK("REV on the right, TS and CC beside it", shown_find(text(TEXT_UI_REVERSED)) && shown_find("TS2  CC1"));
    hold(UI_KEY_HASH);
    CHECK("# held again: not reversed", radio_channel.rx_freq == 43912500 && !shown_find(text(TEXT_UI_REVERSED)));
    hold(UI_KEY_HASH);
    tap(UI_KEY_UP);
    CHECK("another channel: not reversed", radio_channel.rx_freq == 14652000 && radio_channel.tx_freq == 14652000);
    tap(UI_KEY_HASH);
    CHECK("# on FM: DTMF entry", entered_screen == &number_entry_screen && entered_arg == NUMBER_ENTRY_DTMF);
    tap(UI_KEY_RED);
    tap_with(UI_KEY_HASH, UI_MODIFIER_SK2);
    CHECK("SK2 + # on FM: the DTMF contacts", contact_list_opens == 2 && contact_list_dtmf);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP); // DCS Rpt: Rx only, so reversed has a TX frequency of the RX one
    hold(UI_KEY_HASH);
    CHECK("FM reversed: REV on the right", shown_find(text(TEXT_UI_REVERSED)) && radio_channel.rx_freq == 14471000);
    tap(UI_KEY_SK1);
    CHECK("SK1 alone: the FM radio", entered_screen == &fm_radio_screen);
    tap(UI_KEY_RED);
    tap_with(UI_KEY_1, UI_MODIFIER_SK1);
    CHECK("SK1 + 1: APRS on / off", aprs_toggles == 1);
    tap_with(UI_KEY_3, UI_MODIFIER_SK1);
    CHECK("SK1 + 3: a beacon now", aprs_sends == 1);
    tap_with(UI_KEY_HASH, UI_MODIFIER_SK1);
    CHECK("SK1 + #: the keypad lock", lock_calls == 1 && keypad_locked);
    data_event(UI_DATA_AUTOLOCK);
    CHECK("locked already: the auto lock does nothing more", lock_calls == 1 && auto_lock_calls == 0);
    keypad_locked = false;
    data_event(UI_DATA_AUTOLOCK);
    CHECK("the auto lock locks the keypad", lock_calls == 2 && auto_lock_calls == 1);
    dual_watch_on = true;
    data_event(UI_DATA_DUAL_WATCH);
    CHECK("dual watch back after a scan: shown", dual_watch_shows >= 2);
}

// YSF: # changes the DG-ID for now; # twice quickly a room command (manual 4, YSF)
static void channel_ysf(void)
{
    start_channel();
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP); // YSF Ch
    tap(UI_KEY_HASH);
    CHECK("# waits for a second one", dgid_opens == 0);
    advance(500);
    CHECK("then the DG-ID entry", dgid_opens == 1 && dgid_set != NULL);
    dgid_set(42);
    data_event(UI_DATA_SIGNAL);
    CHECK("the DG-ID set: on the channel and shown", shown_find("DG-ID 42") && ysf_dgid_set == 42);
    tap(UI_KEY_HASH);
    advance(100);
    tap(UI_KEY_HASH);
    CHECK("# twice: the room command entry", entered_screen == &number_entry_screen &&
                                                 entered_arg == NUMBER_ENTRY_YSF_ROOM);
    tap(UI_KEY_RED);
    tap(UI_KEY_HASH);
    tap(UI_KEY_UP);
    advance(500);
    CHECK("another key after #: no DG-ID entry", dgid_opens == 1);
    tap(UI_KEY_DOWN);
    CHECK("another channel and back: its own DG-ID 12", shown_find("DG-ID 12") && ysf_dgid_set == 12);
}

// RIGHT / LEFT on DMR: the TG through the RX group list, for now (manual 1)
static void channel_talk_groups(void)
{
    start_channel();
    tap(UI_KEY_RIGHT);
    CHECK("RIGHT on a channel without a group list: its contact still", shown_find("Local 3100") &&
                                                                          dmr_tx_id == 3100);
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2); // All channels
    tap(UI_KEY_DOWN);                     // channel 10, DMR Group
    CHECK("channel 10 in All channels", tuned_to(10) && shown_contains("10/10"));
    tap(UI_KEY_RIGHT);
    CHECK("RIGHT: the group list's next TG", shown_find("Worldwide") && dmr_tx_id == 91);
    tap(UI_KEY_RIGHT);
    CHECK("RIGHT: round to the first", shown_find("Local 3100") && dmr_tx_id == 3100 && last_sound == SOUND_KEY_FIRST_ITEM);
    tap(UI_KEY_LEFT);
    CHECK("LEFT: back round to the last", shown_find("Worldwide") && dmr_tx_id == 91);
    tap(UI_KEY_UP);
    tap(UI_KEY_DOWN);
    CHECK("another channel and back: the first TG again", shown_find("Local 3100") && dmr_tx_id == 3100);
}

// A call heard: the caller panel; SK2 calls back its TG on its timeslot (manual 1)
static void channel_calls(void)
{
    start_channel();
    dmr_call_on = true;
    dmr_call_now.source = 2345678;
    dmr_call_now.tg_or_pc = 91;
    dmr_call_now.timeslot = 0;
    data_event(UI_DATA_SIGNAL);
    CHECK("DMR call: the caller panel with the channel name", qso_draws > 0 && strcmp(qso_name, "Repeater A") == 0);
    tap(UI_KEY_SK2);
    CHECK("SK2: transmit to TG 91 on TS1", dmr_tx_id == 91 && (radio_channel.flag2 & 0x40) == 0 &&
                                               last_sound == SOUND_ACK);
    tap(UI_KEY_SK2);
    CHECK("SK2 again: already so, a key beep", last_sound == SOUND_KEY && dmr_tx_id == 91);
    dmr_call_now.tg_or_pc = (3UL << 24) | 1234567;
    tap(UI_KEY_SK2);
    CHECK("a private call: call the caller back", dmr_tx_id == ((3UL << 24) | 2345678));
    dmr_call_on = false;
    tap(UI_KEY_UP);
    tap(UI_KEY_DOWN);
    CHECK("another channel and back: the channel's TG and TS2", dmr_tx_id == 3100 && (radio_channel.flag2 & 0x40));
    tap(UI_KEY_UP);
    dmr_call_on = true;
    tap(UI_KEY_SK2);
    CHECK("SK2 on FM: nothing to call back", dmr_tx_id == 3100);
    dmr_call_on = false;

    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP); // P25
    qso_draws = 0;
    p25_call_on = true;
    p25_call_now.src = 100;
    p25_call_now.src_known = true;
    data_event(UI_DATA_SIGNAL);
    CHECK("P25 call: the caller panel", qso_draws == 1 && strcmp(qso_name, "P25 Ch") == 0);
    p25_call_on = false;
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2); // NXDN
    nxdn_call_on = true;
    nxdn_call_now.src = 200;
    data_event(UI_DATA_SIGNAL);
    CHECK("NXDN call: the caller panel", strcmp(qso_name, "NXDN Ch") == 0);
    nxdn_call_on = false;
    tap(UI_KEY_UP);
    m17_call_on = true;
    strcpy(m17_call_now.src, "N0CALL");
    data_event(UI_DATA_SIGNAL);
    CHECK("M17 call: the caller panel", strcmp(qso_name, "M17 Ch") == 0);
    m17_call_on = false;
    tap(UI_KEY_UP);
    ysf_call_on = true;
    data_event(UI_DATA_SIGNAL);
    CHECK("YSF call: the caller panel", strcmp(qso_name, "YSF Ch") == 0);
    ysf_call_on = false;
}

// The last callers under a DMR channel, of its protocol; the display options hide rows (manual 11)
static void channel_recent(void)
{
    start_channel();
    last_heard_add(2345678, 91, 1, "VA3XYZ");
    last_heard_add(3456789, (3UL << 24) | 1234567, 0, "VE3ABC");
    last_heard_add(4567890, 10200, LAST_HEARD_TS_UNKNOWN, "P25CALL");
    data_event(UI_DATA_LAST_HEARD);
    CHECK("a DMR channel shows its last DMR callers", shown_contains("Va3xyz") || shown_contains("VA3XYZ"));
    CHECK("with their TG or PC", shown_find("TG 91") && shown_find(text(TEXT_PC)));
    CHECK("not the P25 one", !shown_contains("P25CALL") && !shown_contains("P25call"));
    tap(UI_KEY_UP);
    CHECK("an FM channel shows none", !shown_find("TG 91"));
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP); // P25
    CHECK("a P25 channel: the P25 caller", shown_find("TG 10200") && !shown_find("TG 91"));
    tap(UI_KEY_UP);
    CHECK("Repeater A: its callers and frequencies", shown_find("TG 91") && shown_joined("439.12500"));
    extra_options = EXTRA_OPTION_HIDE_RECENT_CALLERS | EXTRA_OPTION_HIDE_FREQUENCY;
    data_event(UI_DATA_SIGNAL);
    CHECK("hidden: no callers, no frequencies", !shown_find("TG 91") && !shown_joined("439.12500"));
    CHECK("the name still", shown_find("Repeater A") != NULL);
}

// Dist sort (the channel grid): the zone's channels by distance from the settings' location, those without one
// after them in their order. Channel 4 at 45.5 N 75 W, channel 2 at 46 N 75 W; the settings at 45 N 75 W.
static void put_location(int number, int lat_degrees, int lat_ten_thousandths, int lon_degrees)
{
    codeplug_channel_t c;
    uint32_t lat = ((uint32_t)lat_degrees << 15) | (uint32_t)lat_ten_thousandths; // fixed24: sign 23, degrees 22:15
    uint32_t lon = 0x800000UL | ((uint32_t)lon_degrees << 15);                     // west: negative

    (void)codeplug_get_channel(number, &c);
    c.libre_dmr_flag1 |= 0x08; // use location
    c.location_lat0 = (uint8_t)lat;
    c.location_lat1 = (uint8_t)(lat >> 8);
    c.location_lat2 = (uint8_t)(lat >> 16);
    c.location_lon0 = (uint8_t)lon;
    c.location_lon1 = (uint8_t)(lon >> 8);
    c.location_lon2 = (uint8_t)(lon >> 16);
    (void)codeplug_write_channel(number, &c);
}

static void start_sorted(void)
{
    start_channel();
    put_location(4, 45, 5000, 75);
    put_location(2, 46, 0, 75);
    settings.location_lat = (45UL << 23);
    settings.location_lon = 0x80000000UL | (75UL << 23);
    settings.bitfield_options |= (1UL << 20); // BIT_SORT_CHANNEL_DISTANCE, set by the grid
    tap(UI_KEY_RED);
    tap(UI_KEY_RED); // back on the channel screen: the zone read again, sorted
}

static void channel_distance(void)
{
    start_sorted();
    CHECK("sorted: 4, 2, then 1, 3, 5: channel 1 is third", tuned_to(1) && shown_contains("3/5"));
    tap(UI_KEY_DOWN);
    CHECK("before it the further one, channel 2", tuned_to(2) && shown_contains("2/5"));
    tap(UI_KEY_DOWN);
    CHECK("first the nearest, channel 4", tuned_to(4) && shown_contains("1/5"));
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    CHECK("after channel 1 the ones without a place, in order", tuned_to(3));
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN); // channel 2: second in both orders
    settings.bitfield_options &= ~(1UL << 20);
    tap(UI_KEY_RED);
    tap(UI_KEY_RED);
    CHECK("sort off: the zone's order again", tuned_to(2) && shown_contains("2/5"));
    tap(UI_KEY_UP);
    CHECK("channel 3 after 2", tuned_to(3));
}

// The zone left and come back to (or power off and on), or the sort turned off: on the channel it was left on
static void channel_sorted_return(void)
{
    start_sorted();
    tap(UI_KEY_UP); // channel 3, fourth in the sorted zone
    CHECK("on channel 3", tuned_to(3) && shown_contains("4/5"));
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    tap_with(UI_KEY_DOWN, UI_MODIFIER_SK2);
    CHECK("another zone and back: channel 3 again", tuned_to(3));
    for (int i = 0; (i < 5) && !tuned_to(3); i++) {
        tap(UI_KEY_UP); // channel 3 again, whatever the zone change did
    }
    settings.bitfield_options &= ~(1UL << 20);
    tap(UI_KEY_RED);
    tap(UI_KEY_RED);
    CHECK("sort off: still channel 3", tuned_to(3) && shown_contains("3/5"));
}

// Manual 7: SK1 + UP scans the zone; a signal pauses it; * skips the channel (held: for good); UP / DOWN pause it, again
// go on that way, the knob goes on (#382); RED or another key stops it
static void channel_scan(void)
{
    codeplug_channel_t c;

    build_codeplug();
    start_channel();
    (void)codeplug_get_channel(3, &c);
    c.flag4 |= 0x20; // zone skip
    (void)codeplug_write_channel(3, &c);
    tap_with(UI_KEY_UP, UI_MODIFIER_SK1);
    CHECK("SK1 + UP: scanning", radio_scanning && channel_screen_scanning() == 1);
    advance(60);
    CHECK("the next channel", tuned_to(2));
    advance(40);
    CHECK("channel 3 skipped (zone skip): 4", tuned_to(4));
    advance(40);
    advance(40);
    CHECK("round the zone to 1", tuned_to(5) || tuned_to(1));
    while (!tuned_to(2)) {
        advance(10);
    }
    radio_carrier = true;
    advance(40);
    CHECK("a signal on channel 2: paused there", tuned_to(2) && channel_screen_scanning() == 2);
    tap(UI_KEY_STAR);
    CHECK("* on it: skipped for this scan", last_sound == SOUND_KEY || last_sound == SOUND_KEY_FIRST_ITEM);
    radio_carrier = false;
    advance(100);
    CHECK("the scan goes on without it", !tuned_to(2) && radio_scanning);
    CHECK("how many are left out, shown", shown_contains(text(TEXT_SCAN_SKIPPED)));
    for (int i = 0; (i < 50) && !tuned_to(4); i++) {
        advance(10);
    }
    radio_carrier = true;
    advance(40);
    CHECK("paused on channel 4", tuned_to(4) && channel_screen_scanning() == 2);
    post(UI_EVENT_KEY_PRESS, UI_KEY_STAR, 0, false);
    post(UI_EVENT_KEY_LONG, UI_KEY_STAR, 0, false);
    post(UI_EVENT_KEY_RELEASE, UI_KEY_STAR, 0, true);
    ui_unit_run();
    CHECK("* held: channel 4 skipped for good (written)", codeplug_get_channel(4, &c) && (c.flag4 & 0x20) &&
                                                             last_sound != SOUND_ERROR);
    radio_carrier = false;
    advance(100);

    // Only channel 1 and 5 left. UP / DOWN pause it there (#382), held; again: on that way at once
    tap(UI_KEY_DOWN);
    int held = tuned_to(1) ? 1 : 5;
    CHECK("DOWN: paused there", radio_scanning && channel_screen_scanning() == 2 && (tuned_to(1) || tuned_to(5)));
    CHECK("the card: paused", shown_find(text(TEXT_SCAN_PAUSED)) && shown_find(text(TEXT_SCAN_HINT_SIGNAL)));
    advance(2000);
    CHECK("held: it stays", tuned_to(held) && channel_screen_scanning() == 2);
    tap(UI_KEY_DOWN);
    advance(SCAN_TICK_MS);
    CHECK("DOWN again: on at once", radio_scanning && tuned_to(6 - held) && channel_screen_scanning() == 1);
    // no hint line here: this P25 channel's chips take two lines, and the card only one (#551)
    CHECK("the card: scanning", shown_find(text(TEXT_SCAN_SCANNING)));
    knob(1);
    advance(SCAN_TICK_MS);
    CHECK("the knob: on to the next, still scanning", radio_scanning && tuned_to(held));
    tap(UI_KEY_RED);
    CHECK("RED stops the scan", !radio_scanning && channel_screen_scanning() == 0);
    CHECK("the card gone", !shown_find(text(TEXT_SCAN_SCANNING)) && !shown_find(text(TEXT_SCAN_PAUSED)));
    tap(UI_KEY_DOWN);
    CHECK("then the key works again", channel_screen_scanning() == 0 && on("channel") && tuned_to(held == 1 ? 5 : 4));

    // SK1 + DOWN scans down from where it is
    tap_with(UI_KEY_DOWN, UI_MODIFIER_SK1);
    CHECK("SK1 + DOWN: scanning", radio_scanning);
    tap(UI_KEY_PTT);
    CHECK("PTT stops the scan and transmits", !radio_scanning && tx_opens == 1);

    // Stop mode: stopped on a signal, its card kept; UP / DOWN or the knob scan again that way, another key takes the
    // card away and does its own. Channel 4 (FM) scanned again: the others left are digital, the carrier no signal there
    (void)codeplug_get_channel(4, &c);
    c.flag4 &= (uint8_t)~0x20;
    (void)codeplug_write_channel(4, &c);
    settings.scan_mode_pause = 2; // Stop
    radio_carrier = radio_audio = true;
    tap_with(UI_KEY_UP, UI_MODIFIER_SK1);
    for (int i = 0; (i < 300) && radio_scanning; i++) {
        advance(10);
    }
    CHECK("Stop mode: stopped on the signal", !radio_scanning && channel_screen_scanning() == 0 && tuned_to(4));
    CHECK("its card kept: stopped", shown_find(text(TEXT_SCAN_STOPPED)) && shown_find(text(TEXT_SCAN_HINT_STOPPED)));
    radio_carrier = radio_audio = false; // the call over (with it still on: channel_scan_stop_again)
    tap(UI_KEY_UP);
    CHECK("UP: scanning again", radio_scanning && shown_find(text(TEXT_SCAN_SCANNING)));
    for (int i = 0; (i < 50) && tuned_to(4); i++) {
        advance(10);
    }
    CHECK("UP: on up from channel 4", tuned_to(5));
    radio_carrier = radio_audio = true;
    for (int i = 0; (i < 300) && radio_scanning; i++) {
        advance(10);
    }
    CHECK("stopped again", !radio_scanning && tuned_to(4) && shown_find(text(TEXT_SCAN_STOPPED)));
    radio_carrier = radio_audio = false;
    knob(-1);
    CHECK("the knob: scanning again", radio_scanning);
    for (int i = 0; (i < 50) && tuned_to(4); i++) {
        advance(10);
    }
    CHECK("the knob down: on down from channel 4", tuned_to(1));
    radio_carrier = radio_audio = true;
    for (int i = 0; (i < 300) && radio_scanning; i++) {
        advance(10);
    }
    radio_carrier = radio_audio = false;
    CHECK("stopped a third time", !radio_scanning && tuned_to(4) && shown_find(text(TEXT_SCAN_STOPPED)));
    tap(UI_KEY_STAR);
    CHECK("another key: the card gone, not scanning", !radio_scanning && !shown_find(text(TEXT_SCAN_STOPPED)));
    tap(UI_KEY_UP);
    CHECK("then UP changes the channel", !radio_scanning && tuned_to(5));
    settings.scan_mode_pause = 0;
}

// Stop mode, the call still on where the scan stopped: UP / DOWN and the knob scan again that way (the card's keys,
// #382). The scan starts again on the channel it stopped on (scan_begin()), finds the same call and stops there again
static void stop_mode_again(bool vfo)
{
    uint32_t at;

    settings.scan_mode_pause = 2; // Stop
    radio_carrier = radio_audio = true;
    tap_with(UI_KEY_UP, UI_MODIFIER_SK1);
    for (int i = 0; (i < 300) && radio_scanning; i++) {
        advance(10);
    }
    CHECK("stopped on a call", !radio_scanning && shown_find(text(TEXT_SCAN_STOPPED)));
    at = radio_channel.rx_freq;
    tap(UI_KEY_UP);
    advance(500);
    CHECK(vfo ? "UP with the call still on: off the frequency it stopped on"
              : "UP with the call still on: off the channel it stopped on", radio_channel.rx_freq != at);
    for (int i = 0; (i < 300) && radio_scanning; i++) {
        advance(10);
    }
    at = radio_channel.rx_freq;
    knob(1);
    advance(500);
    CHECK(vfo ? "the knob with the call still on: off the frequency it stopped on"
              : "the knob with the call still on: off the channel it stopped on", radio_channel.rx_freq != at);
}

static void channel_scan_stop_again(void)
{
    start_channel();
    stop_mode_again(false);
}

// The changes for now stay while a menu is over the channel screen, and go with another channel (manual 1)
static void channel_keep_over_menus(void)
{
    start_channel();
    tap(UI_KEY_UP); // Simplex FM, squelch 50 % (#480: the band's default)
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_STAR);
    tap_with(UI_KEY_RIGHT, UI_MODIFIER_SK2);
    tap(UI_KEY_GREEN);
    CHECK("the main menu over it", on("list"));
    CHECK("the radio keeps the changes under the menu", radio_channel.sql == 12 && radio_channel.libre_dmr_power == 6);
    tap(UI_KEY_RED);
    CHECK("back: squelch, bandwidth and power as changed", shown_find("55%") && shown_find("12.5K") &&
                                                             shown_find("4W") && radio_channel.sql == 12);
    channel_screen_forget_power(); // Power To All
    tap(UI_KEY_GREEN);
    tap(UI_KEY_RED);
    CHECK("the power forgotten, the squelch kept", shown_find("3W") && shown_find("55%"));
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    tap(UI_KEY_GREEN);
    tap(UI_KEY_RED);
    CHECK("the mode kept over the menu", radio_channel.mode == CODEPLUG_MODE_AM && shown_find("AM"));
    CHECK("the channel details get the codeplug's channel", channel_screen_edit() &&
                                                              channel_screen_edit()->mode == CODEPLUG_MODE_FM &&
                                                              channel_screen_edit()->sql == 0);
    data_event(UI_DATA_SIGNAL);
    CHECK("and the changes are gone", radio_channel.mode == CODEPLUG_MODE_FM && shown_find("50%") &&
                                          shown_find("25K"));
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP); // YSF Ch
    tap(UI_KEY_HASH);
    advance(500);
    dgid_set(5);
    tap(UI_KEY_GREEN);
    tap(UI_KEY_RED);
    CHECK("the DG-ID kept over the menu", shown_find("DG-ID 5") && ysf_dgid_set == 5);
    tap(UI_KEY_DOWN); // M17 Ch
    for (int i = 0; i < 12; i++) {
        tap_with(UI_KEY_LEFT, UI_MODIFIER_SK2);
    }
    CHECK("SK2 + LEFT down to the lowest power", shown_find("50mW") && beeped(SOUND_KEY_FIRST_ITEM));
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    go_to(2);
    for (int i = 0; i < 12; i++) {
        tap(UI_KEY_LEFT);
    }
    CHECK("LEFT down to squelch 0 %", shown_find("0%") && last_sound == SOUND_KEY_FIRST_ITEM);
    talkaround = true;
    go_to(1);
    CHECK("talkaround: TX on the repeater's output", radio_channel.tx_freq == 43912500 &&
                                                        radio_channel.rx_freq == 43912500);
}

// #457: a channel selected from another screen (the dual watch) goes to its own zone, the one its path was picked in;
// a channel that zone no longer has, or no own zone and a channel the zone shown doesn't have: All channels
static void channel_select_zone(void)
{
    codeplug_channel_t c;

    start_channel(); // Local
    CHECK("channel 7, its own zone Digital", channel_screen_select(7, 1));
    data_event(UI_DATA_SIGNAL);
    CHECK("Digital, 2/5", tuned_to(7) && shown_contains("Digital  2/5") && (settings.current_zone == 1));
    CHECK("channel 3, its own zone Local", channel_screen_select(3, 0));
    data_event(UI_DATA_SIGNAL);
    CHECK("Local, 3/5", tuned_to(3) && shown_contains("Local  3/5") && (settings.current_zone == 0));
    CHECK("channel 7, no own zone, not in Local", channel_screen_select(7, -1));
    data_event(UI_DATA_SIGNAL);
    CHECK("no own zone: All channels, 7/10", tuned_to(7) && shown_contains("7/10") && (settings.current_zone == 2));
    CHECK("channel 3, its own zone Digital no longer has it", channel_screen_select(3, 1));
    data_event(UI_DATA_SIGNAL);
    CHECK("not in its own zone: All channels, 3/10", tuned_to(3) && shown_contains("3/10") &&
                                                         (settings.current_zone == 2));
    CHECK("channel 2, an own zone past the last", channel_screen_select(2, 9));
    data_event(UI_DATA_SIGNAL);
    CHECK("a zone past the last taken as none: the zone shown", tuned_to(2) && shown_contains("2/10"));
    memset(&c, 0, sizeof(c));
    strcpy(c.name, "New");
    c.rx_freq = c.tx_freq = 14600000;
    c.rx_tone = c.tx_tone = CODEPLUG_CSS_NONE;
    CHECK("a channel in no zone written", codeplug_write_new_channel(&c) == 11);
    CHECK("channel 11, in no zone, its own zone Local", channel_screen_select(11, 0));
    data_event(UI_DATA_SIGNAL);
    CHECK("All channels, 11/11", tuned_to(11) && shown_contains("11/11") && (settings.current_zone == 2));
}

// #457: a channel in two zones goes to its own zone, whichever zone is shown or has it first
static void channel_select_zone_last(void)
{
    static const uint8_t three[32] = {0x07};

    start_channel(); // Local
    put_zone(2, "Both", 4, 4); // 4 - 7: 4, 5 in Local too, 6, 7 in Digital too
    fw_put(ADDR_ZONE_IN_USE, three, sizeof(three));
    codeplug_init();
    channel_screen_zone_changed();
    CHECK("channel 7 from Local, its own zone Both", channel_screen_select(7, 2));
    data_event(UI_DATA_SIGNAL);
    CHECK("Both, 4/4", tuned_to(7) && shown_contains("Both  4/4") && (settings.current_zone == 2));
    CHECK("channel 7 from Both, its own zone Digital", channel_screen_select(7, 1));
    data_event(UI_DATA_SIGNAL);
    CHECK("Digital, 2/5", tuned_to(7) && shown_contains("Digital  2/5") && (settings.current_zone == 1));
    CHECK("channel 5 from Digital, its own zone Both", channel_screen_select(5, 2));
    data_event(UI_DATA_SIGNAL);
    CHECK("Both, 2/4, not Local where it comes first", tuned_to(5) && shown_contains("Both  2/4") &&
                                                           (settings.current_zone == 2));
}

// The calls the other screens make (zone list, the grid, dual watch, lockouts)
static void channel_api(void)
{
    codeplug_channel_t c;

    start_channel();
    CHECK("a channel not in use: false", !channel_screen_select(99, -1) && !channel_screen_select(0, -1));
    tap_with(UI_KEY_DOWN, UI_MODIFIER_SK2); // All channels shown (the other zone that has 7: channel_select_zone)
    CHECK("channel 7 in All channels, the zone shown", channel_screen_select(7, -1));
    data_event(UI_DATA_SIGNAL);
    CHECK("shown and tuned", tuned_to(7) && shown_contains("7/10") && settings.current_zone == 2);
    CHECK("channel 3 in the zone shown", channel_screen_select(3, -1));
    data_event(UI_DATA_SIGNAL);
    CHECK("All channels, 3/10", tuned_to(3) && shown_contains("3/10"));
    channel_screen_set_squelch(30);
    data_event(UI_DATA_SIGNAL);
    CHECK("the squelch set, at most 100 %", radio_channel.sql == 21 && shown_find("100%"));
    CHECK("lock out: the All skip flag written in All channels", channel_screen_lock_out(5) &&
                                                                  codeplug_get_channel(5, &c) && (c.flag4 & 0x10));
    CHECK("lock out of no channel: false", !channel_screen_lock_out(0));
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    tap_with(UI_KEY_DOWN, UI_MODIFIER_SK2);
    CHECK("All channels again: on channel 3", tuned_to(3));
    CHECK("channel 2 in the zone shown", channel_screen_select(2, -1));
    data_event(UI_DATA_SIGNAL);
    CHECK("All channels, 2/10", tuned_to(2) && shown_contains("2/10"));
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2); // Digital
    settings.current_zone = 0;            // the zone list picked Local, the screen not shown since
    CHECK("channel 2 from the settings' zone", channel_screen_select(2, -1));
    data_event(UI_DATA_SIGNAL);
    CHECK("Local, 2/5", tuned_to(2) && shown_contains("Local  2/5"));
    CHECK("channel 6 is added to Local", codeplug_add_channel_to_zone(0, 6));
    channel_screen_zone_changed();
    tap(UI_KEY_GREEN);
    tap(UI_KEY_RED);
    CHECK("back from the menu: Local read again, 6 channels", shown_contains("Local  2/6"));
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN);
    CHECK("its new last channel", tuned_to(6));
    tap_with(UI_KEY_DOWN, UI_MODIFIER_SK2);
    CHECK("All channels", shown_contains("/10"));
    memset(&c, 0, sizeof(c));
    strcpy(c.name, "New");
    c.rx_freq = c.tx_freq = 14600000;
    c.rx_tone = c.tx_tone = CODEPLUG_CSS_NONE;
    CHECK("a channel written", codeplug_write_new_channel(&c) == 11);
    tap(UI_KEY_GREEN);
    tap(UI_KEY_RED);
    CHECK("back from the menu: the same channel, 11 in All channels", shown_contains("/11"));
    channel_screen_edit()->sql = 3;
    data_event(UI_DATA_SIGNAL);
    CHECK("the channel details edit the channel shown in place", radio_channel.sql == 3 && shown_find("10%"));
}

// The scan can't start without a channel to go to; it starts on one it scans; it ends when none is left
static void channel_scan_limits(void)
{
    codeplug_channel_t c;

    build_codeplug();
    start_channel();
    for (int n = 2; n <= 5; n++) {
        (void)codeplug_get_channel(n, &c);
        c.flag4 |= 0x20;
        (void)codeplug_write_channel(n, &c);
    }
    tap_with(UI_KEY_UP, UI_MODIFIER_SK1);
    CHECK("every other channel skipped: no scan, error beep", !radio_scanning && beeped(SOUND_ERROR));
    (void)codeplug_get_channel(3, &c);
    c.flag4 &= (uint8_t)~0x20;
    (void)codeplug_write_channel(3, &c);
    (void)codeplug_get_channel(1, &c);
    c.flag4 |= 0x20;
    (void)codeplug_write_channel(1, &c);
    tap_with(UI_KEY_UP, UI_MODIFIER_SK1);
    CHECK("on a skipped channel: the scan starts on one it scans", radio_scanning && tuned_to(3));
    radio_carrier = true;
    advance(100);
    CHECK("paused on channel 3", channel_screen_scanning() == 2);
    tap(UI_KEY_STAR);
    radio_carrier = false;
    advance(100);
    CHECK("channel 3 skipped too: none left, the scan ends", !radio_scanning);
}

// The digital modes the scan finds by a frame their receiver decoded (scan.c found()), as P25 by a data unit: NXDN,
// M17, YSF and D-STAR. A carrier is no signal there: the FM squelch doesn't run on them (audit C-05)
static const struct {
    uint8_t mode;
    const char *channel_check;
    const char *vfo_check;
} frame_modes[] = {
    {CODEPLUG_MODE_NXDN, "NXDN channel: paused on a frame heard", "NXDN VFO: paused on a frame heard"},
    {CODEPLUG_MODE_M17, "M17 channel: paused on a frame heard", "M17 VFO: paused on a frame heard"},
    {CODEPLUG_MODE_YSF, "YSF channel: paused on a frame heard", "YSF VFO: paused on a frame heard"},
    {CODEPLUG_MODE_DSTAR, "D-STAR channel: paused on a frame heard", "D-STAR VFO: paused on a frame heard"},
};
#define FRAME_MODES ((int)(sizeof(frame_modes) / sizeof(frame_modes[0])))

// Channels 2 - 5 of the zone NXDN, M17, YSF and D-STAR, each receiver hearing frames all the time: the scan pauses on
// each of them in turn (the scan's short pause, then on: no audio)
static void channel_scan_frames(void)
{
    codeplug_channel_t c;
    bool paused[FRAME_MODES] = {false};

    start_channel();
    for (int i = 0; i < FRAME_MODES; i++) {
        (void)codeplug_get_channel(i + 2, &c);
        c.mode = frame_modes[i].mode;
        c.flag4 &= (uint8_t)~0x20; // not skipped
        (void)codeplug_write_channel(i + 2, &c);
    }
    tap_with(UI_KEY_UP, UI_MODIFIER_SK1);
    CHECK("SK1 + UP: scanning", radio_scanning && channel_screen_scanning() == 1);
    for (int t = 0; t < 1500; t++) { // 15 s: the zone more than once, with a pause on every one of them
        int at = channel_screen_channel - 2;

        frame_heard_mode = ((at >= 0) && (at < FRAME_MODES)) ? frame_modes[at].mode : 0;
        advance(10);
        if ((at >= 0) && (at < FRAME_MODES) && (channel_screen_channel == at + 2) && (channel_screen_scanning() == 2)) {
            paused[at] = true;
        }
    }
    frame_heard_mode = 0;
    for (int i = 0; i < FRAME_MODES; i++) {
        CHECK(frame_modes[i].channel_check, paused[i]);
    }
    CHECK("still scanning (no audio: on after each pause)", radio_scanning);
}

/* VFO mode. VFO A: 145.50000 FM, step 12.5 kHz, no tones; VFO B: 433.00000 FM, step 25 kHz, CTCSS 100.0 Hz */

static void put_vfo(int vfo, uint32_t rx_bcd, uint32_t tx_bcd, uint16_t tone_bcd, uint8_t step_index)
{
    codeplug_channel_t r;

    memset(&r, 0, sizeof(r));
    put_name((uint8_t *)r.name, vfo ? "VFO B" : "VFO A");
    r.rx_freq = rx_bcd;
    r.tx_freq = tx_bcd;
    r.rx_tone = tone_bcd;
    r.tx_tone = tone_bcd;
    r.vfo_flag5 = (uint8_t)(step_index << 4);
    fw_put(ADDR_VFO_A + ((uint32_t)vfo * 56), &r, 56);
}

// The monitor keys (#313), none by default: given SK2 + 7 (on / off) and SK2 + 8 (while held)
static void monitor_keys(void)
{
    CHECK("SK2 + 7 free for the monitor",
          keymap_set(KEYMAP_MONITOR, (keymap_binding_t){UI_KEY_7, UI_MODIFIER_SK2, 0, 0}) == KEYMAP_NONE);
    CHECK("SK2 + 8 free for the monitor held",
          keymap_set(KEYMAP_MONITOR_HOLD, (keymap_binding_t){UI_KEY_8, UI_MODIFIER_SK2, 0, 0}) == KEYMAP_NONE);
}

// The monitor on a channel: analog only (a notice on a digital one), shown in the squelch's place; held: while held
static void channel_monitor(void)
{
    start_channel();
    monitor_keys();
    tap_with(UI_KEY_7, UI_MODIFIER_SK2);
    CHECK("DMR: not monitored, the notice", monitor_calls == 0 && shown_find(text(TEXT_MONITOR_ANALOG_ONLY)));
    tap(UI_KEY_RED); // closes the notice
    tap(UI_KEY_UP);
    CHECK("on Simplex FM", tuned_to(2) && !shown_find(text(TEXT_KEY_MONITOR)));
    tap_with(UI_KEY_7, UI_MODIFIER_SK2);
    CHECK("FM: monitored, shown in the squelch's place",
          monitor_on && radio_monitoring_channel(&radio_channel) && shown_find(text(TEXT_KEY_MONITOR)));
    tap_with(UI_KEY_7, UI_MODIFIER_SK2);
    CHECK("again: off", !monitor_on && !shown_find(text(TEXT_KEY_MONITOR)));

    post(UI_EVENT_KEY_PRESS, UI_KEY_SK2, UI_MODIFIER_SK2, false);
    post(UI_EVENT_KEY_PRESS, UI_KEY_8, UI_MODIFIER_SK2, false);
    ui_unit_run();
    CHECK("held: monitored", monitor_on && shown_find(text(TEXT_KEY_MONITOR)));
    post(UI_EVENT_KEY_RELEASE, UI_KEY_8, UI_MODIFIER_SK2, false);
    ui_unit_run();
    CHECK("released: off", !monitor_on);
    post(UI_EVENT_KEY_RELEASE, UI_KEY_SK2, 0, false);
    ui_unit_run();
    CHECK("SK2 released after: still off", !monitor_on);

    tap(UI_KEY_UP); // Air AM
    tap_with(UI_KEY_7, UI_MODIFIER_SK2);
    CHECK("AM: monitored", tuned_to(3) && monitor_on);
    tap_with(UI_KEY_7, UI_MODIFIER_SK2);
}

// * on a P25 call followed (lockouts_followed_group()): its talk group locked out instead of the key's own job
static void channel_followed_group(void)
{
    start_channel();
    uint8_t ts = radio_channel.flag2 & 0x40;
    followed_group = true;
    tap(UI_KEY_STAR);
    CHECK("* with a call followed: locked out for now, the timeslot kept",
          followed_group_calls == 1 && !followed_group_saved && (radio_channel.flag2 & 0x40) == ts);
    hold(UI_KEY_STAR);
    CHECK("* held with a call followed: locked out for good, the TX target kept",
          followed_group_calls == 2 && followed_group_saved);
    followed_group = false;
    tap(UI_KEY_STAR);
    CHECK("* with none followed: the timeslot toggled",
          followed_group_calls == 3 && (radio_channel.flag2 & 0x40) != ts);
}

static void start_vfo(void)
{
    build_codeplug();
    put_vfo(0, 0x14550000, 0x14550000, CSS_NONE, 4);
    put_vfo(1, 0x43300000, 0x43300000, 0x1000, 5);
    codeplug_init();
    (void)settings_load();
    keymap_load();
    theme_init();
    ui_start(&vfo_screen, NULL);
    ui_unit_begin();
    ui_unit_run();
}

// VFO A in NXDN, M17, YSF and D-STAR in turn, its receiver hearing frames: the scan pauses on the first step it settles
// on
static void vfo_scan_frames(void)
{
    start_vfo();
    for (int i = 0; i < FRAME_MODES; i++) {
        vfo_screen_vfo(0)->mode = frame_modes[i].mode;
        frame_heard_mode = frame_modes[i].mode;
        tap_with(UI_KEY_UP, UI_MODIFIER_SK1);
        advance(100);
        CHECK(frame_modes[i].vfo_check, radio_scanning && (vfo_screen_scanning() == 2));
        tap(UI_KEY_RED); // the card's stop (the knob goes on, #382)
        frame_heard_mode = 0;
        CHECK("RED stops it", !radio_scanning);
    }
}

// The monitor on the VFO: FM yes, a digital mode a notice; * on a P25 call followed locks it out, not the bandwidth
static void vfo_monitor(void)
{
    start_vfo();
    monitor_keys();
    tap_with(UI_KEY_7, UI_MODIFIER_SK2);
    CHECK("VFO FM: monitored, shown", monitor_on && radio_monitoring_channel(&radio_channel) &&
                                          shown_find(text(TEXT_KEY_MONITOR)));
    tap_with(UI_KEY_7, UI_MODIFIER_SK2);
    CHECK("VFO FM again: off", !monitor_on && !shown_find(text(TEXT_KEY_MONITOR)));

    uint8_t wide = radio_channel.flag4 & 0x02; // the 25 kHz bandwidth (flag4 bit 1)
    followed_group = true;
    tap(UI_KEY_STAR);
    CHECK("VFO * with a call followed: locked out, the bandwidth kept",
          followed_group_calls == 1 && !followed_group_saved && (radio_channel.flag4 & 0x02) == wide);
    followed_group = false;
    tap(UI_KEY_STAR);
    CHECK("VFO * with none: the bandwidth toggled", (radio_channel.flag4 & 0x02) != wide);

    for (int i = 0; i < 4; i++) { // FM -> AM -> USB -> LSB -> DMR
        tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    }
    int calls = monitor_calls;
    tap_with(UI_KEY_7, UI_MODIFIER_SK2);
    CHECK("VFO DMR: not monitored, the notice", radio_channel.mode == CODEPLUG_MODE_DMR && monitor_calls == calls &&
                                                    shown_find(text(TEXT_MONITOR_ANALOG_ONLY)));
}

// The frequency on the card of label (vfo_screen.c draw_frequency()): its large digits drawn at the label's x under
// it, the last ones small after them
static const shown_t *card_frequency(const char *label)
{
    const shown_t *at = shown_find(label);
    const shown_t *frequency = NULL;

    for (int i = 0; at && (i < shown_count); i++) {
        if ((&shown[i] != at) && (shown[i].x == at->x) &&
            (!frequency || (abs(shown[i].y - at->y) < abs(frequency->y - at->y)))) {
            frequency = &shown[i];
        }
    }
    return frequency;
}

static void card_shown(const char *label, char *row, size_t size)
{
    const shown_t *frequency = card_frequency(label);

    row[0] = '\0';
    if (frequency) {
        shown_run(frequency, row, size);
    }
}

static void rx_shown(char *row, size_t size)
{
    card_shown(text(TEXT_UI_RX), row, size);
}

static void tx_shown(char *row, size_t size)
{
    card_shown(text(TEXT_UI_TX), row, size);
}

static void vfo_shown(void)
{
    char row[40];

    start_vfo();
    CHECK("the VFO screen is home", on("vfo") && vfo_screen_is_home());
    CHECK("VFO A, its step", shown_find("VFO A") && shown_find("Step 12.5k"));
    rx_shown(row, sizeof(row));
    CHECK("the RX frequency large", strcmp(row, "145.50000") == 0);
    tx_shown(row, sizeof(row));
    CHECK("the TX frequency large", strcmp(row, "145.50000") == 0);
    CHECK("RX and TX labels", shown_find(text(TEXT_UI_RX)) && shown_find(text(TEXT_UI_TX)));
    // #480: a band's default squelch 11 (50 %)
    CHECK("FM, 12.5K, the band's squelch 50 %", shown_find("FM") && shown_find("12.5K") && shown_find("50%"));
    CHECK("the power from the radio's default (3W)", shown_find("3W") != NULL);
    CHECK("the radio on VFO A", radio_channel.rx_freq == 14550000 && radio_channel.tx_freq == 14550000 &&
                                     radio_channel.mode == CODEPLUG_MODE_FM);
}

// Manual 4: "Type a frequency: digits (e.g. 43500000: it is set after the 8th digit, or with the menu key)"
static void vfo_type(void)
{
    char row[40];

    start_vfo();
    type("435");
    CHECK("typing: OK and Delete on the soft keys", vfo_screen_typing() && shown_find(text(TEXT_UI_OK)) &&
                                                       shown_find(text(TEXT_UI_DELETE)));
    rx_shown(row, sizeof(row));
    CHECK("the digits typed, then zeros, in the RX line", strcmp(row, "435.00000") == 0);
    CHECK("the radio stays on the frequency meanwhile", radio_channel.rx_freq == 14550000);
    tap(UI_KEY_GREEN);
    CHECK("the menu key sets it: 435.00000", radio_channel.rx_freq == 43500000 && last_sound == SOUND_ACK);
    CHECK("the TX frequency set on its own", radio_channel.tx_freq == 14550000);
    CHECK("not the main menu", on("vfo") && !vfo_screen_typing());
    type("43312500");
    CHECK("the 8th digit sets it", radio_channel.rx_freq == 43312500 && !vfo_screen_typing() &&
                                       last_sound == SOUND_ACK);
    rx_shown(row, sizeof(row));
    CHECK("shown", strcmp(row, "433.12500") == 0);
    tap_with(UI_KEY_DOWN, UI_MODIFIER_SK2);
    type("43812500");
    CHECK("SK2 + DOWN, then digits: the TX frequency", radio_channel.tx_freq == 43812500 &&
                                                         radio_channel.rx_freq == 43312500);
    type("0");
    CHECK("0 first: nothing under 100 MHz, no entry", !vfo_screen_typing());
    type("4");
    tap_with(UI_KEY_3, UI_MODIFIER_SK2);
    CHECK("SK2 + a digit: not typed", vfo_screen_typing() && radio_channel.tx_freq == 43812500);
    knob(1);
    CHECK("the knob while typing: no step", radio_channel.tx_freq == 43812500);
}

// Out of band: refused with the error beep, the frequency kept, the last digit to type again; LEFT deletes a digit
static void vfo_reject(void)
{
    char row[40];

    start_vfo();
    type("19000000");
    CHECK("190 MHz is out of band: error beep", last_sound == SOUND_ERROR);
    CHECK("the frequency is kept", radio_channel.rx_freq == 14550000);
    CHECK("still typing, the 8th digit to type again", vfo_screen_typing());
    type("0");
    CHECK("still out of band", last_sound == SOUND_ERROR && radio_channel.rx_freq == 14550000);
    for (int i = 0; i < 6; i++) {
        tap(UI_KEY_LEFT);
    }
    type("4");
    rx_shown(row, sizeof(row));
    CHECK("LEFT deleted six of the seven digits: 1, then 4 typed", strcmp(row, "140.00000") == 0 &&
                                                                     vfo_screen_typing());
    type("62");
    tap(UI_KEY_LEFT);
    type("5");
    tap(UI_KEY_GREEN);
    CHECK("then the menu key: 146.50000", radio_channel.rx_freq == 14650000);
    type("4351");
    post(UI_EVENT_KEY_RELEASE, UI_KEY_GREEN, 0, false);
    ui_unit_run();
    CHECK("a menu key release without its press: the entry stays", vfo_screen_typing());
    tap(UI_KEY_RED);
    CHECK("the back key ends the entry, nothing set", !vfo_screen_typing() && radio_channel.rx_freq == 14650000);
    CHECK("and stays on the VFO", on("vfo"));
    tap(UI_KEY_RED);
    CHECK("the back key again: the channel screen", on("channel"));
}

// Manual 4: "Type a frequency ... the back key deletes one" (and the soft key over it says Delete)
static void vfo_back_deletes_digit(void)
{
    start_vfo();
    type("4351");
    tap(UI_KEY_RED);
    CHECK("the back key deleted one digit: still typing", vfo_screen_typing());
    tap(UI_KEY_GREEN);
    CHECK("the menu key sets the three left: 435.00000", radio_channel.rx_freq == 43500000);
}

// Manual 4: UP / DOWN or the knob step the chosen frequency; SK2 + UP / DOWN choose RX or TX
static void vfo_step(void)
{
    char row[40];

    start_vfo();
    tap(UI_KEY_UP);
    CHECK("UP: one 12.5 kHz step", radio_channel.rx_freq == 14551250 && radio_channel.tx_freq == 14550000);
    knob(2);
    CHECK("the knob: two steps", radio_channel.rx_freq == 14553750);
    tap(UI_KEY_DOWN);
    rx_shown(row, sizeof(row));
    CHECK("DOWN: one step back, shown", radio_channel.rx_freq == 14552500 && strcmp(row, "145.52500") == 0);
    tap_with(UI_KEY_DOWN, UI_MODIFIER_SK2);
    CHECK("SK2 + DOWN: the TX frequency chosen", vfo_screen_editing_tx());
    tap(UI_KEY_UP);
    CHECK("UP: the TX frequency alone", radio_channel.tx_freq == 14551250 && radio_channel.rx_freq == 14552500);
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    CHECK("SK2 + UP: the RX one again", !vfo_screen_editing_tx());
    post(UI_EVENT_KEY_PRESS, UI_KEY_UP, 0, false);
    post(UI_EVENT_KEY_REPEAT, UI_KEY_UP, 0, false);
    post(UI_EVENT_KEY_RELEASE, UI_KEY_UP, 0, false);
    ui_unit_run();
    CHECK("UP held repeats", radio_channel.rx_freq == 14555000);
    type("17999000");
    tap(UI_KEY_UP);
    CHECK("past the end of the band: the start of the next", radio_channel.rx_freq == 20000000);
    tap(UI_KEY_DOWN);
    CHECK("back: the end of the band before", radio_channel.rx_freq == 18000000);
    type("52000000");
    tap(UI_KEY_UP);
    CHECK("past the last band: stays", radio_channel.rx_freq == 52000000);
    type("10800000");
    tap(UI_KEY_DOWN);
    CHECK("under the first band: stays", radio_channel.rx_freq == 10800000);
    tap_with(UI_KEY_DOWN, UI_MODIFIER_SK2);
    type("52000000");
    tap(UI_KEY_UP);
    CHECK("TX past the band: stays", radio_channel.tx_freq == 52000000);
}

// Manual 4: hold the back key to switch VFO; each keeps its own frequency and settings
static void vfo_a_b(void)
{
    char row[40];

    start_vfo();
    tap(UI_KEY_RIGHT); // VFO A's squelch 55 % (#480: the band's default 50 %)
    hold(UI_KEY_RED);
    CHECK("back key held: VFO B", shown_find("VFO B") && vfo_screen_current() == 1 && on("vfo"));
    rx_shown(row, sizeof(row));
    CHECK("B's frequency, step and tone", strcmp(row, "433.00000") == 0 && shown_find("Step 25.0k") &&
                                              shown_find("100.0Hz") && shown_find("50%"));
    CHECK("the radio on B", radio_channel.rx_freq == 43300000 && radio_channel.rx_tone == 1000);
    type("43400000");
    hold(UI_KEY_RED);
    rx_shown(row, sizeof(row));
    CHECK("held again: A, as it was", vfo_screen_current() == 0 && strcmp(row, "145.50000") == 0 &&
                                          shown_find("55%") && !shown_find("100.0Hz"));
    hold(UI_KEY_RED);
    CHECK("B kept its frequency", radio_channel.rx_freq == 43400000);
    CHECK("the VFO in use in the settings", settings.current_vfo_number == 1);
}

// The VFOs changed on the screen are written at power off (vfo_screen.c), the VFO in use with the settings
static void vfo_saved(void)
{
    codeplug_channel_t raw;
    codeplug_channel_t read;
    int writes;

    start_vfo();
    writes = fw_writes;
    type("43500000");
    tap(UI_KEY_RIGHT);
    hold(UI_KEY_RED);
    tap(UI_KEY_UP);
    CHECK("nothing written while on the screen", fw_writes == writes);
    fw_power_off();
    (void)settings_save_if_changed();
    fw_get(ADDR_VFO_A, &raw, 56);
    CHECK("VFO A written: 435.00000 in BCD", raw.rx_freq == 0x43500000 && raw.tx_freq == 0x14550000);
    CHECK("its squelch 12 (55 %, one up from the band's 50 %)", raw.sql == 12); // #480: the band's default 11
    fw_get(ADDR_VFO_A + 56, &raw, 56);
    CHECK("VFO B written: one 25 kHz step up", raw.rx_freq == 0x43302500 && raw.rx_tone == 0x1000);
    CHECK("read back by the codeplug", codeplug_read_vfo(0, &read) && read.rx_freq == 43500000);
    settings.current_vfo_number = 0;
    CHECK("VFO B in use, in the saved settings", settings_load() && settings.current_vfo_number == 1);
    writes = fw_writes;
    fw_power_off();
    CHECK("nothing changed since: nothing written", fw_writes == writes);
    vfo_screen_save(0);
    CHECK("vfo_screen_save(): written at once", fw_writes == writes + 1);
}

// The keys of manual 1 on the VFO: what they change is kept (manual 1, last paragraph)
static void vfo_keys(void)
{
    start_vfo();
    tap(UI_KEY_RIGHT);
    // #480: up from the band's default squelch 11 (50 %)
    CHECK("RIGHT: squelch 55 %", shown_find("55%") && radio_channel.sql == 12);
    for (int i = 0; i < 12; i++) {
        tap(UI_KEY_LEFT);
    }
    CHECK("LEFT down to 0 %", shown_find("0%") && radio_channel.sql == 1 && last_sound == SOUND_KEY_FIRST_ITEM);
    tap(UI_KEY_STAR);
    CHECK("*: 25 kHz", shown_find("25K") && (radio_channel.flag4 & 0x02));
    tap(UI_KEY_STAR);
    CHECK("* again: 12.5 kHz", shown_find("12.5K") && !(radio_channel.flag4 & 0x02));
    tap_with(UI_KEY_RIGHT, UI_MODIFIER_SK2);
    CHECK("SK2 + RIGHT: 4W", shown_find("4W") && radio_channel.libre_dmr_power == 6);
    for (int i = 0; i < 9; i++) {
        tap_with(UI_KEY_LEFT, UI_MODIFIER_SK2);
    }
    CHECK("SK2 + LEFT down to 50mW", shown_find("50mW") && radio_channel.libre_dmr_power == 1);
    for (int i = 0; i < 10; i++) {
        tap_with(UI_KEY_RIGHT, UI_MODIFIER_SK2);
    }
    CHECK("SK2 + RIGHT up to 10W", shown_find("10W") && radio_channel.libre_dmr_power == 9);
    hold_with(UI_KEY_RIGHT, UI_MODIFIER_SK2);
    CHECK("held: the user power", shown_find("+W-") && radio_channel.libre_dmr_power == 10);
    tap_with(UI_KEY_LEFT, UI_MODIFIER_SK2);
    CHECK("down from the user power: 7W", shown_find("7W"));
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    CHECK("SK1 + *: AM, receive only", shown_find("AM") && shown_find(text(TEXT_RX_ONLY)) &&
                                           radio_channel.mode == CODEPLUG_MODE_AM);
    tap(UI_KEY_STAR);
    CHECK("* on AM: no bandwidth", radio_channel.mode == CODEPLUG_MODE_AM && !(radio_channel.flag4 & 0x02));
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    CHECK("USB: 3K, 100 Hz steps", shown_find("USB") && shown_find("3K") && vfo_screen_step() == 10);
    tap(UI_KEY_UP);
    CHECK("the knob tunes 100 Hz on USB", radio_channel.rx_freq == 14550010);
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    CHECK("DMR: TS1 and CC0", shown_find("DMR") && shown_find("TS1  CC0") && radio_channel.mode == CODEPLUG_MODE_DMR);
    // #477: no target given to the radio as 0 (it calls TG 9, and its TG filters let all calls through)
    CHECK("DMR without a contact: TG 9 shown, the radio given none", shown_find("TG 9") && dmr_tx_id == 0);
    tap(UI_KEY_STAR);
    CHECK("* on DMR: TS2", shown_find("TS2  CC0") && (radio_channel.flag2 & 0x40));
    hold(UI_KEY_STAR);
    CHECK("* held: the VFO's own timeslot", shown_find("TS1  CC0"));
    tap(UI_KEY_RIGHT);
    CHECK("RIGHT on DMR without a group list: TG 9 still, none for the radio", shown_find("TG 9") && dmr_tx_id == 0);
    tap(UI_KEY_HASH);
    CHECK("# on DMR: the TG entry", entered_screen == &number_entry_screen && entered_arg == NUMBER_ENTRY_TX_TARGET);
    tap(UI_KEY_RED);
    tap_with(UI_KEY_HASH, UI_MODIFIER_SK2);
    CHECK("SK2 + # on DMR: the contacts", contact_list_opens == 1 && !contact_list_dtmf);
    tap(UI_KEY_RED);
    tap(UI_KEY_RED);
    CHECK("the channel screen and back", on("vfo"));
    CHECK("the VFO kept DMR and its timeslot", radio_channel.mode == CODEPLUG_MODE_DMR && shown_find("TS1  CC0"));
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    CHECK("P25: the NAC 293 (the default)", shown_find("P25") && shown_contains("293") && shown_find("TG 1"));
    p25_control = true;
    data_event(UI_DATA_SIGNAL);
    CHECK("CC while the control channel is heard", shown_contains("CC  "));
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    CHECK("NXDN: RAN 0, 6.25K", shown_find("NXDN") && shown_find("RAN 0") && shown_find("6.25K"));
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    CHECK("M17: CAN 0 to ALL", shown_find("M17") && shown_find("CAN 0") && shown_find(text(TEXT_ALL)));
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    CHECK("YSF: DG-ID 0", shown_find("YSF") && shown_find("DG-ID 0"));
    tap(UI_KEY_HASH);
    advance(500);
    CHECK("YSF #: the DG-ID entry", dgid_opens == 1);
    dgid_set(33);
    data_event(UI_DATA_SIGNAL);
    CHECK("the DG-ID kept on the VFO", shown_find("DG-ID 33") && ysf_dgid_set == 33);
    tap(UI_KEY_HASH);
    advance(100);
    tap(UI_KEY_HASH);
    CHECK("# twice: the room command", entered_screen == &number_entry_screen && entered_arg == NUMBER_ENTRY_YSF_ROOM);
    tap(UI_KEY_RED);
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    CHECK("D-STAR: every call received", shown_find("D-STAR") && shown_find(text(TEXT_ALL)) &&
                                             radio_channel.mode == CODEPLUG_MODE_DSTAR);
    entered_screen = NULL;
    tap(UI_KEY_HASH);
    advance(500);
    CHECK("D-STAR #: nothing to enter (YOUR is in the D-STAR settings)", entered_screen == NULL && dgid_opens == 1);
    CHECK("D-STAR: the route given to the receiver, simplex (no repeater set on a VFO)", dstar_via_repeater == 0);
    dstar_call_on = true;
    qso_draws = 0;
    data_event(UI_DATA_SIGNAL);
    CHECK("D-STAR call: the caller panel, VFO A", qso_draws == 1 && strcmp(qso_name, "VFO A") == 0);
    dstar_call_on = false;
    data_event(UI_DATA_SIGNAL);
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    CHECK("then FM again", shown_find("FM") && radio_channel.mode == CODEPLUG_MODE_FM);
    tap(UI_KEY_HASH);
    CHECK("# on FM: DTMF", entered_screen == &number_entry_screen && entered_arg == NUMBER_ENTRY_DTMF);
    tap(UI_KEY_RED);
    hold(UI_KEY_STAR);
    tap(UI_KEY_SK1);
    CHECK("SK1 alone: the FM radio", entered_screen == &fm_radio_screen);
    tap(UI_KEY_RED);
    tap_with(UI_KEY_1, UI_MODIFIER_SK1);
    tap_with(UI_KEY_3, UI_MODIFIER_SK1);
    CHECK("SK1 + 1, SK1 + 3: APRS", aprs_toggles == 1 && aprs_sends == 1);
    tap_with(UI_KEY_HASH, UI_MODIFIER_SK1);
    CHECK("SK1 + #: lock", lock_calls == 1);
    keypad_locked = false;
    data_event(UI_DATA_AUTOLOCK);
    CHECK("the auto lock", lock_calls == 2 && auto_lock_calls == 1);
    data_event(UI_DATA_AUTOLOCK);
    CHECK("locked already: nothing", lock_calls == 2);
    dual_watch_on = true;
    data_event(UI_DATA_DUAL_WATCH);
    CHECK("the dual watch shown again", dual_watch_shows >= 2);
}

// Manual 4: SK1 + SK2 held show RX and TX swapped
static void vfo_swap(void)
{
    char row[40];

    start_vfo();
    tap_with(UI_KEY_DOWN, UI_MODIFIER_SK2);
    type("14460000"); // TX 144.60000
    post(UI_EVENT_KEY_PRESS, UI_KEY_SK1, UI_MODIFIER_SK1, false);
    post(UI_EVENT_KEY_PRESS, UI_KEY_SK2, UI_MODIFIER_SK1 | UI_MODIFIER_SK2, false);
    ui_unit_run();
    rx_shown(row, sizeof(row));
    CHECK("both held: the TX frequency on the RX line", strcmp(row, "144.60000") == 0);
    tx_shown(row, sizeof(row));
    CHECK("and the RX one on the TX line", strcmp(row, "145.50000") == 0);
    post(UI_EVENT_KEY_RELEASE, UI_KEY_SK2, UI_MODIFIER_SK1, false);
    post(UI_EVENT_KEY_RELEASE, UI_KEY_SK1, 0, false);
    ui_unit_run();
    rx_shown(row, sizeof(row));
    CHECK("released: as they are", strcmp(row, "145.50000") == 0);
    CHECK("the radio never swapped", radio_channel.rx_freq == 14550000 && radio_channel.tx_freq == 14460000);
}

// #521: the menu key opens the main menu, held the VFO's grid; SK2 + menu key the VFO's details
static void vfo_menus(void)
{
    start_vfo();
    tap(UI_KEY_GREEN);
    CHECK("menu key: the main menu", on("list") && shown_find("Menu"));
    CHECK("the radio on the VFO under it", radio_channel.rx_freq == 14550000);
    tap(UI_KEY_RED);
    CHECK("back: the VFO", on("vfo"));
    tap_with(UI_KEY_GREEN, UI_MODIFIER_SK2);
    CHECK("SK2 + menu key: the VFO's details", entered_screen == &channel_details_screen);
    tap(UI_KEY_RED);
    CHECK("back: the VFO", on("vfo"));
    entered_screen = NULL;
    post(UI_EVENT_KEY_RELEASE, UI_KEY_GREEN, 0, false);
    post(UI_EVENT_KEY_RELEASE, UI_KEY_RED, 0, false);
    ui_unit_run();
    CHECK("a release without its press here does nothing", on("vfo") && !entered_screen);
    post(UI_EVENT_KEY_PRESS, UI_KEY_PTT, 0, false);
    ui_unit_run();
    CHECK("PTT: transmit on VFO A", tx_opens == 1 && strcmp(tx_label, "VFO") == 0 &&
                                        strcmp(tx_title, "VFO A") == 0 && tx_channel.rx_freq == 14550000);
    type("43");
    post(UI_EVENT_KEY_PRESS, UI_KEY_PTT, 0, false);
    ui_unit_run();
    CHECK("PTT while typing: the entry dropped", tx_opens == 2 && !vfo_screen_typing());
}

static void vfo_calls(void)
{
    start_vfo();
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1); // DMR
    dmr_call_on = true;
    dmr_call_now.source = 2345678;
    dmr_call_now.tg_or_pc = 91;
    dmr_call_now.timeslot = 1;
    data_event(UI_DATA_SIGNAL);
    CHECK("DMR call: the caller panel, VFO A", strcmp(qso_name, "VFO A") == 0);
    tap(UI_KEY_SK2);
    CHECK("SK2: TG 91 on TS2", dmr_tx_id == 91 && (radio_channel.flag2 & 0x40) && last_sound == SOUND_ACK);
    tap(UI_KEY_SK2);
    CHECK("again: already", last_sound == SOUND_KEY);
    dmr_call_on = false;
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1); // P25
    p25_call_on = true;
    p25_call_now.src = 5;
    p25_call_now.src_known = true;
    hold(UI_KEY_RED); // VFO B: FM
    hold(UI_KEY_RED);
    qso_draws = 0;
    data_event(UI_DATA_SIGNAL);
    CHECK("P25 call", qso_draws == 1);
    p25_call_on = false;
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    nxdn_call_on = true;
    nxdn_call_now.src = 7;
    data_event(UI_DATA_SIGNAL);
    CHECK("NXDN call", qso_draws == 2);
    nxdn_call_on = false;
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    m17_call_on = true;
    strcpy(m17_call_now.src, "N0CALL");
    data_event(UI_DATA_SIGNAL);
    CHECK("M17 call", qso_draws == 3);
    m17_call_on = false;
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    ysf_call_on = true;
    data_event(UI_DATA_SIGNAL);
    CHECK("YSF call", qso_draws == 4 && strcmp(qso_name, "VFO A") == 0);
    ysf_call_on = false;
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1); // FM
    dmr_call_on = true;
    tap(UI_KEY_SK2);
    CHECK("SK2 on FM: nothing", dmr_tx_id == 91);
}

// The scan's card in the TX frequency's place (#382): its title under the RX card, no TX frequency; right: the text on
// its right too (the range), NULL: not checked
static bool card_of_scan(const char *title, const char *right)
{
    const shown_t *at = shown_find(title);
    const shown_t *rx = card_frequency(text(TEXT_UI_RX));

    return at && rx && (at->y >= rx->bottom) && !shown_find(text(TEXT_UI_TX)) && (!right || shown_find(right));
}

// #528: the range in MHz without the zeros at its end, drawn clear of the card's title on its line
static bool range_clear_of_title(const char *title, const char *range)
{
    const shown_t *t = shown_find(title);
    const shown_t *r = shown_find(range);

    return t && r && ((r->y >= t->bottom) || (r->bottom <= t->y) || (r->x >= t->end));
}

// Manual 7: SK1 + UP scans the VFO's range (the band without limits) on the scan's card (#382); a signal pauses it, *
// skips the frequency; UP / DOWN pause it there, again go on that way at once; the knob goes on its way; RED stops it
static void vfo_scan(void)
{
    char skipped[32];
    uint32_t paused;
    uint32_t at;

    start_vfo();
    tap_with(UI_KEY_UP, UI_MODIFIER_SK1);
    CHECK("SK1 + UP: scanning", radio_scanning && vfo_screen_scanning() == 1);
    CHECK("the card: scanning, the band as its range", card_of_scan(text(TEXT_SCAN_SCANNING), "137 - 180"));
    CHECK("the range clear of the title", range_clear_of_title(text(TEXT_SCAN_SCANNING), "137 - 180"));
    CHECK("the card's keys", shown_find(text(TEXT_SCAN_HINT_SCANNING)) != NULL);
    advance(35);
    CHECK("one step up", radio_channel.rx_freq == 14551250);
    radio_carrier = true;
    advance(40);
    CHECK("a signal: paused", vfo_screen_scanning() == 2);
    tap(UI_KEY_STAR);
    radio_carrier = false;
    advance(SCAN_TICK_MS);
    CHECK("* skipped it, the scan goes on", radio_channel.rx_freq == 14552500 && vfo_screen_scanning() == 1);
    snprintf(skipped, sizeof(skipped), "%s 1", text(TEXT_SCAN_SKIPPED));
    CHECK("how many are left out, in the step's place", shown_find(skipped) != NULL);
    radio_carrier = true;
    advance(40);
    paused = radio_channel.rx_freq;
    post(UI_EVENT_KEY_PRESS, UI_KEY_STAR, 0, false);
    post(UI_EVENT_KEY_LONG, UI_KEY_STAR, 0, false);
    post(UI_EVENT_KEY_RELEASE, UI_KEY_STAR, 0, true);
    ui_unit_run();
    CHECK("* held: left out for good", vfo_screen_scanning() && scan_skip_has(paused) && last_sound == SOUND_ACK);
    radio_carrier = false;
    advance(40);

    // UP / DOWN: paused there, held; again: on that way at once
    tap(UI_KEY_DOWN);
    at = radio_channel.rx_freq;
    CHECK("DOWN: paused there", radio_scanning && vfo_screen_scanning() == 2);
    CHECK("the card: paused", card_of_scan(text(TEXT_SCAN_PAUSED), NULL));
    advance(2000);
    CHECK("held: it stays", radio_channel.rx_freq == at && vfo_screen_scanning() == 2);
    tap(UI_KEY_DOWN);
    advance(35);
    CHECK("DOWN again: on down at once", radio_scanning && radio_channel.rx_freq < at && vfo_screen_scanning() == 1);
    at = radio_channel.rx_freq;
    knob(1);
    advance(35);
    CHECK("the knob: on up, still scanning", radio_scanning && radio_channel.rx_freq > at);
    tap(UI_KEY_RED);
    CHECK("RED stops it", !radio_scanning && vfo_screen_scanning() == 0 && on("vfo"));
    CHECK("the card gone: the TX frequency again", !shown_find(text(TEXT_SCAN_SCANNING)) &&
                                                     shown_find(text(TEXT_UI_TX)));

    // The limits of the grid (Scan lo / hi): round from the high one to the low one
    settings.vfo_scan_low[0] = 14500000;
    settings.vfo_scan_high[0] = 14502500;
    type("14600000");
    tap_with(UI_KEY_UP, UI_MODIFIER_SK1);
    CHECK("out of the range: the scan starts at its low end", radio_channel.rx_freq == 14500000);
    CHECK("the range on the card", card_of_scan(text(TEXT_SCAN_SCANNING), "145 - 145.025"));
    CHECK("that range clear of the title", range_clear_of_title(text(TEXT_SCAN_SCANNING), "145 - 145.025"));
    advance(35);
    advance(35);
    advance(35);
    CHECK("round from the high end to the low one", radio_channel.rx_freq == 14500000);
    tap(UI_KEY_PTT);
    CHECK("PTT stops it and transmits", !radio_scanning && tx_opens == 1);
    tap_with(UI_KEY_DOWN, UI_MODIFIER_SK1);
    advance(35);
    CHECK("SK1 + DOWN: down, round to the high end", radio_channel.rx_freq == 14502500);
    knob(1);
    advance(SCAN_TICK_MS);
    CHECK("the knob up from the high end: round to the low one", radio_scanning && radio_channel.rx_freq == 14500000);
    tap(UI_KEY_LEFT);
    CHECK("another key stops it", !radio_scanning);

    // Stop mode: stopped on a signal, its card kept; UP / DOWN or the knob scan again that way, another key takes the
    // card away
    settings.scan_mode_pause = 2; // Stop
    tap_with(UI_KEY_UP, UI_MODIFIER_SK1);
    radio_carrier = radio_audio = true;
    advance(100);
    CHECK("Stop mode: stopped on the signal", !radio_scanning && vfo_screen_scanning() == 0);
    CHECK("its card kept: stopped", card_of_scan(text(TEXT_SCAN_STOPPED), NULL) &&
                                    shown_find(text(TEXT_SCAN_HINT_STOPPED)));
    radio_carrier = radio_audio = false;
    at = radio_channel.rx_freq;
    tap(UI_KEY_UP);
    CHECK("UP: scanning again", radio_scanning && card_of_scan(text(TEXT_SCAN_SCANNING), NULL));
    advance(35);
    CHECK("UP: up", radio_channel.rx_freq == ((at == 14502500) ? 14500000 : at + 1250));
    radio_carrier = radio_audio = true;
    advance(100);
    CHECK("stopped again", !radio_scanning && card_of_scan(text(TEXT_SCAN_STOPPED), NULL));
    radio_carrier = radio_audio = false;
    at = radio_channel.rx_freq;
    knob(-1);
    CHECK("the knob: scanning again", radio_scanning);
    advance(35);
    CHECK("the knob down: down", radio_channel.rx_freq == ((at == 14500000) ? 14502500 : at - 1250));
    radio_carrier = radio_audio = true;
    advance(100);
    radio_carrier = radio_audio = false;
    CHECK("stopped a third time", !radio_scanning && card_of_scan(text(TEXT_SCAN_STOPPED), NULL));
    tap(UI_KEY_LEFT);
    CHECK("another key: the card gone, not scanning", !radio_scanning && !shown_find(text(TEXT_SCAN_STOPPED)) &&
                                                       shown_find(text(TEXT_UI_TX)));
    settings.scan_mode_pause = 0;

    type("43300000");
    settings.vfo_scan_low[0] = 0;
    settings.vfo_scan_high[0] = 0;
    type("52000000");
    tap_with(UI_KEY_UP, UI_MODIFIER_SK1);
    CHECK("UHF band", radio_scanning);
    hold(UI_KEY_RED);
    CHECK("the back key held stops it too", !radio_scanning);
}

static void vfo_scan_stop_again(void)
{
    start_vfo();
    stop_mode_again(true);
}

// The grid's tone scan: the RX tone steps through the tones of the type until one opens the squelch, which
// becomes the TX tone too; a key stops it on its tone
static void vfo_tone_scan(void)
{
    start_vfo();
    vfo_screen_tone_scan(1);
    ui_unit_run();
    CHECK("from the first CTCSS tone", vfo_screen_vfo(0)->rx_tone == tones_at(1));
    advance(250);
    CHECK("the next tone after its time", vfo_screen_vfo(0)->rx_tone == tones_at(2));
    radio_audio = true;
    advance(250);
    CHECK("heard: the tone is the TX tone too", vfo_screen_vfo(0)->tx_tone == tones_at(2) && last_sound == SOUND_ACK);
    radio_audio = false;
    vfo_screen_tone_scan(2);
    ui_unit_run();
    CHECK("DCS: from the first DCS code", (vfo_screen_vfo(0)->rx_tone & TONES_DCS) != 0);
    advance(450);
    tap(UI_KEY_UP);
    CHECK("a key stops it on its tone", (vfo_screen_vfo(0)->rx_tone & TONES_DCS) != 0 &&
                                            radio_channel.rx_freq == 14550000);
    advance(450);
    vfo_screen_tone_scan(3);
    knob(1);
    CHECK("the knob stops it too", (vfo_screen_vfo(0)->rx_tone & TONES_DCS_INVERTED) != 0);
    vfo_screen_tone_scan(0);
    post(UI_EVENT_KEY_PRESS, UI_KEY_PTT, 0, false);
    ui_unit_run();
    CHECK("PTT stops it and transmits", tx_opens == 1);
}

// The ends of the CTCSS tones: from the last one the scan starts at the first, and after the last it wraps to it
static void vfo_tone_scan_wrap(void)
{
    int last = tones_count() - 1;

    while ((last > 1) && (tones_at(last) & TONES_DCS)) {
        last--;
    }
    start_vfo();
    vfo_screen_vfo(0)->rx_tone = tones_at(last);
    vfo_screen_tone_scan(1);
    ui_unit_run();
    CHECK("on the last CTCSS tone: from the first", vfo_screen_vfo(0)->rx_tone == tones_at(1));
    vfo_screen_vfo(0)->rx_tone = tones_at(last - 1);
    vfo_screen_tone_scan(1);
    ui_unit_run();
    CHECK("on the one before: from the last", vfo_screen_vfo(0)->rx_tone == tones_at(last));
    advance(250);
    CHECK("after the last: the first again", vfo_screen_vfo(0)->rx_tone == tones_at(1));
    tap(UI_KEY_UP);
}

// The calls the other screens make
static void vfo_api(void)
{
    start_vfo();
    vfo_screen_set_power(8);
    data_event(UI_DATA_SIGNAL);
    CHECK("Power To All: the VFO in RAM takes it", shown_find("7W") && radio_channel.libre_dmr_power == 8);
    CHECK("the step of VFO A", vfo_screen_step() == 1250);
    type("43");
    CHECK("typing: the entry drawn where asked", vfo_screen_draw_entry(0, 0, &font_roboto20));
    tap(UI_KEY_RED);
    CHECK("not typing: nothing drawn", !vfo_screen_draw_entry(0, 0, &font_roboto20));
    vfo_screen_leave();
    ui_unit_run();
    CHECK("vfo_screen_leave(): the channel screen", on("channel") && !vfo_screen_is_home());
    vfo_screen_show();
    ui_unit_run();
    CHECK("vfo_screen_show(): the VFO", on("vfo") && vfo_screen_is_home());
}


/* The zone list (src/app/zone_list.c): main menu -> Zone (manual "Zone": "Choose the zone; All Channels is every
   channel of the codeplug"), the same as SK2 + UP / DOWN (manual 3, "Change zone"); and the grid's Add zone
   (manual "Zone": pick the zone, the channel appended at its end; not All Channels) */

// As the main menu's Zone item opens it
static void open_zones(void)
{
    ui_push(&pick_list_screen, (void *)&zone_list);
    ui_unit_run();
}

static bool on_pick_list(void)
{
    return ui_top_screen() == &pick_list_screen;
}

// The zones and All Channels, from the zone in use
static void zone_list_rows(void)
{
    start_channel();
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2); // Digital in use
    open_zones();
    CHECK("the zone list", on_pick_list() && shown_find("Zones"));
    CHECK("its rows: the zones, then All Channels", shown_find("Local") && shown_find("Digital") &&
                                                         shown_find("All Channels"));
    CHECK("from the zone in use: 2 of 3", shown_find("2/3"));
    CHECK("the left key: Select", shown_find("Select") && shown_find("Back"));
    tap(UI_KEY_DOWN);
    CHECK("DOWN: All Channels, 3 of 3", shown_find("3/3"));
    tap(UI_KEY_DOWN);
    CHECK("DOWN: round to Local, 1 of 3", shown_find("1/3"));
    tap(UI_KEY_RED);
    CHECK("back: the channel screen, the zone unchanged", on("channel") && settings.current_zone == 1 &&
                                                              tuned_to(6));
}

// The left key: that zone, on the channel it was left on (as SK2 + UP / DOWN); kept in the settings
static void zone_list_pick(void)
{
    start_channel();
    tap(UI_KEY_UP); // channel 2 of Local
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP); // channel 8, 3/5 of Digital
    CHECK("Digital on its third channel", tuned_to(8) && shown_contains("Digital  3/5"));

    open_zones();
    tap(UI_KEY_UP); // Local
    int writes = fw_writes;
    tap(UI_KEY_GREEN);
    CHECK("Local picked: the channel screen", on("channel"));
    CHECK("Local, on the channel it was left on", tuned_to(2) && shown_contains("Local  2/5"));
    CHECK("the left key's release: not the main menu", !on("list"));
    CHECK("the zone saved", fw_writes > writes);
    settings.current_zone = 1;
    CHECK("the zone in the settings stored", settings_load() && settings.current_zone == 0);

    open_zones();
    tap(UI_KEY_DOWN); // Digital
    tap(UI_KEY_GREEN);
    CHECK("Digital again: on channel 8 it was left on", tuned_to(8) && shown_contains("Digital  3/5"));

    open_zones();
    tap(UI_KEY_DOWN); // All Channels
    tap(UI_KEY_GREEN);
    CHECK("All Channels: the channels in use, no zone name", on("channel") && shown_contains("/10") &&
                                                              !shown_contains("Digital"));
    CHECK("All Channels in the settings", settings.current_zone == 2);
}

// A zone picked: no talk group override left from before (the channel's own contact again)
static void zone_list_talk_group(void)
{
    start_channel();
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2); // All channels
    tap(UI_KEY_DOWN);                     // channel 10, DMR Group
    tap(UI_KEY_RIGHT);
    CHECK("RIGHT: TG 91 for now", tuned_to(10) && dmr_tx_id == 91);
    open_zones(); // All Channels, the zone in use
    tap(UI_KEY_GREEN);
    CHECK("All Channels picked: channel 10 still", tuned_to(10));
    CHECK("its own contact again, TG 3100", dmr_tx_id == 3100 && shown_find("Local 3100"));
}

// The grid's Add zone (channel_actions.c): the zones only; the channel at the zone's end, a confirmation; home
static void zone_list_add(void)
{
    codeplug_zone_t zone;

    start_channel();
    go_to(3); // Air AM, of Local
    zone_list_add_to(3);
    ui_unit_run();
    CHECK("Add to zone", on_pick_list() && shown_find("Add to zone"));
    CHECK("the zones, not All Channels", shown_find("Local") && shown_find("Digital") &&
                                             !shown_find("All Channels") && shown_find("1/2"));
    int writes = fw_writes;
    tap(UI_KEY_DOWN);
    tap(UI_KEY_GREEN);
    CHECK("added: the confirmation", beeped(SOUND_ACK));
    CHECK("home", on("channel") && tuned_to(3));
    CHECK("written", fw_writes > writes);
    CHECK("Digital: channel 3 at its end", codeplug_get_zone(1, &zone) && zone.channel_count == 6 &&
                                               zone.channels[5] == 3);
    codeplug_init(); // as after a power off
    CHECK("kept", codeplug_get_zone(1, &zone) && zone.channel_count == 6 && zone.channels[5] == 3);
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    CHECK("Digital shows 6 channels", shown_contains("Digital") && shown_contains("/6"));

    // A channel already in the zone: not twice, the error beep, home
    zone_list_add_to(3);
    ui_unit_run();
    writes = fw_writes;
    tap(UI_KEY_GREEN); // Local, which has channel 3
    CHECK("already there: the error beep", beeped(SOUND_ERROR) && !beeped(SOUND_ACK));
    CHECK("already there: home", on("channel"));
    CHECK("Local unchanged", codeplug_get_zone(0, &zone) && zone.channel_count == 5 && fw_writes == writes);

    zone_list_add_to(3);
    ui_unit_run();
    tap(UI_KEY_RED);
    CHECK("back: nothing added", on("channel") && codeplug_get_zone(1, &zone) && zone.channel_count == 6 &&
                                     codeplug_get_zone(0, &zone) && zone.channel_count == 5);
}

/* #476: the TX contact; #402: the P25 talk group hold; #487: the top bar; #480: the squelch's range */

// Channel 10 (DMR Group) and 5 (P25 Ch) given the contact tx_contact and the RX group list TG 3100, 91, 310
static int tx_contact;
static void tx_contact_codeplug(void)
{
    raw_channel_t dmr = channels[9];
    raw_channel_t p25 = channels[4];
    uint8_t list[80];

    put_contact(3, "TAC 310", 0x00000310, 0, 0x01);
    put_contact(4, "Op 9990", 0x00009990, 1, 0x01); // a private call
    memset(list, 0, sizeof(list));
    put_name(list, "Group 1");
    list[16] = 1;
    list[18] = 2;
    list[20] = 3;
    fw_put(ADDR_RX_GROUPS, list, sizeof(list));
    dmr.contact = (uint16_t)tx_contact;
    dmr.rx_group = 1;
    put_channel(10, &dmr);
    p25.contact = (uint16_t)((tx_contact == 4) ? 0 : tx_contact); // P25: group calls only
    p25.rx_group = 1;
    put_channel(5, &p25);
}

static void to_channel_10(void)
{
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2);
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2); // All channels
    tap(UI_KEY_DOWN);                     // channel 10, DMR Group
}

// #476: a channel transmits to its own contact before its RX group list's first TG; LEFT / RIGHT step from the
// contact's place in the list; the TG stepped to lasts until another channel or power off
static void channel_tx_contact(void)
{
    codeplug_change = tx_contact_codeplug;
    tx_contact = 2; // Worldwide, the list's second
    start_channel();
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    CHECK("P25 with a contact and a group list: its contact's TG 91", tuned_to(5) && shown_find("Worldwide") &&
                                                                         shown_find("TG 91") && p25_tg_set == 91);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN);
    to_channel_10();
    CHECK("DMR with a contact and a group list: its contact, not the list's first TG",
          tuned_to(10) && shown_find("Worldwide") && dmr_tx_id == 91);
    tap(UI_KEY_RIGHT);
    CHECK("RIGHT: the list's TG after the contact's place", shown_find("TAC 310") && dmr_tx_id == 310);
    tap(UI_KEY_UP);
    tap(UI_KEY_DOWN);
    CHECK("another channel and back: its contact again", shown_find("Worldwide") && dmr_tx_id == 91);
    tap(UI_KEY_LEFT);
    CHECK("LEFT: the list's TG before the contact's place", shown_find("Local 3100") && dmr_tx_id == 3100);
    (void)settings_save_if_changed();
    CHECK("power off and on: the TG stepped to forgotten",
          settings_load() && settings.current_index_in_trx_group_list[0] == TX_TARGET_GROUP_NONE);
    data_event(UI_DATA_SIGNAL);
    CHECK("power off and on: its contact again", shown_find("Worldwide") && dmr_tx_id == 91);
    codeplug_change = NULL;
}

// #476: a contact not in the RX group list: RIGHT the list's first TG, LEFT its last; P25 without a contact: the
// list's first TG
static void channel_tx_contact_outside(void)
{
    codeplug_change = tx_contact_codeplug;
    tx_contact = 4; // Op 9990, a private call, not in the list
    start_channel();
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    CHECK("P25 without a contact: the group list's first TG 3100", tuned_to(5) && shown_find("TG 3100") &&
                                                                      p25_tg_set == 3100);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN);
    to_channel_10();
    CHECK("DMR: its private contact, not the list's first TG",
          tuned_to(10) && shown_find("Op 9990") && dmr_tx_id == (((uint32_t)TX_TARGET_PC_FLAG << 24) | 9990));
    tap(UI_KEY_RIGHT);
    CHECK("RIGHT from a contact not in the list: its first TG", shown_find("Local 3100") && dmr_tx_id == 3100);
    tap(UI_KEY_UP);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_LEFT);
    CHECK("LEFT from a contact not in the list: its last TG", shown_find("TAC 310") && dmr_tx_id == 310);
    codeplug_change = NULL;
}

// #402: the P25 talk group hold, a key action with no keys by default; given SK2 + 9
static void p25_hold_key(void)
{
    CHECK("P25 TG hold: no key by default", keymap_binding(KEYMAP_P25_HOLD).key == UI_KEY_COUNT);
    CHECK("SK2 + 9 free for the P25 TG hold",
          keymap_set(KEYMAP_P25_HOLD, (keymap_binding_t){UI_KEY_9, UI_MODIFIER_SK2, 0, 0}) == KEYMAP_NONE);
}

// #402 on a channel: the key holds / releases (lockouts_hold_followed_group()); HOLD by the NAC while a TG is held
static void channel_p25_hold(void)
{
    start_channel();
    p25_hold_key();
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    tap(UI_KEY_UP);
    CHECK("P25 Ch: its NAC alone", tuned_to(5) && shown_find("NAC 3A5") && !shown_contains("HOLD"));
    tap_with(UI_KEY_9, UI_MODIFIER_SK2);
    CHECK("SK2 + 9: the talk group followed held or released (the lockouts')", hold_key_calls == 1);
    p25_control = true;
    p25_held_tg = 500;
    data_event(UI_DATA_SIGNAL);
    CHECK("a talk group held: HOLD by the NAC, not CC", shown_find("HOLD  NAC 3A5") && !shown_contains("CC  "));
    p25_held_tg = 0;
    data_event(UI_DATA_SIGNAL);
    CHECK("released: CC by the NAC again", shown_find("CC  NAC 3A5") && !shown_contains("HOLD"));
    p25_control = false;
    p25_nac_heard = 0x5C1;
    data_event(UI_DATA_SIGNAL);
    CHECK("P25 Ch: the NAC to show is the radio's, the one heard (#454)", shown_find("NAC 5C1"));
}

// #402 on the VFO: the same key, HOLD on its P25 chip
static void vfo_p25_hold(void)
{
    start_vfo();
    p25_hold_key();
    for (int i = 0; i < 5; i++) { // FM -> AM -> USB -> LSB -> DMR -> P25
        tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    }
    CHECK("VFO P25: the NAC 293 alone", radio_channel.mode == CODEPLUG_MODE_P25 && shown_contains("293") &&
                                            !shown_contains("HOLD"));
    tap_with(UI_KEY_9, UI_MODIFIER_SK2);
    CHECK("VFO SK2 + 9: the talk group followed held or released", hold_key_calls == 1);
    p25_held_tg = 500;
    data_event(UI_DATA_SIGNAL);
    CHECK("VFO, a talk group held: HOLD by the NAC", shown_find("HOLD  NAC 293"));
    p25_held_tg = 0;
    data_event(UI_DATA_SIGNAL);
    CHECK("VFO, released: the NAC alone", shown_contains("293") && !shown_contains("HOLD"));
    p25_nac_heard = 0x5C1;
    data_event(UI_DATA_SIGNAL);
    CHECK("VFO P25: the NAC to show is the radio's, the one heard (#454)", shown_contains("5C1"));
}

// #487: the battery's percentage always in the top bar, the time beside it once the clock is set
static void top_bar(void)
{
    const shown_t *time;
    const shown_t *percent;

    battery_level = 64;
    start_channel();
    time = shown_find("12:34");
    percent = shown_find("64%");
    CHECK("the clock set: the time on the left, the battery's percentage on the right",
          time && percent && (time->y == percent->y) && (time->x < percent->x));
    clock_set = false;
    battery_level = 63;
    data_event(UI_DATA_SIGNAL);
    CHECK("no clock: the battery's percentage still shown, no time", shown_find("63%") && !shown_find("12:34"));
    clock_set = true;
    battery_level = 80;
}

// #480: the squelch's range as the screen shows it: 1 to 21 in steps of 5 %, the band's default 11 (50 %)
static void channel_squelch_range(void)
{
    start_channel();
    tap(UI_KEY_UP); // Simplex FM: the band's default
    CHECK("the band's default: 50 %", shown_find("50%") && radio_channel.sql == 0 &&
                                          settings.squelch_defaults[radio_band_of(radio_channel.rx_freq)] == 11);
    for (int i = 0; i < 10; i++) {
        tap(UI_KEY_RIGHT);
    }
    CHECK("RIGHT up to 100 %: 21", shown_find("100%") && radio_channel.sql == 21);
    tap(UI_KEY_RIGHT);
    CHECK("RIGHT at 100 %: stays", shown_find("100%") && radio_channel.sql == 21);
    for (int i = 0; i < 20; i++) {
        tap(UI_KEY_LEFT);
    }
    CHECK("LEFT down to 0 %: 1, the first item's beep", shown_find("0%") && radio_channel.sql == 1 &&
                                                          last_sound == SOUND_KEY_FIRST_ITEM);
    tap(UI_KEY_LEFT);
    CHECK("LEFT at 0 %: stays", shown_find("0%") && radio_channel.sql == 1);
}

// SSB transmits only with the radio options' SSB TX on (#481, off at every start): a USB VFO is Rx Only without it
static void vfo_ssb_rx_only(void)
{
    start_vfo();
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1);
    tap_with(UI_KEY_STAR, UI_MODIFIER_SK1); // FM -> AM -> USB
    ssb_tx_enabled = 0;
    data_event(UI_DATA_SIGNAL);
    CHECK("USB VFO, SSB TX off: Rx Only, not its power", radio_channel.mode == CODEPLUG_MODE_USB &&
                                                            shown_find(text(TEXT_RX_ONLY)) && !shown_find("3W"));
    ssb_tx_enabled = 1;
    data_event(UI_DATA_SIGNAL);
    CHECK("USB VFO, SSB TX on: its power", shown_find("3W") && !shown_find(text(TEXT_RX_ONLY)));
    ssb_tx_enabled = 0;
}

/* #521: the menu key; the grid's talkaround (channel_actions_talkaround()); #510: NXDN96, received only */

// A click: the main menu alone; held: the channel grid alone, also after its release; SK2 + click: the details
static void menu_key(const char *home)
{
    uint32_t rx = radio_channel.rx_freq;

    entered_screen = NULL;
    tap(UI_KEY_GREEN);
    CHECK("click: the main menu", on("list") && shown_find("Menu") && !entered_screen);
    CHECK("click: the radio stays under it", radio_channel.rx_freq == rx);
    tap(UI_KEY_RED);
    CHECK("click, back: home", on(home));
    hold(UI_KEY_GREEN);
    CHECK("held: the grid, not the main menu", entered_screen == &channel_grid_screen && on("other"));
    CHECK("held: the radio stays under it", radio_channel.rx_freq == rx);
    tap(UI_KEY_RED);
    CHECK("held, back: home", on(home));
    entered_screen = NULL;
    tap_with(UI_KEY_GREEN, UI_MODIFIER_SK2);
    CHECK("SK2 + click: the details, not the main menu", entered_screen == &channel_details_screen && on("other"));
    tap(UI_KEY_RED);
    CHECK("SK2 + click, back: home", on(home) && radio_channel.rx_freq == rx);
}

static void channel_menu_key(void)
{
    start_channel();
    menu_key("channel");
}

static void vfo_menu_key(void)
{
    start_vfo();
    menu_key("vfo");
}

// Talkaround: TX on the repeater's output, direct (FORCE_DMO); reverse repeater over it; the codeplug's channel kept
static void channel_talkaround(void)
{
    codeplug_channel_t c;

    start_channel(); // Repeater A: 439.125 / 434.125
    CHECK("off: the channel's TX", radio_channel.tx_freq == 43412500 && !(radio_channel.libre_dmr_flag1 & 0x04));
    talkaround = true;
    data_event(UI_DATA_SIGNAL);
    CHECK("on: TX on the RX frequency, direct", radio_channel.rx_freq == 43912500 &&
                                                   radio_channel.tx_freq == 43912500 &&
                                                   (radio_channel.libre_dmr_flag1 & 0x04));
    hold(UI_KEY_HASH);
    CHECK("reversed over it: RX and TX swapped", radio_channel.rx_freq == 43412500 &&
                                                    radio_channel.tx_freq == 43912500);
    hold(UI_KEY_HASH);
    CHECK("not reversed: talkaround again", radio_channel.rx_freq == 43912500 && radio_channel.tx_freq == 43912500);
    talkaround = false;
    data_event(UI_DATA_SIGNAL);
    CHECK("off again: the channel's TX, not direct", radio_channel.tx_freq == 43412500 &&
                                                       !(radio_channel.libre_dmr_flag1 & 0x04));
    CHECK("the codeplug's channel kept", codeplug_get_channel(1, &c) && c.tx_freq == 43412500);
}

// Channel 7 an NXDN96 copy of channel 6 (NXDN48)
static void nxdn96_codeplug(void)
{
    raw_channel_t nxdn = channels[5];
    uint8_t flag3 = CODEPLUG_FLAG3_NXDN96;

    nxdn.name = "NXDN96 Ch";
    put_channel(7, &nxdn);
    fw_put(ADDR_CHANNELS + (6 * 56) + (uint32_t)offsetof(codeplug_channel_t, flag3), &flag3, 1);
}

static void channel_nxdn96(void)
{
    codeplug_change = nxdn96_codeplug;
    start_channel();
    tap_with(UI_KEY_UP, UI_MODIFIER_SK2); // Digital: NXDN Ch
    CHECK("NXDN48: 6.25K", tuned_to(6) && shown_find("NXDN") && shown_find("6.25K") && !shown_find("12.5K"));
    const char *power = bars_power_label(settings.tx_power_level); // no power of its own: the settings'
    CHECK("NXDN48: its power, a TX frequency", shown_find(power) && !shown_find(text(TEXT_RX_ONLY)) &&
                                                   !shown_find("--"));
    tap(UI_KEY_UP);
    CHECK("NXDN96: 12.5K", tuned_to(7) && shown_find("NXDN96 Ch") && shown_find("12.5K") && !shown_find("6.25K"));
    CHECK("NXDN96: the radio told", codeplug_channel_nxdn96(&radio_channel));
    CHECK("NXDN96: Rx Only, not its power, no TX frequency", shown_find(text(TEXT_RX_ONLY)) && !shown_find(power) &&
                                                                 shown_find("--"));
}

static void vfo_nxdn96(void)
{
    start_vfo();
    for (int i = 0; i < 6; i++) {
        tap_with(UI_KEY_STAR, UI_MODIFIER_SK1); // FM, AM, USB, LSB, DMR, P25, NXDN
    }
    CHECK("NXDN48 VFO: 6.25K, its power", radio_channel.mode == CODEPLUG_MODE_NXDN && shown_find("6.25K") &&
                                               !shown_find("12.5K") && shown_find("3W"));
    vfo_screen_vfo(0)->flag3 |= CODEPLUG_FLAG3_NXDN96;
    data_event(UI_DATA_SIGNAL);
    CHECK("NXDN96 VFO: 12.5K", codeplug_channel_nxdn96(&radio_channel) && shown_find("12.5K") &&
                                   !shown_find("6.25K"));
    CHECK("NXDN96 VFO: Rx Only, not its power", shown_find(text(TEXT_RX_ONLY)) && !shown_find("3W"));
}

typedef struct {
    const char *name;
    void (*run)(void);
} scenario_t;

static const scenario_t scenarios[] = {
    {"zone_list_rows", zone_list_rows},
    {"zone_list_pick", zone_list_pick},
    {"zone_list_talk_group", zone_list_talk_group},
    {"zone_list_add", zone_list_add},
    {"channel_shown", channel_shown},
    {"channel_number", channel_number},
    {"channel_up_down", channel_up_down},
    {"channel_zone", channel_zone},
    {"channel_zone_last_past_end", channel_zone_last_past_end},
    {"channel_modes", channel_modes},
    {"channel_for_now", channel_for_now},
    {"channel_vfo_toggle", channel_vfo_toggle},
    {"channel_menus", channel_menus},
    {"channel_ptt", channel_ptt},
    {"channel_notice", channel_notice},
    {"channel_shortcuts", channel_shortcuts},
    {"channel_ysf", channel_ysf},
    {"channel_talk_groups", channel_talk_groups},
    {"channel_calls", channel_calls},
    {"channel_recent", channel_recent},
    {"channel_distance", channel_distance},
    {"channel_sorted_return", channel_sorted_return},
    {"channel_scan", channel_scan},
    {"channel_scan_stop_again", channel_scan_stop_again},
    {"channel_keep_over_menus", channel_keep_over_menus},
    {"channel_api", channel_api},
    {"channel_select_zone", channel_select_zone},
    {"channel_select_zone_last", channel_select_zone_last},
    {"channel_scan_limits", channel_scan_limits},
    {"channel_scan_frames", channel_scan_frames},
    {"channel_monitor", channel_monitor},
    {"channel_followed_group", channel_followed_group},
    {"vfo_shown", vfo_shown},
    {"vfo_type", vfo_type},
    {"vfo_reject", vfo_reject},
    {"vfo_back_deletes_digit", vfo_back_deletes_digit},
    {"vfo_step", vfo_step},
    {"vfo_a_b", vfo_a_b},
    {"vfo_saved", vfo_saved},
    {"vfo_keys", vfo_keys},
    {"vfo_swap", vfo_swap},
    {"vfo_menus", vfo_menus},
    {"vfo_calls", vfo_calls},
    {"vfo_scan", vfo_scan},
    {"vfo_scan_stop_again", vfo_scan_stop_again},
    {"vfo_scan_frames", vfo_scan_frames},
    {"vfo_tone_scan", vfo_tone_scan},
    {"vfo_tone_scan_wrap", vfo_tone_scan_wrap},
    {"vfo_api", vfo_api},
    {"vfo_monitor", vfo_monitor},
    {"channel_tx_contact", channel_tx_contact},
    {"channel_tx_contact_outside", channel_tx_contact_outside},
    {"channel_p25_hold", channel_p25_hold},
    {"vfo_p25_hold", vfo_p25_hold},
    {"top_bar", top_bar},
    {"channel_squelch_range", channel_squelch_range},
    {"vfo_ssb_rx_only", vfo_ssb_rx_only},
    {"channel_menu_key", channel_menu_key},
    {"vfo_menu_key", vfo_menu_key},
    {"channel_talkaround", channel_talkaround},
    {"channel_nxdn96", channel_nxdn96},
    {"vfo_nxdn96", vfo_nxdn96},
};

int main(int argc, char **argv)
{
    if (getenv("HOME_SCREENS_DUMP")) {
        atexit(dump_shown);
    }
    if (argc < 2) { // [--no-dump]: nothing else is printed anyway (testlib/known_fault.py)
        printf("usage: home_screens <scenario>\n");
        return 2;
    }
    for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        if (strcmp(argv[1], scenarios[i].name) == 0) {
            scenarios[i].run();
            CHECK("each frame: the LCD after the windows of what changed is the screen drawn whole, its texts in it",
                  frames > 0 && frames_not_whole == 0);
            printf("END %d\n", failures);
            return failures ? 1 : 0;
        }
    }
    printf("no scenario %s\n", argv[1]);
    return 2;
}
