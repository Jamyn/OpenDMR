/*
 * The scan's signal on the PC (src/app/scan.c found()): each digital mode by what its own receiver reports since the
 * step began (DMR its sync, P25 / NXDN / M17 / YSF / D-STAR a frame heard), not by the FM carrier, which the squelch
 * never sets on them. A step of NXDN, M17, YSF or D-STAR with a frame heard pauses the scan for its audio.
 *
 *   python -m pytest tests/firmware/test_scan_found.py
 */

#include <stdio.h>

#include "scan.c"

static uint32_t now;
static bool carrier;
static scan_kind_t heard_kind = SCAN_ANALOG; // the kind whose receiver heard a frame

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
bool radio_audio_heard(void) { return false; }
uint8_t radio_scan_peak(uint16_t *samples) { *samples = 0; return 0; }
bool dmr_has_sync(void) { return heard_kind == SCAN_DMR; }
bool p25_radio_heard_within(uint32_t ms) { (void)ms; return heard_kind == SCAN_P25; }
bool nxdn_radio_heard_within(uint32_t ms) { (void)ms; return heard_kind == SCAN_NXDN; }
bool m17_radio_heard_within(uint32_t ms) { (void)ms; return heard_kind == SCAN_M17; }
bool ysf_radio_heard_within(uint32_t ms) { (void)ms; return heard_kind == SCAN_YSF; }
bool dstar_radio_heard_within(uint32_t ms) { (void)ms; return heard_kind == SCAN_DSTAR; }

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

// A step of this kind, settled: paused (on a signal) or not, the receivers as set
static bool paused_on(scan_kind_t kind, scan_kind_t heard, bool fm_carrier)
{
    scan_t scan = {0};

    now = 1000;
    heard_kind = heard;
    carrier = fm_carrier;
    scan_start(&scan, scan_dwell_ms(kind), 1);
    now += SETTLE_MS;
    (void)scan_tick(&scan, kind);
    return scan_on_signal(&scan);
}

int main(void)
{
    static const struct {
        scan_kind_t kind;
        const char *name;
    } kinds[] = {{SCAN_DMR, "DMR"}, {SCAN_P25, "P25"}, {SCAN_NXDN, "NXDN"},
                 {SCAN_M17, "M17"}, {SCAN_YSF, "YSF"}, {SCAN_DSTAR, "D-STAR"}};

    CHECK(paused_on(SCAN_ANALOG, SCAN_ANALOG, true), "FM: a carrier pauses it");
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        scan_kind_t k = kinds[i].kind;
        scan_kind_t other = (k == SCAN_DSTAR) ? SCAN_M17 : (scan_kind_t)(k + 1);

        CHECK(scan_dwell_ms(k) >= DIGITAL_STEP_MS, "%s: a digital step", kinds[i].name);
        CHECK(paused_on(k, k, false), "%s: its receiver's frame (or sync) pauses it", kinds[i].name);
        CHECK(!paused_on(k, SCAN_ANALOG, true), "%s: an FM carrier alone does not", kinds[i].name);
        CHECK(!paused_on(k, other, false), "%s: another mode's frame does not", kinds[i].name);
    }
    printf("scan found(): %d failed\n", failures);
    return failures ? 1 : 0;
}
