// The key settings page (src/app/key_settings.c) with the firmware's key map (keymap.c) kept through our own data
// block (custom_data, in RAM here: a saved map reads back after a "restart"), and the last heard list
// (last_heard_screen.c) on the firmware's own list (last_heard.c): the rows, the moves without wrapping, a call
// chosen to transmit to, the list cleared.
#include <stdlib.h>

#include "harness.h"
#include "settings_fakes.h"

#include "custom_data.h"
#include "key_settings.h"
#include "keymap.h"
#include "last_heard.h"
#include "last_heard_screen.h"
#include "settings.h"

static char described[256];

static const char *field(const char *key)
{
    if (!key_settings_describe(described, sizeof(described))) {
        return "";
    }
    return described_field(described, key);
}

static bool same(keymap_binding_t a, keymap_binding_t b)
{
    return (a.key == b.key) && (a.modifiers == b.modifiers) && ((a.long_press != 0) == (b.long_press != 0));
}

static const char *formatted(keymap_action_t action)
{
    static char out[32];

    keymap_format(keymap_binding(action), out, sizeof(out));
    return out;
}

static void send_key(ui_event_type_t type, uint8_t key, uint8_t modifiers, bool long_press)
{
    ui_event_t ev = {.type = type, .key = key, .modifiers = modifiers, .long_press = long_press};

    beep = ui_unit_event(&ev);
}

// SK2 held, key tapped, SK2 let go: as the keypad sends a combination; the beep of the key's release
static const int16_t *sk2_with(uint8_t key)
{
    const int16_t *heard;

    send_key(UI_EVENT_KEY_PRESS, UI_KEY_SK2, 0, false);
    send_key(UI_EVENT_KEY_PRESS, key, UI_MODIFIER_SK2, false);
    send_key(UI_EVENT_KEY_RELEASE, key, UI_MODIFIER_SK2, false);
    heard = beep;
    send_key(UI_EVENT_KEY_RELEASE, UI_KEY_SK2, 0, false);
    return heard;
}

static void open_keys(void)
{
    keymap_defaults();
    ui_push(&key_settings_screen, (void *)1);
}

/* ---- key settings ---- */

// A new key for the first action: green, then the keys; the action that had them loses them, said on the page;
// leaving saves it and it reads back after a restart
static void ks_capture(void)
{
    open_keys();
    check_str("first row", field("row"), text(keymap_action_name(KEYMAP_NUMBER_ENTRY)));
    check_str("its keys", field("value"), "#");
    check_int("one row per action and Defaults", atoi(field("count")), KEYMAP_ACTIONS);
    tap(UI_KEY_GREEN);
    check_str("waiting for the keys", field("value"), text(TEXT_KEY_PRESS_NEW));
    check("taken: the ACK", sk2_with(UI_KEY_HASH) == SOUND_ACK);
    check_str("number entry on SK2 + #", formatted(KEYMAP_NUMBER_ENTRY), "SK2+#");
    check("the contact list lost them", keymap_binding(KEYMAP_CONTACT_LIST).key == UI_KEY_COUNT);
    screen();
    char lost[64];
    snprintf(lost, sizeof(lost), "%s: %s", text(TEXT_KEY_TAKEN_FROM), text(keymap_action_name(KEYMAP_CONTACT_LIST)));
    check("\"Taken from\" shown", screen_has(lost));
    tap(UI_KEY_DOWN);
    screen();
    check("moving on: the note gone", !screen_has(lost));
    check_int("nothing saved before leaving", fake_custom_writes, 0);
    tap(UI_KEY_RED);
    check("back", ui_top_screen() == &fake_home);
    check_int("saved when left", fake_custom_writes, 1);
    keymap_defaults();
    keymap_load();
    check_str("after a restart: still SK2 + #", formatted(KEYMAP_NUMBER_ENTRY), "SK2+#");
    check("and the contact list still without", keymap_binding(KEYMAP_CONTACT_LIST).key == UI_KEY_COUNT);
}

// Refused (the error, the old keys kept): green, the PTT, UP / DOWN and digits alone, a side key held alone; red
// during the capture keeps the old keys and does not leave
static void ks_refused(void)
{
    static const uint8_t refused[] = {UI_KEY_GREEN, UI_KEY_PTT, UI_KEY_UP, UI_KEY_DOWN, UI_KEY_0, UI_KEY_7};
    // (no key beep on the PTT's release: its error is heard on the next key, ks_refused_beeps)

    open_keys();
    keymap_binding_t before = keymap_binding(KEYMAP_NUMBER_ENTRY);
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        char what[48];

        tap(UI_KEY_GREEN);
        tap(refused[i]);
        snprintf(what, sizeof(what), "key %u refused: the error", refused[i]);
        check(what, (refused[i] == UI_KEY_PTT) || (beep == SOUND_ERROR));
        check("the old keys kept", same(keymap_binding(KEYMAP_NUMBER_ENTRY), before));
        check("no longer waiting", strcmp(field("value"), "#") == 0);
    }
    tap(UI_KEY_GREEN);
    send_key(UI_EVENT_KEY_PRESS, UI_KEY_SK1, 0, false);
    send_key(UI_EVENT_KEY_LONG, UI_KEY_SK1, 0, false);
    send_key(UI_EVENT_KEY_RELEASE, UI_KEY_SK1, 0, true);
    check("a side key held alone: the old keys kept", same(keymap_binding(KEYMAP_NUMBER_ENTRY), before));
    check_str("a side key held alone: no longer waiting", field("value"), "#");
    tap(UI_KEY_GREEN);
    tap(UI_KEY_RED);
    check("red while waiting: still on the page", ui_top_screen() == &key_settings_screen);
    check("red while waiting: the old keys", same(keymap_binding(KEYMAP_NUMBER_ENTRY), before));
    check_str("not waiting", field("value"), "#");
    tap(UI_KEY_RED);
    check_int("nothing changed: nothing saved", fake_custom_writes, 0);
}

// The error of a refused key is heard when it is refused, not on the next key: either as the key beep of that event
// or played by the page itself. ui.c plays the key beep on a short release, a long press or a knob step, never for
// the PTT: the page's ui_key_beep(SOUND_ERROR) for the PTT, or for a side key's long release, waits for the next key.
static bool error_heard(void)
{
    return (beep == SOUND_ERROR) || (fake_sound == SOUND_ERROR);
}

static void ks_refused_ptt_beep(void)
{
    open_keys();
    tap(UI_KEY_GREEN);
    fake_sound = NULL;
    tap(UI_KEY_PTT);
    bool now = error_heard();
    fake_sound = NULL;
    tap(UI_KEY_DOWN);
    check("PTT refused: the error then, not on the next key", now && !error_heard());
}

static void ks_refused_side_beep(void)
{
    open_keys();
    tap(UI_KEY_GREEN);
    fake_sound = NULL;
    send_key(UI_EVENT_KEY_PRESS, UI_KEY_SK1, 0, false);
    send_key(UI_EVENT_KEY_LONG, UI_KEY_SK1, 0, false);
    send_key(UI_EVENT_KEY_RELEASE, UI_KEY_SK1, 0, true);
    bool now = error_heard();
    fake_sound = NULL;
    tap(UI_KEY_DOWN);
    check("SK1 held alone: the error then, not on the next key", now && !error_heard());
}

// A long press and a side key alone are taken as such; a digit with SK2 too
static void ks_long_and_side(void)
{
    open_keys();
    tap(UI_KEY_GREEN);
    send_key(UI_EVENT_KEY_PRESS, UI_KEY_STAR, 0, false);
    send_key(UI_EVENT_KEY_LONG, UI_KEY_STAR, 0, false);
    send_key(UI_EVENT_KEY_RELEASE, UI_KEY_STAR, 0, true);
    char held[32];
    snprintf(held, sizeof(held), "* %s", text(TEXT_KEY_HELD));
    check_str("* held, as shown", field("value"), held);
    keymap_binding_t b = keymap_binding(KEYMAP_NUMBER_ENTRY);
    check("a long press of *", (b.key == UI_KEY_STAR) && b.long_press && !b.modifiers);
    check("the timeslot clear (* held) lost it", keymap_binding(KEYMAP_TS_CLEAR).key == UI_KEY_COUNT);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_GREEN);
    send_key(UI_EVENT_KEY_PRESS, UI_KEY_SK1, 0, false);
    send_key(UI_EVENT_KEY_RELEASE, UI_KEY_SK1, 0, false);
    b = keymap_binding(KEYMAP_CONTACT_LIST);
    check("SK1 alone", (b.key == UI_KEY_SK1) && !b.modifiers && !b.long_press);
    check("the FM radio (SK1 alone) lost it", keymap_binding(KEYMAP_FM_RADIO).key == UI_KEY_COUNT);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_GREEN);
    sk2_with(UI_KEY_7);
    b = keymap_binding(KEYMAP_REVERSE_REPEATER);
    check("SK2 + 7", (b.key == UI_KEY_7) && (b.modifiers == UI_MODIFIER_SK2));
}

// The rows: around from the first to Defaults and back; the knob too. Defaults puts every key back (the one changed
// and the one that lost its keys to it), over a changed map already saved, and is saved so
static void ks_defaults(void)
{
    open_keys();
    tap(UI_KEY_GREEN);
    sk2_with(UI_KEY_HASH);
    check("the contact list lost SK2+#", keymap_binding(KEYMAP_CONTACT_LIST).key == UI_KEY_COUNT);
    tap(UI_KEY_RED);
    check_int("the changed map saved", fake_custom_writes, 1);
    ui_push(&key_settings_screen, (void *)1); // again, with that map
    tap(UI_KEY_UP);
    check_str("UP from the first: Defaults", field("row"), text(TEXT_KEY_DEFAULTS));
    check_str("Defaults has no keys shown", field("value"), "");
    tap(UI_KEY_DOWN);
    check_str("DOWN from Defaults: the first", field("row"), text(keymap_action_name(KEYMAP_NUMBER_ENTRY)));
    rotary(KEYMAP_ACTIONS - 1);
    check_str("the knob around to Defaults", field("row"), text(TEXT_KEY_DEFAULTS));
    tap(UI_KEY_GREEN);
    check("Defaults: the ACK", beep == SOUND_ACK);
    uint32_t stored = 0;
    check_str("number entry back on #", formatted(KEYMAP_NUMBER_ENTRY), "#");
    check_str("the contact list back on SK2+#", formatted(KEYMAP_CONTACT_LIST), "SK2+#");
    tap(UI_KEY_RED);
    check_int("Defaults saved", fake_custom_writes, 2);
    check("a key map block stored", custom_data_find(CUSTOM_DATA_TYPE_KEYMAP, &stored) && (stored > 0));
    // keymap.c's block: a uint32_t version, then 4 bytes (key, modifiers, long, 0) for each action from 0
    uint8_t block[256] = {0};
    uint32_t version = 0;
    check("read at its size", (stored <= sizeof(block)) && custom_data_read(CUSTOM_DATA_TYPE_KEYMAP, block, stored));
    memcpy(&version, block, sizeof(version));
    // keymap.c: KEYMAP_VERSION 10, KEYMAP_SLOTS 32 ("a block keeps its size"): a change there comes here too
    check_int("the block's size: version and 32 slots", (long)stored, 4 + (4 * 32));
    check_int("the version keymap_load() reads as current", (long)version, 10);
    const uint8_t *number_entry = block + 4 + (4 * KEYMAP_NUMBER_ENTRY), *contacts = block + 4 + (4 * KEYMAP_CONTACT_LIST);
    check("stored: number entry #", (number_entry[0] == UI_KEY_HASH) && !number_entry[1] && !number_entry[2]);
    check("stored: the contact list SK2+#, short", (contacts[0] == UI_KEY_HASH) && (contacts[1] == UI_MODIFIER_SK2) &&
                                                       !contacts[2]);
    keymap_binding_t other = {.key = UI_KEY_9, .modifiers = UI_MODIFIER_SK2};
    keymap_set(KEYMAP_NUMBER_ENTRY, other); // RAM only: the restart reads the saved map
    other.key = UI_KEY_8;
    keymap_set(KEYMAP_CONTACT_LIST, other);
    keymap_load();
    check_str("after a restart: number entry on #", formatted(KEYMAP_NUMBER_ENTRY), "#");
    check_str("after a restart: the contact list on SK2+#", formatted(KEYMAP_CONTACT_LIST), "SK2+#");
}

// Switched off on the page after a change: saved by the power off, once
static void ks_power_off(void)
{
    open_keys();
    tap(UI_KEY_GREEN);
    sk2_with(UI_KEY_9);
    fw_power_off();
    check_int("saved at power off", fake_custom_writes, 1);
    fw_power_off();
    check_int("not twice", fake_custom_writes, 1);
    tap(UI_KEY_RED);
    check_int("nor when left after it", fake_custom_writes, 1);
}

/* ---- last heard ---- */

// Where a drawn text starting so is: its y (-1: not drawn), the whole text
static int y_of(const char *starts, const char **whole)
{
    for (int i = 0; i < shown_count; i++) {
        if (strncmp(shown[i].text, starts, strlen(starts)) == 0) {
            if (whole) {
                *whole = shown[i].text;
            }
            return shown[i].y;
        }
    }
    return -1;
}

// The rows: the most recent first, the talk group and timeslot, a private call to me or to another, the place
static void lh_rows(void)
{
    uint32_t own = codeplug_get_dmr_id();
    char want[64];

    settings.location_lat = 0x7F000000UL; // never set (position.c LOCATION_UNSET): a caller's place as coordinates
    ui_push(&last_heard_screen, NULL);
    screen();
    check("empty: said so", screen_has(text(TEXT_LIST_EMPTY)));
    last_heard_add(3101111, 91, 0, "VE3AAA Ann");
    last_heard_add(3102222, (LAST_HEARD_PC_FLAG << 24) | own, 1, "VE3BBB Bob");
    last_heard_add(3103333, (LAST_HEARD_PC_FLAG << 24) | 3109999, LAST_HEARD_TS_UNKNOWN, NULL);
    last_heard_set_location(3101111, 4365000, -7938000);
    screen();
    check("the title counts them", screen_has("1/3"));
    // each caller, then its line under it, the most recent at the top
    int y1 = y_of("ID:3103333", NULL), y2 = y_of("VE3BBB", NULL), y3 = y_of("VE3AAA", NULL);
    check("most recent first: the unnamed one, by its ID, then Bob, then Ann", (y1 >= 0) && (y1 < y2) && (y2 < y3));
    snprintf(want, sizeof(want), "%s 3109999", text(TEXT_PRIVATE_CALL));
    check("row 1: a private call to another, no timeslot (P25)", screen_has(want) && (y_of(want, NULL) > y1) &&
                                                                     (y_of(want, NULL) < y2));
    snprintf(want, sizeof(want), "%s %s  TS2", text(TEXT_PRIVATE_CALL), text(TEXT_UI_ME));
    check("row 2: a private call to me, TS2", screen_has(want) && (y_of(want, NULL) > y2) && (y_of(want, NULL) < y3));
    // the place as coordinates: list_view.c fit_text() cuts the line at the row's width, past the latitude here
    const char *line = "";
    char whole[80];
    snprintf(want, sizeof(want), "%s 91  TS1  43.65N", text(TEXT_TG));
    snprintf(whole, sizeof(whole), "%s 79.38W", want);
    check("row 3: the talk group, its timeslot, the place", (y_of(want, &line) > y3) &&
                                                            (strlen(line) < strlen(whole)) &&
                                                            (strncmp(line, whole, strlen(line)) == 0));
    // a shorter line: the coordinates whole
    last_heard_add(3104444, 1, LAST_HEARD_TS_UNKNOWN, "VE3DDD");
    last_heard_set_location(3104444, -3460370, -5838160);
    screen();
    snprintf(want, sizeof(want), "%s 1  34.60S 58.38W", text(TEXT_TG));
    check("a short line: the place whole", screen_has(want) && (y_of(want, NULL) > y_of("VE3DDD", NULL)));
}

// No wrapping; SK2 + DOWN the last, SK2 + UP the first; green transmits to its talk group (timeslot as heard),
// SK2 + green a private call to the caller; then home
static void lh_moves_and_tx(void)
{
    for (int i = 0; i < 6; i++) {
        last_heard_add(3100000 + (uint32_t)i, 100 + (uint32_t)i, (uint8_t)(i & 1), NULL); // 3100005 newest
    }
    ui_push(&last_heard_screen, NULL);
    tap(UI_KEY_UP);
    screen();
    check("UP on the first: stays", screen_has("1/6"));
    sk2_tap(UI_KEY_DOWN);
    screen();
    check("SK2 + DOWN: the last", screen_has("6/6"));
    tap(UI_KEY_DOWN);
    screen();
    check("DOWN on the last: stays", screen_has("6/6"));
    sk2_tap(UI_KEY_UP);
    tap(UI_KEY_DOWN);
    screen();
    check("SK2 + UP, DOWN: the second", screen_has("2/6"));
    tap(UI_KEY_GREEN); // the second most recent: 3100004 on TG 104, TS1
    check("green: its talk group", (fake_tx_id == 104) && !fake_tx_private && (fake_tx_sets == 1));
    check_int("green: the timeslot heard + 1", fake_tx_timeslot, 1);
    check("green: home", ui_top_screen() == &fake_home);
    ui_push(&last_heard_screen, NULL);
    sk2_tap(UI_KEY_GREEN);
    check("SK2 + green: a private call to the caller", (fake_tx_id == 3100005) && fake_tx_private);
    check_int("timeslot 2 as heard", fake_tx_timeslot, 2);
}

// # held clears the list (not with a side key); the selection back to the top
static void lh_clear(void)
{
    last_heard_add(3101111, 91, 0, NULL);
    last_heard_add(3102222, 92, 1, NULL);
    ui_push(&last_heard_screen, NULL);
    tap(UI_KEY_DOWN);
    send_key(UI_EVENT_KEY_PRESS, UI_KEY_HASH, UI_MODIFIER_SK1, false);
    send_key(UI_EVENT_KEY_LONG, UI_KEY_HASH, UI_MODIFIER_SK1, false);
    send_key(UI_EVENT_KEY_RELEASE, UI_KEY_HASH, UI_MODIFIER_SK1, true);
    check_int("SK1 + # held: kept", last_heard_count(), 2);
    hold(UI_KEY_HASH);
    check_int("# held: cleared", last_heard_count(), 0);
    screen();
    check("empty shown", screen_has(text(TEXT_LIST_EMPTY)));
    tap(UI_KEY_GREEN);
    check("green on the empty list: nothing", fake_tx_sets == 0);
    last_heard_add(3103333, 93, 0, NULL);
    screen();
    check("a new one: at the top, selected", screen_has("1/1"));
    tap(UI_KEY_RED);
    check("back", ui_top_screen() == &fake_home);
}

// The list's change as the UI task takes it: its data event to the screen on top, before any key queued after it
static void heard(void)
{
    ui_event_t ev = {.type = UI_EVENT_DATA};

    if (ui_unit_data_posted(&ev.what)) {
        beep = ui_unit_event(&ev);
    }
}

// A call moves its caller to the top (audit C-28): the highlight stays on the caller selected and green takes that
// one, not whoever the call put at the highlighted place before the screen was drawn again
static void lh_follows_caller(void)
{
    for (int i = 0; i < 6; i++) {
        last_heard_add(3100000 + (uint32_t)i, 100 + (uint32_t)i, 0, NULL); // 3100005 newest
    }
    heard();
    ui_push(&last_heard_screen, NULL);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN); // 3/6: 3100003 on TG 103
    last_heard_add(3109999, 999, 0, NULL);
    heard();
    screen();
    check("a new caller: the highlight stays on its caller", screen_has("4/7"));
    tap(UI_KEY_GREEN);
    check_int("a new caller: green takes the caller selected", (long)fake_tx_id, 103);

    ui_push(&last_heard_screen, NULL);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN); // 3/7: 3100004 on TG 104
    last_heard_add(3100004, 777, 1, NULL); // it calls again, on TG 777: to the top
    heard();
    tap(UI_KEY_GREEN);
    check_int("it called again: green takes it, on its new talk group", (long)fake_tx_id, 777);

    ui_push(&last_heard_screen, NULL); // the top one: 3100004
    last_heard_add(3108888, 888, 0, NULL);
    heard();
    tap(UI_KEY_GREEN);
    check_int("the top one selected: green takes it, not the new caller", (long)fake_tx_id, 777);
}

const scenario_t keys_heard_scenarios[] = {
    {"ks_capture", ks_capture},
    {"ks_refused", ks_refused},
    {"ks_refused_ptt_beep", ks_refused_ptt_beep},
    {"ks_refused_side_beep", ks_refused_side_beep},
    {"ks_long_and_side", ks_long_and_side},
    {"ks_defaults", ks_defaults},
    {"ks_power_off", ks_power_off},
    {"lh_rows", lh_rows},
    {"lh_moves_and_tx", lh_moves_and_tx},
    {"lh_clear", lh_clear},
    {"lh_follows_caller", lh_follows_caller},
    {NULL, NULL},
};
