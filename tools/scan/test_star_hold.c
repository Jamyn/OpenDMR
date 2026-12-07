/*
 * The scan's * on a paused channel, on the PC (src/app/scan.c): held, the scan stays there until the release or the
 * long press, whatever the scan delay (the time it stays after the audio; a long press may be set longer). The release
 * locks out the channel * was pressed on, never one the scan moved to.
 *
 *   python -m pytest tests/firmware/test_scan_star_hold.py
 */

#include <stdio.h>

#include "scan.c"

static uint32_t now;
static bool carrier, audio;

/* ---- what scan.c calls ---- */
settings_t settings;
bool settings_valid(void) { return true; }
uint32_t systime_get_ms(void) { return now; }
void ui_timer_start(uint32_t ms) { (void)ms; }
void radio_set_scanning(bool on) { (void)on; }
void dual_watch_scan_ended(void) {}
const char *text(text_id_t id) { (void)id; return ""; }
bool custom_data_read(uint32_t type, uint8_t *data, uint32_t length) { (void)type, (void)data, (void)length; return false; }
bool custom_data_write(uint32_t type, const uint8_t *data, uint32_t length)
{
    (void)type, (void)data, (void)length;
    return false;
}
bool radio_has_carrier(void) { return carrier; }
bool radio_audio_heard(void) { return audio; }
uint8_t radio_scan_peak(uint16_t *samples) { *samples = 0; return 0; }
bool dmr_has_sync(void) { return false; }
bool p25_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool nxdn_radio_heard_within(uint32_t ms) { (void)ms; return false; }
// the M17, YSF and D-STAR receivers: scan.c may ask them too
bool m17_radio_heard_within(uint32_t ms);
bool ysf_radio_heard_within(uint32_t ms);
bool dstar_radio_heard_within(uint32_t ms);
bool m17_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool ysf_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool dstar_radio_heard_within(uint32_t ms) { (void)ms; return false; }

static int failures;
#define CHECK(cond, ...)                \
    do {                                \
        if (!(cond)) {                  \
            failures++;                 \
            printf("  FAIL: ");         \
            printf(__VA_ARGS__);        \
            printf("\n");               \
        }                               \
    } while (0)

static scan_key_t star(scan_t *scan, ui_event_type_t type)
{
    const ui_event_t ev = {.key = UI_KEY_STAR, .type = type};

    return scan_key(scan, &ev);
}

// The screen's timer from..to: a move is one channel on (scan_tick() true, then scan_moved()); the channels moved
static int run(scan_t *scan, uint32_t from, uint32_t to)
{
    int moves = 0;

    for (now = from; now <= to; now += SCAN_TICK_MS) {
        if (scan_tick(scan, SCAN_ANALOG)) {
            moves++;
            scan_moved(scan, scan_dwell_ms(SCAN_ANALOG));
        }
    }
    return moves;
}

// A carrier waiting for its audio (Hold or Pause, the scan delay in s), * pressed at 1030 ms
static void paused_star(scan_t *scan, uint8_t mode, uint8_t delay)
{
    memset(scan, 0, sizeof(*scan));
    settings.scan_mode_pause = mode;
    settings.scan_delay = delay;
    carrier = true;
    audio = false;
    now = 1000;
    scan_start(scan, scan_dwell_ms(SCAN_ANALOG), 1);
    now += SETTLE_MS;
    (void)scan_tick(scan, SCAN_ANALOG);
    CHECK(scan_on_signal(scan), "mode %u: paused on the carrier", mode);
    CHECK(star(scan, UI_EVENT_KEY_PRESS) == SCAN_KEY_USED, "mode %u: * used", mode);
}

int main(void)
{
    scan_t scan;

    for (uint8_t mode = 0; mode <= 1; mode++) { // Hold, Pause; scan delay 0
        paused_star(&scan, mode, 0);
        audio = true;
        CHECK(run(&scan, 1040, 1300) == 0, "mode %u: * held, the audio heard: it stays", mode);
        CHECK(star(&scan, UI_EVENT_KEY_RELEASE) == SCAN_KEY_SKIP, "mode %u: the release locks it out", mode);
        CHECK(run(&scan, 1310, 1310) == 1, "mode %u: then it moves on", mode);
    }

    // Hold, scan delay 1 s: the call ends 200 ms into the hold, * still held 2 s later
    paused_star(&scan, 0, 1);
    audio = true;
    CHECK(run(&scan, 1040, 1230) == 0, "delay 1 s: * held in the call: it stays");
    audio = false;
    CHECK(run(&scan, 1240, 3300) == 0, "delay 1 s: * held, the call over for longer: it stays");
    CHECK(star(&scan, UI_EVENT_KEY_RELEASE) == SCAN_KEY_SKIP, "delay 1 s: the release locks it out");

    // Hold, scan delay 1 s: * held 6 s through a call: the audio keeps it there past the hold, as without *
    paused_star(&scan, 0, 1);
    audio = true;
    CHECK(run(&scan, 1040, 7040) == 0, "delay 1 s: * held 6 s in the call: it stays");
    CHECK(star(&scan, UI_EVENT_KEY_RELEASE) == SCAN_KEY_SKIP, "delay 1 s, held 6 s: the release locks it out");

    // * held past its hold (a long press set over STAR_HOLD_MS): moved on, the release locks out nothing
    paused_star(&scan, 1, 0);
    CHECK(run(&scan, 1040, 1030 + STAR_HOLD_MS - SCAN_TICK_MS) == 0, "the hold: it stays");
    CHECK(run(&scan, 1030 + STAR_HOLD_MS, 1030 + STAR_HOLD_MS) == 1, "the hold over: it moves on");
    CHECK(star(&scan, UI_EVENT_KEY_RELEASE) == SCAN_KEY_USED, "the release then: nothing locked out");

    printf("scan * hold: %d failed\n", failures);
    return failures ? 1 : 0;
}
