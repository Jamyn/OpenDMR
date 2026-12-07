// Exercise the scan timer and keypad interface used by the channel and VFO screens.
#include <stdio.h>
#include <string.h>

#include "custom_data.h"
#include "dmr.h"
#include "dual_watch.h"
#include "flashsim.h"
#include "nxdn_radio.h"
#include "p25_radio.h"
#include "radio.h"
#include "scan.h"
#include "settings.h"
#include "systime.h"
#include "text.h"

settings_t settings;
static uint32_t now, timer;
static bool carrier, audio, scanning, sync;
static unsigned scan_ended;
static uint8_t peak;
static uint16_t samples;
static int failures;

uint32_t systime_get_ms(void) { return now; }
bool settings_valid(void) { return settings.magic_number == SETTINGS_MAGIC_NUMBER; }
void ui_timer_start(uint32_t ms) { timer = ms; }
void radio_set_scanning(bool on) { scanning = on; }
void dual_watch_scan_ended(void) { scan_ended++; }
bool radio_has_carrier(void) { return carrier; }
bool radio_audio_heard(void) { return audio; }
bool dmr_has_sync(void) { return sync; }
bool p25_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool nxdn_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool dstar_radio_heard_within(uint32_t ms); // not in dstar_radio.h before audit C-05's fix
bool m17_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool ysf_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool dstar_radio_heard_within(uint32_t ms) { (void)ms; return false; }
uint8_t radio_scan_peak(uint16_t *count) { *count = samples; return peak; }
// The scan card's texts (#382, scan_card_fill()): each by its number, "#n"
const char *text(text_id_t id)
{
    static char names[4][8];
    static int next;
    char *name = names[next++ % 4];

    snprintf(name, sizeof(names[0]), "#%d", (int)id);
    return name;
}

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static bool tick_at(scan_t *scan, scan_kind_t kind, uint32_t when)
{
    now = when;
    return scan_tick(scan, kind);
}

static void start(scan_t *scan, uint8_t mode)
{
    settings.scan_mode_pause = mode; // Persisted mode values used by the radio options menu.
    settings.scan_delay = 2;
    settings.scan_step_time = 1;
    scan_start(scan, scan_dwell_ms(SCAN_ANALOG), 1);
    check("scan starts radio scanning and schedules screen timer", scanning && timer == SCAN_TICK_MS);
}

static void analog_modes(void)
{
    scan_t scan = {0};
    carrier = true;
    start(&scan, 0); // Hold
    check("carrier ignored during retune settling", !tick_at(&scan, SCAN_ANALOG, 20) && !scan_on_signal(&scan));
    check("settled carrier waits for audio", !tick_at(&scan, SCAN_ANALOG, 30) && scan_on_signal(&scan));
    audio = true;
    check("Hold pauses on audio", !tick_at(&scan, SCAN_ANALOG, 100));
    check("Hold stays when audio continues beyond the initial delay", !tick_at(&scan, SCAN_ANALOG, 2200));
    audio = false;
    check("Hold waits just under two seconds after last heard audio", !tick_at(&scan, SCAN_ANALOG, 4190));
    check("Hold moves at the delay after last heard audio", tick_at(&scan, SCAN_ANALOG, 4200));
    scan_stop(&scan);

    now = 0;
    start(&scan, 1); // Pause
    audio = true;
    check("Pause waits on heard audio", !tick_at(&scan, SCAN_ANALOG, 30));
    check("Pause stays until its deadline", !tick_at(&scan, SCAN_ANALOG, 2020));
    check("Pause moves after two seconds even with audio", tick_at(&scan, SCAN_ANALOG, 2030));
    scan_stop(&scan);

    now = 0;
    start(&scan, 2); // Stop
    unsigned previous = scan_ended;
    check("Stop ends the scan without advancing", !tick_at(&scan, SCAN_ANALOG, 30) && !scan.active && !scanning);
    check("Stop notifies dual watch once", scan_ended == previous + 1);
    scan_stop(&scan);
    check("repeated stop does not notify again", scan_ended == previous + 1);
}

static void digital_sync(void)
{
    scan_t scan = {0};
    scan_start(&scan, scan_dwell_ms(SCAN_DMR), 1);
    samples = 4;
    peak = 50;
    check("quiet DMR step expires at its dwell", tick_at(&scan, SCAN_DMR, 50));
    scan_moved(&scan, scan_dwell_ms(SCAN_DMR));
    peak = 70;
    carrier = true;
    check("strong step waits beyond normal dwell for DMR sync", !tick_at(&scan, SCAN_DMR, 100));
    check("FM carrier alone is not DMR sync", !scan_on_signal(&scan));
    sync = true;
    check("DMR sync pauses scan to wait for audio", !tick_at(&scan, SCAN_DMR, 150) && scan_on_signal(&scan));
    check("sync without audio eventually advances", tick_at(&scan, SCAN_DMR, 2150));
}

static scan_key_t star(scan_t *scan, ui_event_type_t type)
{
    const ui_event_t event = {.key = UI_KEY_STAR, .type = type};
    return scan_key(scan, &event);
}

static void lockout(bool permanent)
{
    scan_t scan = {0};
    scan_skipped_t skipped = {0};
    carrier = audio = true;
    start(&scan, 0);
    check("receiver settles on audio before lockout", !tick_at(&scan, SCAN_ANALOG, 30) && scan_on_signal(&scan));
    check("star press keeps scan paused", star(&scan, UI_EVENT_KEY_PRESS) == SCAN_KEY_USED);
    scan_key_t action = star(&scan, permanent ? UI_EVENT_KEY_LONG : UI_EVENT_KEY_RELEASE);
    check("star duration selects temporary or saved lockout", action == (permanent ? SCAN_KEY_SKIP_SAVED : SCAN_KEY_SKIP));
    if (permanent) {
        check("release after long press is consumed", star(&scan, UI_EVENT_KEY_RELEASE) == SCAN_KEY_USED);
    } else {
        // The screen records SCAN_KEY_SKIP and uses this predicate when choosing the next channel.
        check("temporarily skipped channel is excluded", scan_skipped_add(&skipped, 7) && scan_skipped_has(&skipped, 7));
        check("other channels remain eligible", !scan_skipped_has(&skipped, 8));
        check("duplicate lockout consumes no second slot", scan_skipped_add(&skipped, 7) && skipped.count == 1);
        scan_skipped_remove(&skipped, 0);
        check("clearing lockout makes the channel eligible again", !scan_skipped_has(&skipped, 7));
    }
    check("lockout moves immediately while Hold still hears audio", tick_at(&scan, SCAN_ANALOG, 40) && scan.active);
    scan_moved(&scan, scan_dwell_ms(SCAN_ANALOG));
    check("forced advance is consumed after one step", !tick_at(&scan, SCAN_ANALOG, 50));
}

// * held on a signal (audit C-23): the scan stays on the channel heard until the release, whatever the scan delay (the
// time it stays after the audio; a long press may be set longer), and the release locks out that channel, not the next
static void star_hold(void)
{
    scan_t scan = {0};
    int position = 0; // the screen's channel: one on at each move (scan_tick() true, then scan_moved())
    carrier = true;
    audio = false;
    start(&scan, 0); // Hold
    settings.scan_delay = 0;
    check("a carrier: paused for its audio", !tick_at(&scan, SCAN_ANALOG, 30) && scan_on_signal(&scan));
    check("* on the signal: used", star(&scan, UI_EVENT_KEY_PRESS) == SCAN_KEY_USED);
    audio = true;
    for (uint32_t t = 40; t <= 300; t += SCAN_TICK_MS) {
        if (tick_at(&scan, SCAN_ANALOG, t)) {
            position++;
            scan_moved(&scan, scan_dwell_ms(SCAN_ANALOG));
        }
    }
    check("* held, the audio heard: still on the channel heard", position == 0);
    check("* released: the channel heard locked out",
          (star(&scan, UI_EVENT_KEY_RELEASE) == SCAN_KEY_SKIP) && (position == 0));
    check("then moves on", tick_at(&scan, SCAN_ANALOG, 310));
    scan_stop(&scan);

    // scan delay 1 s (the menu's least): the call ends 200 ms into the hold, * still held 2 s later
    now = 0;
    audio = true;
    start(&scan, 0); // Hold
    settings.scan_delay = 1;
    (void)tick_at(&scan, SCAN_ANALOG, 30);
    (void)star(&scan, UI_EVENT_KEY_PRESS);
    position = 0;
    for (uint32_t t = 40; t <= 2400; t += SCAN_TICK_MS) {
        audio = (t < 230);
        if (tick_at(&scan, SCAN_ANALOG, t)) {
            position++;
            scan_moved(&scan, scan_dwell_ms(SCAN_ANALOG));
        }
    }
    check("delay 1 s: * held, the call over for longer: still on the channel heard", position == 0);
    scan_stop(&scan);

    // scan delay 1 s, * held 6 s through a call: the audio keeps it there past the hold, as without *
    now = 0;
    audio = true;
    start(&scan, 0); // Hold
    settings.scan_delay = 1;
    (void)tick_at(&scan, SCAN_ANALOG, 30);
    (void)star(&scan, UI_EVENT_KEY_PRESS);
    position = 0;
    for (uint32_t t = 40; t <= 6040; t += SCAN_TICK_MS) {
        if (tick_at(&scan, SCAN_ANALOG, t)) {
            position++;
            scan_moved(&scan, scan_dwell_ms(SCAN_ANALOG));
        }
    }
    check("delay 1 s, * held 6 s in a call: still there, the release locks it out",
          (position == 0) && (star(&scan, UI_EVENT_KEY_RELEASE) == SCAN_KEY_SKIP));
    scan_stop(&scan);

    // the hold ran out (a long press set over STAR_HOLD_MS): the scan moved on, the release locks out nothing
    now = 0;
    audio = false;
    start(&scan, 1); // Pause
    settings.scan_delay = 0;
    (void)tick_at(&scan, SCAN_ANALOG, 30);
    (void)star(&scan, UI_EVENT_KEY_PRESS);
    check("the hold runs to its end", !tick_at(&scan, SCAN_ANALOG, 4990) && tick_at(&scan, SCAN_ANALOG, 5040));
    scan_moved(&scan, scan_dwell_ms(SCAN_ANALOG));
    check("moved on past the hold, then the release: nothing locked out",
          star(&scan, UI_EVENT_KEY_RELEASE) == SCAN_KEY_USED);
}

// The codeplug custom-data window starts at 128 KiB and spans 64 KiB.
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
        fprintf(stderr, "FAIL incomplete custom-data image transfer: %s\n", path);
        return false;
    }
    return true;
}

static void saved_vfo_lockouts(const char *stage, const char *image)
{
    static const uint32_t first = 14550000, second = 14652000, third = 43350000;
    static const uint8_t beep[] = {40, 2, 0, 0};
    const bool create = strcmp(stage, "create") == 0;
    flashsim_reset();
    check("simulated flash initializes", flash_init());
    if (!create && !transfer_image(image, false)) {
        failures++;
        return;
    }

    if (!create) {
        uint8_t stored[sizeof(beep)];
        check("neighboring custom-data block survived restart",
              custom_data_read(CUSTOM_DATA_TYPE_BEEP, stored, sizeof(stored)) &&
              memcmp(stored, beep, sizeof(stored)) == 0);
    }

    if (create) {
        check("blank flash begins with no saved lockouts", scan_skip_count() == 0);
        check("seed an unrelated custom-data block", custom_data_write(CUSTOM_DATA_TYPE_BEEP, beep, sizeof(beep)));
        check("save first VFO lockout", scan_skip_add(first));
        check("save second VFO lockout", scan_skip_add(second));
        check("save third VFO lockout", scan_skip_add(third));
        flashsim_reset_counters();
        check("duplicate saved lockout consumes no slot or flash writes",
              scan_skip_add(second) && scan_skip_count() == 3 && flashsim_erases == 0 && flashsim_pages == 0);
    } else if (strcmp(stage, "remove") == 0) {
        check("startup reloads all saved frequencies in order",
              scan_skip_count() == 3 && scan_skip_frequency(0) == first &&
              scan_skip_frequency(1) == second && scan_skip_frequency(2) == third);
        check("saved list misses an unrelated frequency", !scan_skip_has(14560000));
        scan_skip_remove(1);
    } else if (strcmp(stage, "clear") == 0) {
        check("startup reloads compacted list after removing the middle lockout",
              scan_skip_count() == 2 && scan_skip_frequency(0) == first && scan_skip_frequency(1) == third);
        check("removed frequency is eligible again", !scan_skip_has(second));
        scan_skip_clear();
    } else if (strcmp(stage, "verify") == 0) {
        check("startup reloads an empty list after clearing it",
              scan_skip_count() == 0 && !scan_skip_has(first) && !scan_skip_has(third));
        return;
    } else {
        check("recognized saved-lockout stage", false);
        return;
    }

    if (failures == 0 && !transfer_image(image, true)) {
        failures++;
    }
}

// Scan On Boot (#317): the home screen's enter() starts its timer, the timer starts the scan once. A screen over the
// home screen at boot (splash, PIN, FM radio) stops that timer, so enter() on its return must start it again
static void on_boot(const char *how)
{
    bool on = strcmp(how, "boot_off") != 0;

    settings.magic_number = strcmp(how, "boot_invalid") ? SETTINGS_MAGIC_NUMBER : 0;
    settings.bitfield_options = on ? SETTINGS_BIT_SCAN_ON_BOOT : 0;
    timer = 0;
    if (strcmp(how, "boot_covered") == 0) { // dual watch shown over the home screen: no scan, then or later
        scan_on_boot_enter(true);
        scan_on_boot_enter(false);
        check("dual watch: no boot scan", (timer == 0) && !scan_on_boot_take());
        return;
    }
    if (strcmp(how, "boot_fm") == 0) { // main.c: the radio starts on the FM radio
        scan_on_boot_cancel();
        scan_on_boot_enter(false);
        check("FM radio at power on: no boot scan", (timer == 0) && !scan_on_boot_take());
        return;
    }
    if ((strcmp(how, "boot_key") == 0) || (strcmp(how, "boot_knob") == 0) || (strcmp(how, "boot_release") == 0)) {
        ui_event_t ev = {0};

        ev.type = !strcmp(how, "boot_key") ? UI_EVENT_KEY_PRESS
                  : !strcmp(how, "boot_knob") ? UI_EVENT_ROTARY
                                              : UI_EVENT_KEY_RELEASE;
        scan_on_boot_enter(false);
        scan_on_boot_input(&ev); // before the boot tick
        if (ev.type == UI_EVENT_KEY_RELEASE) { // the key that closed the PIN or boot screen
            check("a release first: the boot scan still comes", scan_on_boot_take());
        } else {
            check("a press or the knob first: no boot scan", !scan_on_boot_take());
        }
        return;
    }
    if (strcmp(how, "boot_later") == 0) { // off at power on, turned on in the menu, back to the home screen
        settings.bitfield_options = 0;
        scan_on_boot_enter(false);
        settings.bitfield_options = SETTINGS_BIT_SCAN_ON_BOOT;
        scan_on_boot_enter(false);
        check("turned on after boot: waits for the next power on", (timer == 0) && !scan_on_boot_take());
        return;
    }
    scan_on_boot_enter(false);
    if (!on || (strcmp(how, "boot_invalid") == 0)) {
        check("off or settings unreadable: no timer, no scan", (timer == 0) && !scan_on_boot_take());
        return;
    }
    check("enter starts the timer", timer == SCAN_TICK_MS);
    timer = 0;
    scan_on_boot_enter(false); // the boot splash popped: enter() again
    check("enter again (overlay gone) starts the timer again", timer == SCAN_TICK_MS);
    check("the timer takes the boot scan", scan_on_boot_take());
    check("only once", !scan_on_boot_take());
    timer = 0;
    scan_on_boot_enter(false); // back from a menu
    check("back from a menu: no second boot scan", (timer == 0) && !scan_on_boot_take());
}

int main(int argc, char **argv)
{
    static const char *const boot[] = {"boot_on",    "boot_off", "boot_invalid", "boot_covered", "boot_later",
                                       "boot_fm",    "boot_key", "boot_knob",    "boot_release"};
    bool boot_named = false;
    for (size_t i = 0; (argc == 2) && (i < sizeof(boot) / sizeof(boot[0])); i++) {
        boot_named = boot_named || (strcmp(argv[1], boot[i]) == 0);
    }
    if ((argc >= 2) && (strcmp(argv[1], "star_hold") == 0)) { // [--no-dump]: testlib/known_fault.py
        star_hold();
        printf("END %d\n", failures);
        return failures != 0;
    }
    if (boot_named) { // on_boot() tells them apart by parts of the name: only these
        on_boot(argv[1]);
    } else if ((argc == 2) && (strcmp(argv[1], "analog") == 0)) {
        analog_modes();
    } else if ((argc == 2) && (strcmp(argv[1], "digital") == 0)) {
        digital_sync();
    } else if ((argc == 2) && (strcmp(argv[1], "temporary") == 0)) {
        lockout(false);
    } else if ((argc == 2) && (strcmp(argv[1], "saved") == 0)) {
        lockout(true);
    } else if (argc == 3) {
        saved_vfo_lockouts(argv[1], argv[2]);
    } else {
        return 2;
    }
    return failures != 0;
}
