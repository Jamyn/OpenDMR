// The PIN entry (src/app/pin_screen.c) and the keypad / PTT lock (lock_screen.c) with the firmware's own PIN store
// (security.c) on the simulated flash and its key map (keymap.c, SK1 + # unlocks by default): a PIN set from the
// general options (twice, at least 4 digits), the power-on PIN with its 5 tries and 30 s wait, the lock page and the
// lock PIN asked for by any key, the unlock page closing after 15 s without a key.
#include <stdlib.h>

#include "harness.h"
#include "widgets.h"
#include "lcd_fake.h"
#include "theme.h"
#include "framebuffer.h"
#include "settings_fakes.h"

#include "config_snapshot.h"
#include "keymap.h"
#include "list_screen.h"
#include "lock_screen.h"
#include "options.h"
#include "pin_screen.h"
#include "security.h"
#include "settings.h"

static void setup(void)
{
    settings.audio_prompt_mode = 1;
    settings.keypad_timer_long = 10;
    settings.keypad_timer_repeat = 3;
    config_snapshot_init();
    keymap_defaults();
    security_load();
}

static bool on(const ui_screen_t *s)
{
    return ui_top_screen() == s;
}

static const char *list_row(void)
{
    static char out[256];
    char *p;

    if (!ui_list_describe(out, sizeof(out)) || !(p = strstr(out, "row="))) {
        return "";
    }
    p += 4;
    *strchr(p, '\n') = '\0';
    return p;
}

static void go(text_id_t label)
{
    for (int i = 0; (i < 40) && (strcmp(list_row(), text(label)) != 0); i++) {
        tap(UI_KEY_DOWN);
    }
}

// What the PIN page shows: the label, the dots and the hint (or the wait)
static bool shows(const char *what)
{
    screen();
    return screen_has(what);
}

// The PIN's dots (pin_screen.c: a filled circle a place, the typed ones in the text colour, the rest faint), counted
// along the row through their centres: the typed ones; -1 unless there are SECURITY_PIN_MAX places in all
#define DOTS_Y (HEADER_LINE_Y + 6 + 43) // pin_screen.c DOTS_Y (FIELD_Y + 43)

static int dots_typed(void)
{
    int filled = 0, places = 0;
    uint16_t last = 0;

    theme_set(theme_id(0)); // the colours: all 0 without a theme
    screen();
    uint16_t typed = theme_colour(THEME_COLOUR_TEXT), faint = theme_colour(THEME_COLOUR_OFF);
    for (int32_t x = 0; x < FB_WIDTH; x++) {
        uint16_t c = lcd_pixel(x, DOTS_Y);

        if (((c == typed) || (c == faint)) && (c != last)) { // a dot starts
            places++;
            filled += (c == typed);
        }
        last = c;
    }
    return (places == SECURITY_PIN_MAX) ? filled : -1;
}

static void enter_pin(const char *digits)
{
    type(digits);
    press(UI_KEY_GREEN);
    release(UI_KEY_GREEN);
}

// The keys through the home screen's first step (lock_screen_filter()); true: the lock took the last one
static bool filtered(ui_event_type_t type, uint8_t key, uint8_t modifiers)
{
    ui_event_t ev = {.type = type, .key = key, .modifiers = modifiers};

    return lock_screen_filter(&ev);
}

// An event that is no key: what ui_task() does with the notices posted meanwhile
static void idle_event(void)
{
    ui_event_t ev = {.type = UI_EVENT_TIMER};

    (void)ui_unit_event(&ev);
}

static void sk1_hash(void)
{
    filtered(UI_EVENT_KEY_PRESS, UI_KEY_SK1, 0);
    filtered(UI_EVENT_KEY_PRESS, UI_KEY_HASH, UI_MODIFIER_SK1);
    filtered(UI_EVENT_KEY_RELEASE, UI_KEY_HASH, UI_MODIFIER_SK1);
    filtered(UI_EVENT_KEY_RELEASE, UI_KEY_SK1, 0);
}

/* ---- setting a PIN ---- */

// Power-on PIN on without a PIN: the new PIN asked twice; too short, then not the same, then right; OK keeps it on
static void set_boot(void)
{
    setup();
    ui_push(&list_screen, (void *)&general_options);
    go(TEXT_BOOT_PIN);
    tap(UI_KEY_RIGHT);
    check("no PIN yet: the PIN page", on(&pin_screen));
    check("new PIN asked", shows(text(TEXT_UI_NEW_PIN)));
    enter_pin("12");
    check("2 digits: refused, said so", on(&pin_screen) && shows(text(TEXT_UI_PIN_DIGITS)));
    check("refused with the error sound", fake_sound == SOUND_ERROR);
    type("1234567");
    check("at most 6 digits: 6 dots", dots_typed() == 6);
    tap(UI_KEY_LEFT);
    check("LEFT deletes one", dots_typed() == 5);
    for (int i = 0; i < 6; i++) {
        tap(UI_KEY_LEFT);
    }
    enter_pin("4821");
    check("confirm asked", shows(text(TEXT_UI_CONFIRM_PIN)));
    enter_pin("4822");
    check("not the same: again from the new PIN", shows(text(TEXT_UI_NEW_PIN)) && shows(text(TEXT_UI_PIN_MISMATCH)));
    check("nothing stored yet", !security_check_pin("4821") && !security_boot_pin_on());
    enter_pin("4821");
    enter_pin("4821");
    check("set: back on the list", on(&list_screen));
    check("the PIN kept, the power-on PIN on", security_check_pin("4821") && security_boot_pin_on());
    tap(UI_KEY_GREEN); // OK
    check("OK: still on", security_boot_pin_on());
    ui_push(&list_screen, (void *)&general_options);
    go(TEXT_CHANGE_PIN);
    char d[256];
    ui_list_describe(d, sizeof(d));
    check("change PIN shows ****", strstr(d, "value=****") != NULL);
    security_load();
    check("after a restart: the radio waits for it", security_boot_locked());
}

// Cancel on the options list after setting it: the power-on PIN off again (the PIN itself stays, unused)
static void set_then_cancel(void)
{
    setup();
    ui_push(&list_screen, (void *)&general_options);
    go(TEXT_LOCK_PIN);
    tap(UI_KEY_RIGHT);
    enter_pin("0007");
    enter_pin("0007");
    check("lock PIN on", security_lock_pin_on());
    tap(UI_KEY_RED); // Cancel
    check("Cancel: lock PIN off again", !security_lock_pin_on() && !security_has_pin());
    security_load();
    check("Cancel: off after a restart too", !security_lock_pin_on());
    check("the PIN itself kept (Cancel puts back the switches)", security_check_pin("0007"));
}

// Back on the new PIN page: nothing set, the flag stays off, the options list under it still there
static void set_back(void)
{
    setup();
    ui_push(&list_screen, (void *)&general_options);
    go(TEXT_BOOT_PIN);
    tap(UI_KEY_RIGHT);
    check("the PIN page open", on(&pin_screen));
    type("99");
    tap(UI_KEY_RED);
    check("back: the list", on(&list_screen) && (ui_arg() == (void *)&general_options) &&
                                (strcmp(list_row(), text(TEXT_BOOT_PIN)) == 0));
    check("nothing set", !security_has_pin() && !security_check_pin("9999"));
    tap(UI_KEY_LEFT);
    check("LEFT on the row: off stays off, no PIN page", on(&list_screen) && !security_boot_pin_on() &&
                                                             (strcmp(list_row(), text(TEXT_BOOT_PIN)) == 0));
}

// The flash write failing: the error shown, the new PIN asked again, nothing on
static void set_flash_fails(void)
{
    setup();
    ui_push(&pin_screen, PIN_SCREEN_SET_BOOT);
    enter_pin("1357");
    fw_fails = true;
    enter_pin("1357");
    fw_fails = false;
    check("the error", on(&pin_screen) && shows(text(TEXT_ERROR)) && shows(text(TEXT_UI_NEW_PIN)));
    check("nothing on", !security_boot_pin_on() && !security_check_pin("1357"));
}

// The PIN written, then its switch not (the next flash write fails): the switch stays off, so the error, not the
// ACK; after a restart the PIN is there and the switch off
static void set_flag_write_fails(void)
{
    int writes;

    setup();
    writes = fw_writes;
    check("a PIN alone written", security_set_pin("2580"));
    writes = fw_writes - writes; // what writing a PIN takes
    fw_erase();
    setup();
    ui_push(&list_screen, (void *)&general_options);
    go(TEXT_BOOT_PIN);
    tap(UI_KEY_RIGHT);
    enter_pin("2580");
    fake_sound = NULL;
    int before = fw_writes;
    fw_fail_after = writes;
    enter_pin("2580");
    fw_fail_after = -1;
    const int16_t *heard = fake_sound;
    check_int("the PIN written", fw_writes - before, writes);
    check_int("the switch's write tried, and refused", fw_refused, 1);
    check("the error or the known ACK, not silence", (heard == SOUND_ERROR) || (heard == SOUND_ACK));
    check("the switch did not stay on", !security_boot_pin_on());
    security_load();
    check("after a restart: the PIN written, the switch off", security_check_pin("2580") && !security_boot_pin_on());
    check("so the error, not the ACK", heard == SOUND_ERROR);
}

/* ---- the power-on PIN ---- */

static void with_pin(const char *digits, bool boot, bool lock)
{
    setup();
    check("the PIN set", security_set_pin(digits));
    security_set_boot_pin(boot);
    security_set_lock_pin(lock);
    security_load();
}

// 5 wrong in a row: 30 s to wait, the right PIN refused meanwhile; then it opens. Back clears, it never leaves.
static void boot_tries(void)
{
    with_pin("2468", true, false);
    check("held at start", security_boot_locked() && security_secured());
    ui_push(&pin_screen, PIN_SCREEN_BOOT);
    screen();
    check("no back key on the power-on PIN", strcmp(soft_right(), "") == 0);
    type("24");
    tap(UI_KEY_RED);
    check("back: cleared, still here", on(&pin_screen) && (dots_typed() == 0));
    for (int i = 0; i < 5; i++) {
        enter_pin("1111");
    }
    check("5 wrong: still held", security_boot_locked());
    char wait[48];
    snprintf(wait, sizeof(wait), text(TEXT_UI_PIN_WAIT), 30u);
    check("the wait shown", shows(wait));
    enter_pin("2468");
    check("the right PIN refused while waiting", security_boot_locked() && on(&pin_screen));
    check("its digits kept for after the wait", (dots_typed() == 4));
    fake_advance_ms(30000);
    tap(UI_KEY_GREEN);
    check("after the wait, OK: open", !security_boot_locked() && !security_secured());
    check("the page gone", !on(&pin_screen));
}

// After the wait, each wrong PIN brings another (the count kept until the power off); a right one clears it
static void boot_wait_again(void)
{
    char wait[48];

    snprintf(wait, sizeof(wait), text(TEXT_UI_PIN_WAIT), 30u);
    with_pin("2468", true, false);
    ui_push(&pin_screen, PIN_SCREEN_BOOT);
    for (int i = 0; i < 5; i++) {
        enter_pin("1111");
    }
    for (int i = 0; i < 20; i++) {
        fake_advance_ms(30000);
        enter_pin("1111");
        check("each wrong one after a wait: another wait", shows(wait));
    }
    enter_pin("2468");
    check("the right one during the wait: still held", security_boot_locked());
    fake_advance_ms(30000);
    tap(UI_KEY_GREEN);
    check("then open", !security_boot_locked());
}

// The count of wrong tries in a row is a uint8_t: after 255 of them (5 free, then one each 30 s: 2 h) it starts at 0
// again and 4 more go through without a wait
static void boot_wrong_wraps(void)
{
    with_pin("2468", true, false);
    ui_push(&pin_screen, PIN_SCREEN_BOOT);
    for (int i = 0; i < 255; i++) {
        enter_pin("1111");
        fake_advance_ms(30000);
    }
    enter_pin("1111"); // the 256th
    char wait[48];
    snprintf(wait, sizeof(wait), text(TEXT_UI_PIN_WAIT), 30u);
    check("the 256th wrong PIN: a wait", shows(wait));
    enter_pin("2468");
    check("the right PIN refused during it", security_boot_locked());
}

/* ---- the lock ---- */

// Without a lock PIN: locked a moment ("Locked", how to unlock), the keys and the knob taken, SK1 + # unlocks
static void lock_plain(void)
{
    text_id_t line1 = TEXT_COUNT;
    const char *line2;

    setup();
    lock_screen_lock(true, false);
    idle_event(); // the notice it posted is taken, as by ui_task()
    check("locked, the PTT not", lock_screen_is_keypad_locked() && !lock_screen_is_ptt_locked());
    check("\"Locked\" and the hint", ui_unit_notice(&line1, &line2) && (line1 == TEXT_LOCKED) && line2 &&
                                           (strcmp(line2, "SK1+# to unlock") == 0)); // the unlock keys (#409)
    screen();
    check("the hint under it", screen_has("SK1+# to unlock")); // the default unlock keys and TEXT_TO_UNLOCK (#409)
    check("not secured (no lock PIN)", !security_secured());
    check("a key taken", filtered(UI_EVENT_KEY_PRESS, digit_key(5), 0) && filtered(UI_EVENT_KEY_RELEASE, digit_key(5), 0));
    check("the knob taken", filtered(UI_EVENT_ROTARY, 0, 0));
    check("the PTT free", !filtered(UI_EVENT_KEY_PRESS, UI_KEY_PTT, 0));
    sk1_hash();
    check("SK1 + #: unlocked", !lock_screen_is_keypad_locked());
    check("then keys pass", !filtered(UI_EVENT_KEY_PRESS, digit_key(5), 0));
    // the PTT alone
    lock_screen_lock(false, true);
    check("PTT locked: the PTT taken", filtered(UI_EVENT_KEY_PRESS, UI_KEY_PTT, 0) && lock_screen_is_ptt_locked());
    check("PTT locked: the keys pass", !filtered(UI_EVENT_KEY_PRESS, digit_key(5), 0));
    lock_screen_lock(false, false);
    check("unlocked", !lock_screen_is_ptt_locked());
}

// With the lock PIN: the lock page stays (the clock), the PTT locked too; a digit starts the PIN with it typed;
// the right PIN unlocks; 15 s without a key closes the PIN page, back to the lock
static void lock_with_pin(void)
{
    with_pin("5678", false, true);
    lock_screen_lock(true, false);
    check("the lock page stays", !on(&fake_home) && lock_screen_is_ptt_locked() && security_secured());
    check("the clock on it", shows("12:00") && shows(text(TEXT_LOCKED)));
    timer();
    check("the page still there after its timer", !on(&fake_home) && !on(&pin_screen));
    tap(digit_key(5));
    check("a digit: the PIN page", on(&pin_screen));
    check("that digit typed", dots_typed() == 1);
    fake_advance_ms(15000);
    timer();
    check("15 s without a key: back to the lock", !on(&pin_screen) && lock_screen_is_keypad_locked());
    tap(digit_key(1));
    tap(UI_KEY_LEFT); // the 1 out
    type("5678");
    tap(UI_KEY_GREEN);
    check("right PIN: unlocked", !lock_screen_is_keypad_locked() && !lock_screen_is_ptt_locked());
    check("not secured", !security_secured());
}

// At start with the lock PIN on (not the power-on one): locked from the first moment
static void lock_at_start(void)
{
    with_pin("1111", false, true);
    check("the lock page at start", lock_screen_start() != NULL);
    check("locked", lock_screen_is_keypad_locked() && lock_screen_is_ptt_locked() && security_secured());
    lock_screen_unlock();
    with_pin("1111", true, true);
    check("with the power-on PIN: that one, no lock page", lock_screen_start() == NULL);
    with_pin("1111", false, false);
    check("no PIN on: no lock page", lock_screen_start() == NULL);
}

const scenario_t pin_lock_scenarios[] = {
    {"pl_set_boot", set_boot},
    {"pl_set_cancel", set_then_cancel},
    {"pl_set_back", set_back},
    {"pl_set_flash_fails", set_flash_fails},
    {"pl_set_flag_write_fails", set_flag_write_fails},
    {"pl_boot_tries", boot_tries},
    {"pl_boot_wait_again", boot_wait_again},
    {"pl_boot_wrong_wraps", boot_wrong_wraps},
    {"pl_lock_plain", lock_plain},
    {"pl_lock_with_pin", lock_with_pin},
    {"pl_lock_at_start", lock_at_start},
    {NULL, NULL},
};
