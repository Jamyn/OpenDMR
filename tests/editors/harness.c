// The editor screens' tests: checks, keys, the screen as text, the codeplug fixture, and main() (argv[1]: the scenario).
#include <stdlib.h>

#include "harness.h"
#include "widgets.h"

const int16_t *beep;

static bool no_dump; // --no-dump: the FAIL lines alone (a known fault is matched against them)

void check_str(const char *what, const char *got, const char *want)
{
    if ((got == NULL) || (strcmp(got, want) != 0)) {
        printf("FAIL %s: is \"%s\", expected \"%s\"\n", what, got ? got : "(none)", want);
        for (int i = 0; !no_dump && (i < shown_count); i++) {
            printf("%s [%s]", i ? "" : "  on the screen:", shown[i].text);
        }
        if (!no_dump && shown_count) {
            printf("\n");
        }
        failures++;
    }
}

/* ---- keys ---- */

static void send(ui_event_type_t type, uint8_t key, uint8_t modifiers, bool long_press)
{
    ui_event_t ev = {.type = type, .key = key, .modifiers = modifiers, .long_press = long_press};

    beep = ui_unit_event(&ev);
}

void press(uint8_t key) { send(UI_EVENT_KEY_PRESS, key, 0, false); }
void release(uint8_t key) { send(UI_EVENT_KEY_RELEASE, key, 0, false); }
void repeat(uint8_t key) { send(UI_EVENT_KEY_REPEAT, key, 0, false); }

void tap(uint8_t key)
{
    press(key);
    release(key);
}

void sk2_tap(uint8_t key)
{
    send(UI_EVENT_KEY_PRESS, key, UI_MODIFIER_SK2, false);
    send(UI_EVENT_KEY_RELEASE, key, UI_MODIFIER_SK2, false);
}

void hold(uint8_t key)
{
    press(key);
    send(UI_EVENT_KEY_LONG, key, 0, false);
    send(UI_EVENT_KEY_RELEASE, key, 0, true);
}

void rotary(int steps)
{
    ui_event_t ev = {.type = UI_EVENT_ROTARY, .steps = (int16_t)steps};

    beep = ui_unit_event(&ev);
}

void timer(void)
{
    ui_event_t ev = {.type = UI_EVENT_TIMER};

    if (ui_unit_timer_running()) {
        ui_timer_stop();
        beep = ui_unit_event(&ev);
    }
}

uint8_t digit_key(int digit)
{
    static const uint8_t keys[10] = {UI_KEY_0, UI_KEY_1, UI_KEY_2, UI_KEY_3, UI_KEY_4,
                                     UI_KEY_5, UI_KEY_6, UI_KEY_7, UI_KEY_8, UI_KEY_9};

    return keys[digit % 10];
}

void type(const char *keys)
{
    for (; *keys; keys++) {
        tap((*keys == '*') ? UI_KEY_STAR : ((*keys == '#') ? UI_KEY_HASH : digit_key(*keys - '0')));
    }
}

/* ---- the screen ---- */

void screen(void)
{
    shown_count = 0;
    ui_unit_draw();
}

bool screen_if_asked(void)
{
    if (!ui_unit_redraw_asked()) {
        return false;
    }
    screen();
    return true;
}

bool screen_has(const char *text)
{
    for (int i = 0; i < shown_count; i++) {
        if (strcmp(shown[i].text, text) == 0) {
            return true;
        }
    }
    return false;
}

// The list row a text is on (list_view_draw_row()); -1: not in the rows
static int row_of(const shown_t *s)
{
    if ((s->y < LIST_VIEW_TOP) || (s->y >= LIST_VIEW_TOP + (LIST_VIEW_ROWS * LIST_VIEW_ROW_HEIGHT))) {
        return -1;
    }
    return (s->y - LIST_VIEW_TOP) / LIST_VIEW_ROW_HEIGHT;
}

const char *screen_value(const char *label)
{
    for (int i = 0; i < shown_count; i++) {
        int row = row_of(&shown[i]);

        if ((row < 0) || (shown[i].align != FONT_ALIGN_LEFT) || (strcmp(shown[i].text, label) != 0)) {
            continue;
        }
        // The value is drawn before the name, on the same row, after the row's number (centred in its column)
        for (int j = i - 1; j >= 0; j--) {
            if ((row_of(&shown[j]) == row) && !((shown[j].align == FONT_ALIGN_CENTER) && (shown[j].x < 30))) {
                return shown[j].text;
            }
        }
        return "";
    }
    return NULL;
}

const char *screen_row_name(int row)
{
    const char *name = NULL;

    for (int i = 0; i < shown_count; i++) { // the value is drawn before the name, on the same row
        if ((row_of(&shown[i]) == row) && (shown[i].align == FONT_ALIGN_LEFT)) {
            name = shown[i].text;
        }
    }
    return name;
}

const char *screen_row_number(const char *label)
{
    for (int i = 0; i < shown_count; i++) {
        int row = row_of(&shown[i]);
        if ((row < 0) || (shown[i].align != FONT_ALIGN_LEFT) || (strcmp(shown[i].text, label) != 0)) {
            continue;
        }
        for (int j = 0; j < shown_count; j++) { // centred in its column before the name (list_view.c NUMBER_W)
            if ((row_of(&shown[j]) == row) && (shown[j].align == FONT_ALIGN_CENTER) && (shown[j].x < 30)) {
                return shown[j].text;
            }
        }
        return NULL;
    }
    return NULL;
}
const char *screen_title(void)
{
    for (int i = 0; i < shown_count; i++) {
        if ((shown[i].y < WIDGET_STATUS_BAR_HEIGHT) && (shown[i].align == FONT_ALIGN_LEFT)) {
            return shown[i].text;
        }
    }
    return "";
}

// The hint bar (bars_draw_hints()): the left key's hint from the left margin (its mark, then what it does), the right
// one ending at the right margin, the middle one between; a key's name and what it does are both texts
#define HINT_LEFT_MAX 40               // the left hint's text starts here at most (the 8 px margin, a 16 px mark)
#define HINT_RIGHT_EDGE (FB_WIDTH - 8) // where the right hint's text ends
static const char *soft(bool left)
{
    const char *found = "";
    for (int i = 0; i < shown_count; i++) {
        const shown_t *s = &shown[i];
        int32_t end = s->x + s->width;
        if ((s->y < WIDGET_HINT_BAR_TOP) || (s->align != FONT_ALIGN_LEFT)) {
            continue;
        }
        if (left ? (s->x < HINT_LEFT_MAX) : ((end >= HINT_RIGHT_EDGE - 1) && (end <= HINT_RIGHT_EDGE + 1))) {
            found = s->text; // the last drawn: a notice's keys over the screen's
        }
    }
    return found;
}
const char *soft_left(void) { return soft(true); }
const char *soft_right(void) { return soft(false); }
bool hint_has(const char *text)
{
    for (int i = 0; i < shown_count; i++) {
        if ((shown[i].y >= WIDGET_HINT_BAR_TOP) && (strcmp(shown[i].text, text) == 0)) {
            return true;
        }
    }
    return false;
}
void screen_dump(void)
{
    for (int i = 0; i < shown_count; i++) {
        printf("  shown x %d y %d align %d \"%s\"\n", (int)shown[i].x, (int)shown[i].y, (int)shown[i].align,
               shown[i].text);
    }
}

// The value of key in a describe text (key=value lines), "" when it is not there; kept until the next call
const char *described_field(const char *described, const char *key)
{
    static char out[96];
    size_t n = strlen(key);

    out[0] = '\0';
    for (const char *line = described; *line;) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);

        if ((length > n) && (strncmp(line, key, n) == 0) && (line[n] == '=')) {
            snprintf(out, sizeof(out), "%.*s", (int)(length - n - 1), line + n + 1);
            break;
        }
        line += length + (end ? 1 : 0);
    }
    return out;
}

/* ---- the codeplug ---- */

static uint8_t *before;

void flash_snapshot(void)
{
    if (!before) {
        before = malloc(FLASH_WINDOW_SIZE);
    }
    memcpy(before, fw_at(0), FLASH_WINDOW_SIZE);
}

bool flash_changed_only(uint32_t start, uint32_t length, int *count)
{
    const uint8_t *now = fw_at(0);
    bool only = true;
    int changed = 0;

    for (uint32_t a = 0; a < FLASH_WINDOW_SIZE; a++) {
        if (now[a] != before[a]) {
            changed++;
            if ((a < start) || (a >= start + length)) {
                if (only) {
                    printf("  first octet changed outside 0x%X + %u: 0x%X (0x%02X -> 0x%02X)\n", (unsigned)start,
                           (unsigned)length, (unsigned)a, before[a], now[a]);
                }
                only = false;
            }
        }
    }
    if (count) {
        *count = changed;
    }
    return only;
}

bool flash_byte_changed(uint32_t address)
{
    return *fw_at(address) != before[address];
}

uint8_t flash_byte(uint32_t address)
{
    return *fw_at(address);
}

static void set_name(char *name, const char *text)
{
    memset(name, 0xFF, CODEPLUG_NAME_LENGTH);
    memcpy(name, text, strlen(text));
}

codeplug_channel_t fm_test_channel(const char *name, uint32_t rx, uint32_t tx)
{
    codeplug_channel_t c;

    memset(&c, 0, sizeof(c));
    set_name(c.name, name);
    c.rx_freq = rx;
    c.tx_freq = tx;
    c.mode = CODEPLUG_MODE_FM;
    c.rx_tone = c.tx_tone = CODEPLUG_CSS_NONE;
    c.rx_signaling = 0x00;
    c.arts_interval = 0x16;
    c.encrypt = 0x00; // the CPS's "no channel DMR ID" (DMR_ID_DEFAULT of channel_details.c)
    c.sql = 10;
    return c;
}

codeplug_channel_t dmr_test_channel(const char *name, uint32_t rx, uint32_t tx)
{
    codeplug_channel_t c = fm_test_channel(name, rx, tx);

    c.mode = CODEPLUG_MODE_DMR;
    c.tx_colour = 1;
    c.contact = 1;
    return c;
}

void put_contact(int index, const char *name, uint32_t id, uint8_t call_type, uint8_t ts_override)
{
    codeplug_contact_t c;

    memset(&c, 0, sizeof(c));
    set_name(c.name, name);
    c.id = id;
    c.call_type = call_type;
    c.ts_override = ts_override;
    codeplug_save_contact(index, &c);
}

// The DTMF contacts are in the EEPROM part from 0x2F88, 32 octets: the name, the code (0 - 15, 0xFF after it)
void put_dtmf_contact(int index, const char *name, const char *code)
{
    codeplug_dtmf_contact_t c;

    set_name(c.name, name);
    memset(c.code, 0xFF, sizeof(c.code));
    for (int i = 0; code[i] && (i < CODEPLUG_DTMF_CODE_LENGTH); i++) {
        c.code[i] = (uint8_t)((code[i] == '*') ? 14 : ((code[i] == '#') ? 15 : (code[i] - '0')));
    }
    fw_put(0x2F88 + (uint32_t)(index - 1) * 32u, &c, sizeof(c));
}

void codeplug_fixture(void)
{
    codeplug_channel_t c;

    fw_erase();
    codeplug_init();

    c = fm_test_channel("Simplex FM", 14652000, 14652000);
    codeplug_write_new_channel(&c); // 1
    c = dmr_test_channel("Repeater DMR", 43910000, 43010000);
    c.libre_dmr_power = 3;
    c.tot = 4;
    codeplug_write_new_channel(&c); // 2
    c = fm_test_channel("Neighbour", 14550000, 14490000);
    c.rx_tone = 885; // CTCSS 88.5 Hz
    codeplug_write_new_channel(&c); // 3

    // Contacts: TG 91, TG 3100 (in the RX group list), a private call with a TS2 override
    put_contact(1, "World", 91, CODEPLUG_CALL_GROUP, CODEPLUG_CONTACT_NO_TS_OVERRIDE);
    put_contact(2, "USA", 3100, CODEPLUG_CALL_GROUP, CODEPLUG_CONTACT_NO_TS_OVERRIDE);
    put_contact(3, "Bob", 1234567, CODEPLUG_CALL_PRIVATE, CODEPLUG_CONTACT_TS2);

    // RX group list 1 "Local" holding contact 2; the CPS writes 0 as the length of the lists not in use
    uint8_t lengths[CODEPLUG_RX_GROUPS_MAX] = {1};
    codeplug_rx_group_t group;

    memset(&group, 0, sizeof(group));
    set_name(group.name, "Local");
    group.contacts[0] = 2;
    fw_put(0x20000 + 0x8D620, lengths, sizeof(lengths));
    fw_put(0x20000 + 0x8D6A0, &group, 80);

    // APRS configuration 1 "APRS1" (magic 0x4152)
    codeplug_aprs_config_t aprs;

    memset(&aprs, 0, sizeof(aprs));
    memcpy(aprs.name, "APRS1\xFF\xFF\xFF", 8);
    aprs.magic[0] = 0x52;
    aprs.magic[1] = 0x41;
    fw_put(0x1588, &aprs, sizeof(aprs));

    put_dtmf_contact(1, "Gate", "12*#");
    put_dtmf_contact(2, "Node", "4567");

    codeplug_set_dmr_id(2345678);
    codeplug_init(); // the tables again, as at start

    // The VFOs: A on 145.000 FM, B on 433.000 DMR
    fake_vfos[0] = fm_test_channel("", 14500000, 14500000);
    memset(fake_vfos[0].name, 0xFF, CODEPLUG_NAME_LENGTH);
    fake_vfos[0].not_in_codeplug_flag = 0x01;
    fake_vfos[1] = dmr_test_channel("", 43300000, 43300000);
    memset(fake_vfos[1].name, 0xFF, CODEPLUG_NAME_LENGTH);
    fake_vfos[1].not_in_codeplug_flag = 0x03;
    codeplug_write_vfo(0, &fake_vfos[0]);
    codeplug_write_vfo(1, &fake_vfos[1]);
}

/* ---- main ---- */

#if defined(TX_SCREEN_ONLY) // the transmit screen's program (test_editors.py TX_SCREEN): the real tx_screen.c
static const scenario_t *const tables[] = {tx_screen_scenarios};
#elif defined(RADIO_INFO_ONLY) // the radio info's (RADIO_INFO), the real radio_info.c
static const scenario_t *const tables[] = {radio_info_scenarios};
#elif defined(GPS_SCREEN_ONLY) // the GPS screen's (GPS_SCREEN), the real gps_screen.c
static const scenario_t *const tables[] = {gps_screen_scenarios};
#elif defined(FM_RADIO_ONLY) // the FM radio's (FM_RADIO), the real fm_radio.c and its event hook
static const scenario_t *const tables[] = {fm_radio_scenarios};
#elif defined(SATELLITE_SCREEN_ONLY) // the satellite screen's (SATELLITE_SCREEN), with the real satellite.c
static const scenario_t *const tables[] = {satellite_screen_scenarios};
#elif defined(SCREENS_ONLY) // the CPS, hotspot, RSSI and boot screens' and the zone list's (SCREENS), the real ones
static const scenario_t *const tables[] = {cps_screen_scenarios, hotspot_screen_scenarios, rssi_screen_scenarios,
                                           boot_screen_scenarios, zone_list_scenarios};
#else
static const scenario_t *const tables[] = {channel_details_scenarios, channel_grid_scenarios, number_entry_scenarios,
                                           contacts_scenarios, options_scenarios, pin_lock_scenarios,
                                           keys_heard_scenarios, sms_scenarios,
                                           qso_panel_scenarios};
#endif

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: editors <scenario> [--no-dump]\n");
        return 2;
    }
    for (unsigned t = 0; t < sizeof(tables) / sizeof(tables[0]); t++) {
        for (const scenario_t *s = tables[t]; s->name; s++) {
            if (strcmp(s->name, argv[1]) == 0) {
                fakes_reset();
                codeplug_fixture();
                ui_unit_reset(&fake_home);
                fw_writes = 0;
                no_dump = (argc > 2) && (strcmp(argv[2], "--no-dump") == 0);
                s->run();
                printf("END %d\n", failures); // ran to the end (a known fault is matched against all of it)
                if (failures && !no_dump) {
                    screen();
                    screen_dump();
                }
                return failures ? 1 : 0;
            }
        }
    }
    printf("FAIL no scenario %s\n", argv[1]);
    return 2;
}
