// Exercise the scan timer and keypad interface used by the channel and VFO screens.
#include <stdio.h>
#include <string.h>

#include "custom_data.h"
#include "dmr.h"
#include "dual_watch.h"
#include "nxdn_radio.h"
#include "p25_radio.h"
#include "radio.h"
#include "scan.h"
#include "settings.h"
#include "systime.h"

settings_t settings;
static uint32_t now, timer;
static bool carrier, audio, scanning, sync;
static unsigned scan_ended;
static uint8_t peak;
static uint16_t samples;
static int failures;

uint32_t systime_get_ms(void) { return now; }
void ui_timer_start(uint32_t ms) { timer = ms; }
void radio_set_scanning(bool on) { scanning = on; }
void dual_watch_scan_ended(void) { scan_ended++; }
bool radio_has_carrier(void) { return carrier; }
bool radio_audio_heard(void) { return audio; }
bool dmr_has_sync(void) { return sync; }
bool p25_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool nxdn_radio_heard_within(uint32_t ms) { (void)ms; return false; }
uint8_t radio_scan_peak(uint16_t *count) { *count = samples; return peak; }

bool custom_data_read(uint32_t type, uint8_t *data, uint32_t length)
{
    (void)type;
    (void)data;
    (void)length;
    return false;
}

bool custom_data_write(uint32_t type, const uint8_t *data, uint32_t length)
{
    (void)type;
    (void)data;
    (void)length;
    return false;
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

int main(int argc, char **argv)
{
    if ((argc == 2) && (strcmp(argv[1], "analog") == 0)) {
        analog_modes();
    } else if ((argc == 2) && (strcmp(argv[1], "digital") == 0)) {
        digital_sync();
    } else if ((argc == 2) && (strcmp(argv[1], "temporary") == 0)) {
        lockout(false);
    } else if ((argc == 2) && (strcmp(argv[1], "saved") == 0)) {
        lockout(true);
    } else {
        return 2;
    }
    return failures != 0;
}
