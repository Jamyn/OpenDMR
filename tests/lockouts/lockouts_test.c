/*
 * The scan lockouts (src/app/lockouts.c) on the PC: the quick menu's off / temp / permanent for the current channel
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
uint8_t radio_scan_peak(uint16_t *count) { *count = 0; return 0; }

// The P25 talk group followed (p25_radio.c) and the beep a key chose (ui.c): recorded
static uint16_t followed_tg, dropped_tg;
uint16_t p25_radio_followed_group(void) { return followed_tg; }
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

// The quick menu on a VFO: one kind at a time; the permanent one in the flash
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

// The quick menu on a channel: temp in RAM, permanent its skip flag; the other flags of the byte kept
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

int main(int argc, char **argv)
{
    if (argc == 3) {
        restart(argv[1], argv[2]);
    } else if ((argc == 2) && (strcmp(argv[1], "vfo") == 0)) {
        vfo_lockout();
    } else if ((argc == 2) && (strcmp(argv[1], "channel") == 0)) {
        channel_lockout();
    } else if ((argc == 2) && (strcmp(argv[1], "rows") == 0)) {
        list_rows();
    } else if ((argc == 2) && (strcmp(argv[1], "many") == 0)) {
        list_many();
    } else if ((argc == 2) && (strcmp(argv[1], "picks") == 0)) {
        list_picks();
    } else {
        printf("usage: lockouts_test <scenario> | <stage> <image>\n");
        return 2;
    }
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("%s: all checks passed\n", argv[1]);
    return 0;
}
