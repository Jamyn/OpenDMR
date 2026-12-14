/*
 * The scan lockouts (src/app/lockouts.c) on the PC: the editing screen's Lockout tile (off / temp / permanent) for the current channel
 * or VFO frequency, and the main menu's list (one row per lockout, unlock one, unlock all).
 *
 * The production scan lists (src/app/scan.c) run with the custom data store (src/services/custom_data.c) on the
 * simulated SPI flash (tests/lib/c/flashsim.c), so the saved VFO lockouts go through the real flash bytes; a
 * restart is a new process given only those bytes. The codeplug's channels (their skip flags in flag4), the home
 * screen and the UI are small fakes.
 */
#include <stdio.h>
#include <string.h>

#include "codeplug.h"
#include "custom_data.h"
#include "flashsim.h"
#include "lockouts.h"
#include "p25_lockouts.h"
#include "scan.h"
#include "settings.h"

#define FLAG4_ZONE_SKIP 0x20 // channel_details.c
#define FLAG4_ALL_SKIP  0x10
#define FLAG4_POWER     0x80 // another flag of the same byte: kept

static int failures;

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

/* ---- scan.c's needs (tests/scan/state_test.c) ---- */

settings_t settings;
uint32_t systime_get_ms(void) { return 0; }
void ui_timer_start(uint32_t ms) { (void)ms; }
bool settings_valid(void) { return true; }
void radio_set_scanning(bool on) { (void)on; }
void dual_watch_scan_ended(void) {}
bool radio_has_carrier(void) { return false; }
bool radio_audio_heard(void) { return false; }
bool dmr_has_sync(void) { return false; }
bool p25_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool nxdn_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool dstar_radio_heard_within(uint32_t ms); // not in dstar_radio.h before audit C-05's fix
bool m17_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool ysf_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool dstar_radio_heard_within(uint32_t ms) { (void)ms; return false; }
uint8_t radio_scan_peak(uint16_t *count) { *count = 0; return 0; }

// The P25 talk group followed (p25_radio.c) and the beep a key chose (ui.c): recorded
static uint16_t followed_tg, dropped_tg, held_tg;
static int holds; // p25_radio_hold() calls
uint16_t p25_radio_followed_group(void) { return followed_tg; }
void p25_radio_hold(uint16_t tg)
{
    held_tg = tg;
    holds++;
}
uint16_t p25_radio_held_group(void) { return held_tg; }
void p25_radio_drop_group(uint16_t tg) { dropped_tg = tg; }
const int16_t SOUND_KEY[] = {1, 0};
const int16_t SOUND_ACK[] = {2, 0};
const int16_t SOUND_ERROR[] = {3, 0};
static const int16_t *key_beep;
void ui_key_beep(const int16_t *melody) { key_beep = melody; }

/* ---- the codeplug's channels ---- */

static codeplug_channel_t channels[CODEPLUG_CHANNELS_MAX + 1];
static bool in_use[CODEPLUG_CHANNELS_MAX + 1];
static int writes;
static bool write_fails;

static void add_channel(int n, uint8_t flag4)
{
    memset(&channels[n], 0xFF, sizeof(channels[n].name));
    snprintf(channels[n].name, sizeof(channels[n].name), "Chan%d", n);
    channels[n].flag4 = flag4;
    in_use[n] = true;
}

bool codeplug_channel_in_use(int number)
{
    return (number >= CODEPLUG_CHANNELS_MIN) && (number <= CODEPLUG_CHANNELS_MAX) && in_use[number];
}
bool codeplug_get_channel(int number, codeplug_channel_t *channel)
{
    if (!codeplug_channel_in_use(number)) {
        return false;
    }
    *channel = channels[number];
    return true;
}
bool codeplug_write_channel(int number, const codeplug_channel_t *channel)
{
    if (write_fails || !codeplug_channel_in_use(number)) {
        return false;
    }
    writes++;
    channels[number] = *channel;
    return true;
}
void codeplug_text_name(const char *name, int length, char *out, size_t size)
{
    size_t i = 0;

    for (; (i + 1 < size) && ((int)i < length) && name[i] && ((uint8_t)name[i] != 0xFF); i++) {
        out[i] = name[i];
    }
    if (size) {
        out[i] = '\0';
    }
}

/* ---- the home screen ---- */

volatile int channel_screen_channel;
static bool vfo_home;
static codeplug_channel_t vfos[2];
static int vfo_current;

bool vfo_screen_is_home(void) { return vfo_home; }
int vfo_screen_current(void) { return vfo_current; }
codeplug_channel_t *vfo_screen_vfo(int v) { return &vfos[v & 1]; }
// As channel_screen.c skip_for_good(): the channel's Zone Skip flag written (in a zone)
bool channel_screen_lock_out(int number)
{
    codeplug_channel_t c;

    if ((number == 0) || !codeplug_get_channel(number, &c)) {
        return false;
    }
    c.flag4 |= FLAG4_ZONE_SKIP;
    return codeplug_write_channel(number, &c);
}

/* ---- the UI ---- */

static int32_t list_state; // the selected row
static int redraws;

int32_t *ui_state(void) { return &list_state; }
void ui_redraw(void) { redraws++; }
const char *text(text_id_t id)
{
    switch (id) {
        case TEXT_UNLOCK_ALL: return "Unlock all";
        case TEXT_LOCKOUT_TEMP: return "Temp";
        case TEXT_LOCKOUT_SAVED: return "Saved";
        case TEXT_ZONE_SKIP: return "Zone skip";
        case TEXT_ALL_SKIP: return "All skip";
        default: return "?";
    }
}

/* ---- helpers ---- */

#define F1 14550000u // 145.50000 MHz (10 Hz units)
#define F2 14652000u
#define F3 43350000u

static void fresh(void)
{
    flashsim_reset();
    check("simulated flash initializes", flash_init());
    memset(channels, 0, sizeof(channels));
    memset(in_use, 0, sizeof(in_use));
    scan_skipped_channels.count = 0;
    scan_skipped_frequencies.count = 0;
    vfos[0].rx_freq = F1;
    vfos[1].rx_freq = F2;
    vfo_current = 0;
    vfo_home = false;
    channel_screen_channel = 0;
    list_state = 0;
    redraws = writes = 0;
    write_fails = false;
    flashsim_busy = false;
    p25_lockouts_load(); // as at power on: the saved talk groups from the flash, none for now
    followed_tg = dropped_tg = held_tg = 0;
    holds = 0;
    key_beep = NULL;
}

static bool on_vfo(uint32_t f)
{
    vfo_home = true;
    vfo_current = 1;
    vfos[1].rx_freq = f;
    return true;
}

static void on_channel(int n)
{
    vfo_home = false;
    channel_screen_channel = n;
}

static const char *row_name(int i)
{
    static char b[40];

    lockouts_list.name(i, b, sizeof(b));
    return b;
}

static const char *row_value(int i)
{
    static char b[40];

    lockouts_list.value(i, b, sizeof(b));
    return b;
}

// The list opened (its current() reads the flagged channels), then its row count
static int open_list(void)
{
    list_state = lockouts_list.current();
    return lockouts_list.count();
}

/* ---- the scenarios ---- */

// The editing screen on a VFO: one kind at a time; the permanent one in the flash
static void vfo_lockout(void)
{
    fresh();
    on_vfo(F2);
    check("VFO: not locked out at first", lockouts_current() == LOCKOUT_OFF);
    check("VFO temp: done", lockouts_set_current(LOCKOUT_TEMP));
    check("VFO temp: shown temp, in the temp list only",
          (lockouts_current() == LOCKOUT_TEMP) && scan_skipped_has(&scan_skipped_frequencies, F2) &&
              !scan_skip_has(F2));
    check("VFO permanent: done", lockouts_set_current(LOCKOUT_PERMANENT));
    check("VFO permanent: saved, the temp one taken off",
          (lockouts_current() == LOCKOUT_PERMANENT) && scan_skip_has(F2) &&
              !scan_skipped_has(&scan_skipped_frequencies, F2) && (scan_skip_count() == 1));
    check("VFO temp again: the saved one taken off",
          lockouts_set_current(LOCKOUT_TEMP) && (lockouts_current() == LOCKOUT_TEMP) && !scan_skip_has(F2) &&
              (scan_skip_count() == 0));
    check("VFO off: in neither list",
          lockouts_set_current(LOCKOUT_OFF) && (lockouts_current() == LOCKOUT_OFF) &&
              !scan_skipped_has(&scan_skipped_frequencies, F2) && !scan_skip_has(F2));

    // another frequency is not touched
    on_vfo(F1);
    (void)lockouts_set_current(LOCKOUT_PERMANENT);
    on_vfo(F3);
    (void)lockouts_set_current(LOCKOUT_TEMP);
    on_vfo(F1);
    check("VFO: off on F1 leaves F3's temp lockout",
          lockouts_set_current(LOCKOUT_OFF) && scan_skipped_has(&scan_skipped_frequencies, F3));

    // the temp list full: not done
    fresh();
    for (uint32_t i = 0; i < SCAN_SKIPPED_MAX; i++) {
        (void)scan_skipped_add(&scan_skipped_frequencies, F3 + i);
    }
    on_vfo(F1);
    check("VFO temp with the list full: not done", !lockouts_set_current(LOCKOUT_TEMP));
    check("VFO temp with the list full: still off", lockouts_current() == LOCKOUT_OFF);
}

// The editing screen on a channel: temp in RAM, permanent its skip flag; the other flags of the byte kept
static void channel_lockout(void)
{
    fresh();
    add_channel(5, FLAG4_POWER);
    add_channel(6, 0);
    on_channel(5);
    check("channel: not locked out at first", lockouts_current() == LOCKOUT_OFF);
    check("channel temp: done, temp, flag not written",
          lockouts_set_current(LOCKOUT_TEMP) && (lockouts_current() == LOCKOUT_TEMP) &&
              scan_skipped_has(&scan_skipped_channels, 5) && !(channels[5].flag4 & (FLAG4_ZONE_SKIP | FLAG4_ALL_SKIP)));
    check("channel permanent: done", lockouts_set_current(LOCKOUT_PERMANENT));
    check("channel permanent: the skip flag written, the temp one taken off, the power flag kept",
          (lockouts_current() == LOCKOUT_PERMANENT) && (channels[5].flag4 & FLAG4_ZONE_SKIP) &&
              (channels[5].flag4 & FLAG4_POWER) && !scan_skipped_has(&scan_skipped_channels, 5));
    check("channel off: both skip flags cleared, the power flag kept",
          lockouts_set_current(LOCKOUT_OFF) && (lockouts_current() == LOCKOUT_OFF) &&
              (channels[5].flag4 == FLAG4_POWER));
    check("channel 6 untouched", channels[6].flag4 == 0);

    // All Skip (the all channels zone, the CPS): permanent too, cleared by off or temp
    channels[6].flag4 = FLAG4_ALL_SKIP;
    on_channel(6);
    check("All Skip: permanent", lockouts_current() == LOCKOUT_PERMANENT);
    check("All Skip, temp: the flag cleared, temp",
          lockouts_set_current(LOCKOUT_TEMP) && (channels[6].flag4 == 0) && (lockouts_current() == LOCKOUT_TEMP));

    // an unflagged channel: off writes nothing
    on_channel(5);
    writes = 0;
    (void)lockouts_set_current(LOCKOUT_OFF);
    check("off on a channel without a skip flag: nothing written", writes == 0);

    // no channel, or the write failing: not done
    on_channel(0);
    check("no channel: off", lockouts_current() == LOCKOUT_OFF);
    check("no channel: permanent not done", !lockouts_set_current(LOCKOUT_PERMANENT));
    on_channel(5);
    write_fails = true;
    check("the codeplug write failing: permanent not done", !lockouts_set_current(LOCKOUT_PERMANENT));
    write_fails = false;
    check("the codeplug write failing: still off", lockouts_current() == LOCKOUT_OFF);
}

// The main menu's list: temp channels, temp frequencies, saved, flagged channels, then "unlock all"
static void list_rows(void)
{
    fresh();
    check("nothing locked out: an empty list", open_list() == 0);

    add_channel(3, 0);
    add_channel(5, 0);
    add_channel(7, FLAG4_ZONE_SKIP);
    add_channel(9, FLAG4_ALL_SKIP | FLAG4_POWER);
    add_channel(11, FLAG4_POWER); // not locked out
    (void)scan_skipped_add(&scan_skipped_channels, 3);
    (void)scan_skipped_add(&scan_skipped_channels, 40); // not in the codeplug (any more)
    (void)scan_skipped_add(&scan_skipped_frequencies, F3);
    check("saved F1", scan_skip_add(F1));
    check("saved F2", scan_skip_add(F2));

    check("7 lockouts: 8 rows (and unlock all)", open_list() == 8);
    static const char *const names[] = {"Chan3", "40", "433.50000", "145.50000", "146.52000", "Chan7", "Chan9",
                                        "Unlock all"};
    static const char *const values[] = {"Temp", "Temp", "Temp", "Saved", "Saved", "Zone skip", "All skip", ""};
    for (int i = 0; i < 8; i++) {
        char what[200];

        snprintf(what, sizeof(what), "row %d: %s / %s (got %s / %s)", i, names[i], values[i], row_name(i),
                 row_value(i));
        check(what, (strcmp(row_name(i), names[i]) == 0) && (strcmp(row_value(i), values[i]) == 0));
    }
    check("the list starts on its first row", list_state == 0);
    check("the list's left key says Unlock", lockouts_list.action == TEXT_UNLOCK);

    // a flagged channel unflagged elsewhere after the list opened: its kind left blank
    channels[7].flag4 = 0;
    in_use[7] = false;
    check("a flagged row whose channel is gone: no kind", row_value(5)[0] == '\0');
}

// The list shows at most 128 flagged channels (the rest still locked out)
static void list_many(void)
{
    fresh();
    for (int n = 1; n <= 130; n++) {
        add_channel(n, FLAG4_ZONE_SKIP);
    }
    check("130 flagged channels: 128 rows and unlock all", open_list() == 129);
    check("the last flagged row is channel 128", strcmp(row_name(127), "Chan128") == 0);
}

// The menu key on a row: that one unlocked (back in the scans), the list a row less; the last row: all of them
static void list_picks(void)
{
    fresh();
    add_channel(3, 0);
    add_channel(5, 0);
    add_channel(7, FLAG4_ZONE_SKIP | FLAG4_POWER);
    add_channel(9, FLAG4_ALL_SKIP);
    (void)scan_skipped_add(&scan_skipped_channels, 3);
    (void)scan_skipped_add(&scan_skipped_channels, 5);
    (void)scan_skipped_add(&scan_skipped_frequencies, F3);
    (void)scan_skip_add(F1);
    (void)scan_skip_add(F2);
    check("8 rows", open_list() == 8);

    lockouts_list.pick(1); // Chan5, temp
    check("temp channel 5 unlocked, 3 kept",
          !scan_skipped_has(&scan_skipped_channels, 5) && scan_skipped_has(&scan_skipped_channels, 3));
    check("a row less, redrawn", (lockouts_list.count() == 7) && (redraws == 1));

    lockouts_list.pick(1); // F3, temp
    check("temp frequency unlocked", !scan_skipped_has(&scan_skipped_frequencies, F3));

    lockouts_list.pick(2); // F2, saved (rows: Chan3, F1, F2, Chan7, Chan9, all)
    check("saved F2 unlocked, F1 kept", !scan_skip_has(F2) && scan_skip_has(F1) && (scan_skip_count() == 1));

    lockouts_list.pick(2); // Chan7, flagged (rows: Chan3, F1, Chan7, Chan9, all)
    check("flagged channel 7 unlocked: its skip flags cleared, the power flag kept",
          channels[7].flag4 == FLAG4_POWER);
    check("4 rows left: Chan3, F1, Chan9, unlock all",
          (lockouts_list.count() == 4) && (strcmp(row_name(2), "Chan9") == 0));

    // the selection on the last row: kept within the shorter list
    list_state = 3;
    lockouts_list.pick(0);
    check("the selection moved up with the list", list_state == (lockouts_list.count() - 1));

    // unlock all: everything back in the scans
    (void)scan_skipped_add(&scan_skipped_channels, 3);
    (void)scan_skipped_add(&scan_skipped_frequencies, F3);
    (void)scan_skip_add(F2);
    int rows = open_list();
    list_state = rows - 1;
    lockouts_list.pick(rows - 1);
    check("unlock all: the temp lists empty",
          (scan_skipped_channels.count == 0) && (scan_skipped_frequencies.count == 0));
    check("unlock all: no saved frequency", (scan_skip_count() == 0) && !scan_skip_has(F1) && !scan_skip_has(F2));
    check("unlock all: no flagged channel", (channels[9].flag4 == 0) && (channels[7].flag4 == FLAG4_POWER));
    check("unlock all: the list empty, the selection on top", (lockouts_list.count() == 0) && (list_state == 0));
}

/* ---- P25 talk groups locked out of trunk following (src/services/p25_lockouts.c, the real one) ---- */

static bool p25_list_is(bool saved, const uint16_t *tgs, int n)
{
    if (p25_lockouts_count(saved) != n) {
        return false;
    }
    for (int i = 0; i < n; i++) {
        if (p25_lockouts_get(saved, i) != tgs[i]) {
            return false;
        }
    }
    return true;
}

#define P25_IS(saved, ...)                                                                                             \
    p25_list_is((saved), (const uint16_t[]){__VA_ARGS__}, (int)(sizeof((uint16_t[]){__VA_ARGS__}) / sizeof(uint16_t)))

// A talk group in one list at most: added to one, out of the other; 0 never; full lists refuse
static void p25_lists(void)
{
    fresh();
    check("P25: none at first", (p25_lockouts_count(false) == 0) && (p25_lockouts_count(true) == 0) &&
                                    !p25_lockouts_has(100));
    check("P25: TG 0 refused", !p25_lockouts_add(0, false) && !p25_lockouts_add(0, true) && !p25_lockouts_has(0));
    check("P25: 100 and 200 for now, 300 for good",
          p25_lockouts_add(100, false) && p25_lockouts_add(200, false) && p25_lockouts_add(300, true));
    check("P25: the lists in the order added", P25_IS(false, 100, 200) && P25_IS(true, 300));
    check("P25: has() reads both lists", p25_lockouts_has(100) && p25_lockouts_has(300) && !p25_lockouts_has(400));
    check("P25: added again: done, not twice", p25_lockouts_add(200, false) && P25_IS(false, 100, 200));
    check("P25: 100 saved: out of the temp list", p25_lockouts_add(100, true) && P25_IS(false, 200) &&
                                                      P25_IS(true, 300, 100));
    check("P25: 300 back to temp: out of the saved list", p25_lockouts_add(300, false) && P25_IS(false, 200, 300) &&
                                                              P25_IS(true, 100));
    check("P25: get past the end: 0", (p25_lockouts_get(false, 2) == 0) && (p25_lockouts_get(true, -1) == 0));
    check("P25: remove past the end: nothing", p25_lockouts_remove(false, 5) && p25_lockouts_remove(true, -1) &&
                                                   P25_IS(false, 200, 300) && P25_IS(true, 100));
    check("P25: remove the first temp", p25_lockouts_remove(false, 0) && P25_IS(false, 300) && !p25_lockouts_has(200));

    // full: the 33rd refused, the list kept
    check("P25: cleared", p25_lockouts_clear() && !p25_lockouts_count(false) && !p25_lockouts_count(true));
    bool all = true;
    for (int i = 0; i < P25_LOCKOUTS_MAX; i++) {
        all = all && p25_lockouts_add((uint16_t)(1000 + i), false);
    }
    check("P25: 32 for now", all && (p25_lockouts_count(false) == P25_LOCKOUTS_MAX));
    check("P25: the 33rd refused", !p25_lockouts_add(2000, false) && !p25_lockouts_has(2000) &&
                                       (p25_lockouts_count(false) == P25_LOCKOUTS_MAX));
    check("P25: one there already: done", p25_lockouts_add(1031, false));
    check("P25: the saved list has room: one moved there",
          p25_lockouts_add(1000, true) && (p25_lockouts_count(false) == P25_LOCKOUTS_MAX - 1) && P25_IS(true, 1000));
}

// The saved list written before the lists change: a write that fails (false) changes neither list in use
static void p25_write_fails(void)
{
    fresh();
    check("P25 write: 100 temp, 300 saved", p25_lockouts_add(100, false) && p25_lockouts_add(300, true));
    flashsim_busy = true; // the flash never ready: each write times out
    check("P25 write: a temp one needs no write", p25_lockouts_add(200, false) && P25_IS(false, 100, 200));
    check("P25 write: saving fails", !p25_lockouts_add(400, true) && !p25_lockouts_has(400) && P25_IS(true, 300));
    check("P25 write: moving 100 to saved fails, 100 still locked out for now",
          !p25_lockouts_add(100, true) && P25_IS(false, 100, 200) && P25_IS(true, 300));
    check("P25 write: removing a saved one fails, kept", !p25_lockouts_remove(true, 0) && P25_IS(true, 300));
    check("P25 write: moving 300 to temp fails, still saved",
          !p25_lockouts_add(300, false) && P25_IS(true, 300) && P25_IS(false, 100, 200));
    check("P25 write: clear fails, both kept", !p25_lockouts_clear() && P25_IS(false, 100, 200) && P25_IS(true, 300));
    check("P25 write: removing a temp one needs no write", p25_lockouts_remove(false, 1) && P25_IS(false, 100));
    // the flash after a write that timed out is not promised (custom_data.c: the sector may be erased, not written);
    // only that the lists in use are as before
    flashsim_busy = false;
}

// * on a call followed (channel_screen.c, vfo_screen.c): its talk group locked out, the call dropped, a beep
static void p25_followed(void)
{
    fresh();
    check("followed: none, the key does its own job", !lockouts_followed_group(false) && (key_beep == NULL) &&
                                                          (p25_lockouts_count(false) == 0));
    followed_tg = 500;
    check("followed: 500 for now, the key beep, dropped",
          lockouts_followed_group(false) && (key_beep == SOUND_KEY) && (dropped_tg == 500) && P25_IS(false, 500));
    dropped_tg = 0;
    check("followed: 500 for good, the acknowledgement", lockouts_followed_group(true) && (key_beep == SOUND_ACK) &&
                                                             (dropped_tg == 500) && P25_IS(true, 500) &&
                                                             (p25_lockouts_count(false) == 0));
    for (int i = 1; i < P25_LOCKOUTS_MAX; i++) {
        (void)p25_lockouts_add((uint16_t)(1000 + i), true);
    }
    followed_tg = 600;
    dropped_tg = 0;
    check("followed: saved list full, the error beep, the call kept",
          lockouts_followed_group(true) && (key_beep == SOUND_ERROR) && (dropped_tg == 0) && !p25_lockouts_has(600));
    flashsim_busy = true;
    followed_tg = 700;
    check("followed: the write fails, the error beep, the call kept",
          lockouts_followed_group(true) && (key_beep == SOUND_ERROR) && (dropped_tg == 0) && !p25_lockouts_has(700));
}

// The P25 talk group hold's key (#402): the talk group of the call followed held, the acknowledgement; again: released,
// the key beep; nothing followed and nothing held: the error beep, nothing held. Never a lockout, the call kept
static void p25_hold(void)
{
    fresh();
    check("hold: nothing followed: the error beep, nothing held",
          !lockouts_hold_followed_group() && (key_beep == SOUND_ERROR) && (holds == 0) && (held_tg == 0));
    followed_tg = 500;
    key_beep = NULL;
    check("hold: 500 followed: held, the acknowledgement",
          lockouts_hold_followed_group() && (key_beep == SOUND_ACK) && (held_tg == 500) && (holds == 1));
    check("hold: not locked out, the call kept",
          (dropped_tg == 0) && (p25_lockouts_count(false) == 0) && (p25_lockouts_count(true) == 0));
    key_beep = NULL;
    check("hold again: released, the key beep",
          lockouts_hold_followed_group() && (key_beep == SOUND_KEY) && (held_tg == 0) && (holds == 2));
    check("hold again: held again, the acknowledgement", lockouts_hold_followed_group() && (held_tg == 500));
    followed_tg = 600; // another talk group's call followed (a grant of the held one only, or one already on)
    key_beep = NULL;
    check("hold during 600's call: 500 released, not 600 held",
          lockouts_hold_followed_group() && (key_beep == SOUND_KEY) && (held_tg == 0) && (holds == 4));
    followed_tg = 700;
    (void)lockouts_hold_followed_group();
    followed_tg = 0; // between calls
    key_beep = NULL;
    check("hold between calls: 700 released, not an error",
          lockouts_hold_followed_group() && (key_beep == SOUND_KEY) && (held_tg == 0));
    check("hold: never locked out, no call dropped",
          (dropped_tg == 0) && (p25_lockouts_count(false) == 0) && (p25_lockouts_count(true) == 0));
}

// The main menu's list: the talk groups after the scan lockouts, temp then saved; picked: unlocked
static void p25_rows(void)
{
    fresh();
    (void)scan_skipped_add(&scan_skipped_frequencies, F3);
    check("rows: 100, 200 temp, 300 saved",
          p25_lockouts_add(100, false) && p25_lockouts_add(200, false) && p25_lockouts_add(300, true));
    check("rows: 4 lockouts and unlock all", open_list() == 5);
    static const char *const names[] = {"433.50000", "P25 TG 100", "P25 TG 200", "P25 TG 300", "Unlock all"};
    static const char *const values[] = {"Temp", "Temp", "Temp", "Saved", ""};
    for (int i = 0; i < 5; i++) {
        char what[200];

        snprintf(what, sizeof(what), "row %d: %s / %s (got %s / %s)", i, names[i], values[i], row_name(i),
                 row_value(i));
        check(what, (strcmp(row_name(i), names[i]) == 0) && (strcmp(row_value(i), values[i]) == 0));
    }
    lockouts_list.pick(2); // TG 200
    check("rows: TG 200 unlocked", !p25_lockouts_has(200) && P25_IS(false, 100) && (lockouts_list.count() == 4));
    flashsim_busy = true;
    key_beep = NULL;
    lockouts_list.pick(2); // TG 300, saved: the write fails
    check("rows: a saved one not unlocked when the write fails, the error beep",
          p25_lockouts_has(300) && (key_beep == SOUND_ERROR) && (lockouts_list.count() == 4));
    flashsim_busy = false;
    lockouts_list.pick(3); // unlock all
    check("rows: unlock all: the talk groups too", !p25_lockouts_count(false) && !p25_lockouts_count(true) &&
                                                       (scan_skipped_frequencies.count == 0) &&
                                                       (lockouts_list.count() == 0));
}

// At power on: a saved block that is not the list (its length, its count) read as none
static void p25_load(void)
{
    static const struct {
        uint32_t count;
        uint16_t tg[P25_LOCKOUTS_MAX];
    } good = {2, {7, 9}}, too_many = {P25_LOCKOUTS_MAX + 1, {7}};
    uint8_t short_block[8] = {1, 0, 0, 0, 7, 0};

    fresh();
    check("load: a good block written", custom_data_write(CUSTOM_DATA_TYPE_P25_LOCKOUTS, (const uint8_t *)&good,
                                                          sizeof(good)));
    p25_lockouts_load();
    check("load: 7 and 9 saved", P25_IS(true, 7, 9) && p25_lockouts_has(9));

    fresh();
    check("load: a block with a count past the list", custom_data_write(CUSTOM_DATA_TYPE_P25_LOCKOUTS,
                                                                        (const uint8_t *)&too_many, sizeof(too_many)));
    p25_lockouts_load();
    check("load: count past the list: none", (p25_lockouts_count(true) == 0) && !p25_lockouts_has(7));

    fresh();
    check("load: a block of another length", custom_data_write(CUSTOM_DATA_TYPE_P25_LOCKOUTS, short_block,
                                                               sizeof(short_block)));
    p25_lockouts_load();
    check("load: another length: none", (p25_lockouts_count(true) == 0) && !p25_lockouts_has(7));
}

// The flash's custom data area as a file between the processes (a restart)
#define CUSTOM_FLASH (FLASH_WINDOW_BASE + 0x20000u)
#define CUSTOM_SIZE  0x10000u

static bool transfer_image(const char *path, bool save)
{
    FILE *file = fopen(path, save ? "wb" : "rb");

    if (!file) {
        perror(path);
        return false;
    }
    uint8_t *bytes = flashsim_memory + CUSTOM_FLASH;
    size_t count = save ? fwrite(bytes, 1, CUSTOM_SIZE, file) : fread(bytes, 1, CUSTOM_SIZE, file);
    int result = fclose(file);

    if ((count != CUSTOM_SIZE) || (result != 0)) {
        printf("FAIL incomplete custom data image: %s\n", path);
        return false;
    }
    return true;
}

// Saved VFO lockouts kept over a power off, temp ones gone; unlock all kept too
static void restart(const char *stage, const char *image)
{
    fresh();
    if ((strcmp(stage, "create") != 0) && !transfer_image(image, false)) {
        failures++;
        return;
    }
    if (strcmp(stage, "create") == 0) {
        on_vfo(F1);
        check("create: F1 permanent", lockouts_set_current(LOCKOUT_PERMANENT));
        on_vfo(F2);
        check("create: F2 permanent", lockouts_set_current(LOCKOUT_PERMANENT));
        on_vfo(F3);
        check("create: F3 temp", lockouts_set_current(LOCKOUT_TEMP));
        check("create: 4 rows", open_list() == 4);
    } else if (strcmp(stage, "restarted") == 0) {
        on_vfo(F1);
        check("restarted: F1 still permanent", lockouts_current() == LOCKOUT_PERMANENT);
        on_vfo(F3);
        check("restarted: F3's temp lockout gone with the power", lockouts_current() == LOCKOUT_OFF);
        check("restarted: the list has F1 and F2 saved",
              (open_list() == 3) && (strcmp(row_name(0), "145.50000") == 0) &&
                  (strcmp(row_name(1), "146.52000") == 0) && (strcmp(row_value(1), "Saved") == 0));
        lockouts_list.pick(2); // unlock all
    } else if (strcmp(stage, "cleared") == 0) {
        check("cleared: nothing locked out after the restart", (open_list() == 0) && (scan_skip_count() == 0));
        return;
    } else {
        check("a known restart stage", false);
        return;
    }
    if ((failures == 0) && !transfer_image(image, true)) {
        failures++;
    }
}

// A saved VFO lockout the flash has no room for: not done, not shown, and a temp one kept
static void vfo_add_fails(void)
{
    static uint8_t filler[CUSTOM_SIZE - 100]; // leaves less than the list needs

    fresh();
    check("a block that fills the custom data", custom_data_write(0x7E570001u, filler, sizeof(filler)));
    on_vfo(F1);
    check("no room: permanent not done", !lockouts_set_current(LOCKOUT_PERMANENT));
    check("no room: still off", lockouts_current() == LOCKOUT_OFF);
    check("no room: a second try not done either", !lockouts_set_current(LOCKOUT_PERMANENT));
    check("no room: nothing in the list", scan_skip_count() == 0);
    check("temp", lockouts_set_current(LOCKOUT_TEMP));
    check("no room: temp to permanent not done", !lockouts_set_current(LOCKOUT_PERMANENT));
    check("no room: still temp", lockouts_current() == LOCKOUT_TEMP);
}

// A saved VFO lockout the flash does not let go of (no erase ends): still saved, the error beep from the list
static void vfo_remove_fails(void)
{
    fresh();
    on_vfo(F1);
    check("saved", lockouts_set_current(LOCKOUT_PERMANENT));
    flashsim_busy = true;
    check("busy: off not done", !lockouts_set_current(LOCKOUT_OFF));
    check("busy: still saved after off", lockouts_current() == LOCKOUT_PERMANENT);
    check("busy: temp not done", !lockouts_set_current(LOCKOUT_TEMP));
    check("busy: still saved after temp", lockouts_current() == LOCKOUT_PERMANENT);
    open_list();
    key_beep = NULL;
    lockouts_list.pick(0);
    check("busy: the list's row kept, the error beep", scan_skip_has(F1) && (key_beep == SOUND_ERROR));
    open_list();
    key_beep = NULL;
    lockouts_list.pick(lockouts_list.count() - 1); // unlock all
    check("busy: unlock all kept, the error beep", scan_skip_has(F1) && (key_beep == SOUND_ERROR));
    flashsim_busy = false;
    check("off once the flash is back", lockouts_set_current(LOCKOUT_OFF) && (lockouts_current() == LOCKOUT_OFF));
}

// A full saved list: not done, and a temp one kept
static void vfo_list_full(void)
{
    fresh();
    for (uint32_t i = 0; i < SCAN_SKIP_MAX; i++) {
        check("fill", scan_skip_add(F3 + i));
    }
    on_vfo(F1);
    check("full: temp", lockouts_set_current(LOCKOUT_TEMP));
    check("full: permanent not done", !lockouts_set_current(LOCKOUT_PERMANENT));
    check("full: still temp", lockouts_current() == LOCKOUT_TEMP);
}

// The talk group hold (#402) ends when the home screen's channel is another mode's (docs/manual.en.md: "it also ends
// on another channel"), not while the dual watch is on, whose paths alternate
static bool dual_watch;
bool dual_watch_is_on(void) { return dual_watch; }

static void home_channel(const codeplug_channel_t *channel)
{
#ifdef HOME_CHANNEL // lockouts.c has the rule (test_lockouts.py); without it the hold stays
    lockouts_home_channel(channel);
#else
    (void)channel;
#endif
}

static void p25_hold_channel(void)
{
    static codeplug_channel_t p25, fm;

    p25.mode = CODEPLUG_MODE_P25;
    fm.mode = CODEPLUG_MODE_FM;
    held_tg = 100;
    home_channel(&p25);
    check("a P25 channel: the hold kept", held_tg == 100);
    dual_watch = true;
    home_channel(&fm);
    home_channel(NULL);
    check("dual watch on: the hold kept", held_tg == 100);
    dual_watch = false;
    home_channel(&fm);
    check("another mode: the hold ended", held_tg == 0);
    held_tg = 100;
    home_channel(NULL);
    check("no channel: the hold ended", held_tg == 0);
}

int main(int argc, char **argv)
{
    bool ended = (argc == 3) && (strcmp(argv[2], "--no-dump") == 0); // testlib/known_fault.py

    if (ended) {
        argc = 2;
    }
    if (argc == 3) {
        restart(argv[1], argv[2]);
    } else if ((argc == 2) && (strcmp(argv[1], "vfo") == 0)) {
        vfo_lockout();
    } else if ((argc == 2) && (strcmp(argv[1], "vfo_add_fails") == 0)) {
        vfo_add_fails();
    } else if ((argc == 2) && (strcmp(argv[1], "vfo_remove_fails") == 0)) {
        vfo_remove_fails();
    } else if ((argc == 2) && (strcmp(argv[1], "vfo_list_full") == 0)) {
        vfo_list_full();
    } else if ((argc == 2) && (strcmp(argv[1], "channel") == 0)) {
        channel_lockout();
    } else if ((argc == 2) && (strcmp(argv[1], "rows") == 0)) {
        list_rows();
    } else if ((argc == 2) && (strcmp(argv[1], "many") == 0)) {
        list_many();
    } else if ((argc == 2) && (strcmp(argv[1], "picks") == 0)) {
        list_picks();
    } else if ((argc == 2) && (strcmp(argv[1], "p25_lists") == 0)) {
        p25_lists();
    } else if ((argc == 2) && (strcmp(argv[1], "p25_write_fails") == 0)) {
        p25_write_fails();
    } else if ((argc == 2) && (strcmp(argv[1], "p25_followed") == 0)) {
        p25_followed();
    } else if ((argc == 2) && (strcmp(argv[1], "p25_hold") == 0)) {
        p25_hold();
    } else if ((argc == 2) && (strcmp(argv[1], "p25_hold_channel") == 0)) {
        p25_hold_channel();
    } else if ((argc == 2) && (strcmp(argv[1], "p25_rows") == 0)) {
        p25_rows();
    } else if ((argc == 2) && (strcmp(argv[1], "p25_load") == 0)) {
        p25_load();
    } else {
        printf("usage: lockouts_test <scenario> | <stage> <image>\n");
        return 2;
    }
    if (ended) {
        printf("END %d\n", failures);
        return failures ? 1 : 0;
    }
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("%s: all checks passed\n", argv[1]);
    return 0;
}
