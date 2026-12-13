// The frequency correction (src/services/freq_cal.c): its block in the window at 0x6150 (loaded, set, kept over a CPS
// sector write beside the options block at 0x6140) and the carrier's offset found in a recording of the CPU's USB
// receiver (8 kHz, the other station's carrier 1.5 kHz up), against carriers made here. The flash is an array
// (tests/lib/c/flash_window.c); trx_set_correction() is recorded. One scenario a run (tests/lib/c/scenario.c).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flash.h"
#include "flash_window.h"
#include "freq_cal.h"
#include "scenario.h"

#define BLOCK   0x6150
#define OPTIONS 0x6140 // extra_options.c's block, 16 octets, just before
#define RATE    8000
#define SAMPLES 4000 // 0.5 s, the screen's recording

static int32_t trx_ppb = 12345; // trx_set_correction()'s last
static int trx_sets;
void trx_set_correction(int32_t ppb)
{
    trx_ppb = ppb;
    trx_sets++;
}

static void put_block(uint32_t magic, int32_t ppb)
{
    uint8_t b[16];

    memset(b, 0xFF, sizeof(b));
    memcpy(b, &magic, 4);
    memcpy(b + 4, &ppb, 4);
    fw_put(BLOCK, b, sizeof(b));
}

#define MAGIC 0x4C414346 // "FCAL"

// At start: an erased block, a block in range, at both limits, past them, another magic
static void load(void)
{
    static const struct {
        bool erased;
        uint32_t magic;
        int32_t ppb;
        int32_t want;
        const char *what;
    } cases[] = {
        {true, 0, 0, 0, "erased: none"},
        {false, MAGIC, 1234, 1234, "1234 ppb"},
        {false, MAGIC, -876, -876, "-876 ppb"},
        {false, MAGIC, FREQ_CAL_PPB_MAX, FREQ_CAL_PPB_MAX, "+20 ppm, the limit"},
        {false, MAGIC, -FREQ_CAL_PPB_MAX, -FREQ_CAL_PPB_MAX, "-20 ppm, the limit"},
        {false, MAGIC, FREQ_CAL_PPB_MAX + 1, 0, "past +20 ppm: none"},
        {false, MAGIC, -FREQ_CAL_PPB_MAX - 1, 0, "past -20 ppm: none"},
        {false, 0x4C414347, 1234, 0, "another magic: none"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char what[80];

        fw_erase();
        if (!cases[i].erased) {
            put_block(cases[i].magic, cases[i].ppb);
        }
        trx_ppb = 12345;
        freq_cal_load();
        snprintf(what, sizeof(what), "%s: the correction", cases[i].what);
        check_int(what, freq_cal_ppb(), cases[i].want);
        snprintf(what, sizeof(what), "%s: to the transceiver", cases[i].what);
        check_int(what, trx_ppb, cases[i].want);
    }
    fw_erase();
    fw_fails = true;
    trx_ppb = 12345;
    freq_cal_load();
    fw_fails = false;
    check("the flash not read: none, to the transceiver as well", (freq_cal_ppb() == 0) && (trx_ppb == 0));
}

// A new correction: stored whole (the magic, the ppb, 0xFF after), in use at once; out of range or a write that
// fails: refused, the one before kept
static void set(void)
{
    uint8_t b[16];

    fw_erase();
    freq_cal_load();
    check("set 1500 ppb", freq_cal_set_ppb(1500));
    check_int("1500: in use", freq_cal_ppb(), 1500);
    check_int("1500: to the transceiver", trx_ppb, 1500);
    fw_get(BLOCK, b, sizeof(b));
    uint32_t magic;
    int32_t ppb;
    memcpy(&magic, b, 4);
    memcpy(&ppb, b + 4, 4);
    check("1500: the block stored", (magic == MAGIC) && (ppb == 1500));
    bool spare_ff = true;
    for (int i = 8; i < 16; i++) {
        spare_ff = spare_ff && (b[i] == 0xFF);
    }
    check("1500: its spare octets 0xFF", spare_ff);
    trx_ppb = 0;
    freq_cal_load();
    check_int("1500: loaded again after a restart", freq_cal_ppb(), 1500);

    int writes = fw_writes;
    int sets = trx_sets;
    check("+20.001 ppm refused", !freq_cal_set_ppb(FREQ_CAL_PPB_MAX + 1));
    check("-20.001 ppm refused", !freq_cal_set_ppb(-FREQ_CAL_PPB_MAX - 1));
    check("refused: nothing written, nothing to the transceiver", (fw_writes == writes) && (trx_sets == sets));
    check_int("refused: 1500 kept", freq_cal_ppb(), 1500);
    fw_fails = true;
    check("a write that fails: false", !freq_cal_set_ppb(-300));
    fw_fails = false;
    check("a write that fails: 1500 kept, the transceiver not changed", (freq_cal_ppb() == 1500) &&
                                                                        (trx_sets == sets));
    check("-20 ppm taken", freq_cal_set_ppb(-FREQ_CAL_PPB_MAX) && (freq_cal_ppb() == -FREQ_CAL_PPB_MAX));
    check("0 taken", freq_cal_set_ppb(0) && (freq_cal_ppb() == 0) && (trx_ppb == 0));
}

// The CPS writes the settings' sector (0x6000): the stored block put over what it sends, the octets around it (the
// options block at 0x6140 included, extra_options.c's own) left as sent; another sector untouched
static void keep(void)
{
    static uint8_t sector[FLASH_SECTOR_SIZE];

    fw_erase();
    freq_cal_load();
    check("set -2500 ppb", freq_cal_set_ppb(-2500));
    memset(sector, 0xA5, sizeof(sector));
    freq_cal_keep_block(0x5000, sector);
    freq_cal_keep_block(0x7000, sector);
    bool untouched = true;
    for (size_t i = 0; i < sizeof(sector); i++) {
        untouched = untouched && (sector[i] == 0xA5);
    }
    check("another sector: untouched", untouched);

    freq_cal_keep_block(0x6000, sector);
    uint8_t stored[16];
    fw_get(BLOCK, stored, sizeof(stored));
    check("the settings' sector: the stored block over the CPS's", memcmp(&sector[BLOCK - 0x6000], stored, 16) == 0);
    bool around = true;
    for (size_t i = 0; i < sizeof(sector); i++) {
        if ((i < (BLOCK - 0x6000)) || (i >= (BLOCK - 0x6000 + 16))) {
            around = around && (sector[i] == 0xA5);
        }
    }
    check("the octets around it as the CPS sent them (the options block at 0x6140 too)", around);
    check("the options block's last octet as sent", sector[OPTIONS - 0x6000 + 15] == 0xA5);

    fw_put(0x6000, sector, sizeof(sector));
    freq_cal_load();
    check_int("written and loaded again: -2500 kept", freq_cal_ppb(), -2500);
}

/* The estimate */

static int16_t samples[SAMPLES];
static uint32_t seed;

static double noise(void) // uniform, -0.5 .. 0.5
{
    seed = (seed * 1103515245u) + 12345u;
    return (double)((seed >> 8) & 0xFFFF) / 65536.0 - 0.5;
}

// The other station's carrier at 1500 Hz + offset, FM with a tone (0: none) at its deviation, with white noise
static void carrier(double offset, double tone, double deviation, double amplitude, double rms)
{
    double phase = 0;

    seed = 1;
    for (int i = 0; i < SAMPLES; i++) {
        double f = FREQ_CAL_TONE_HZ + offset + ((tone > 0) ? deviation * cos(2 * M_PI * tone * i / RATE) : 0);

        phase += 2 * M_PI * f / RATE;
        samples[i] = (int16_t)lrint((amplitude * cos(phase)) + (rms * sqrt(12.0) * noise()));
    }
}

static void estimate_within(const char *label, double offset, double tone, double tolerance)
{
    char what[96];
    int32_t got = 0x7FFFFFFF;

    carrier(offset, tone, 500, 8000, 300);
    snprintf(what, sizeof(what), "%s, %+.2f Hz: a carrier", label, offset);
    bool found = freq_cal_estimate(samples, SAMPLES, &got);
    check(what, found);
    if (found) {
        snprintf(what, sizeof(what), "%s, %+.2f Hz: found %+.2f Hz, within %.2f", label, offset, got / 100.0,
                 tolerance);
        check(what, fabs((got / 100.0) - offset) <= tolerance);
    }
}

// A plain carrier anywhere in the passband, and one with a CTCSS tone (its sidebands on both sides, the carrier not
// the strongest line) where they fit in 300 - 2700 Hz: within 1 Hz (the 4096 point FFT's 0.5 Hz, a little noise)
static void estimate(void)
{
    static const double offsets[] = {-1100, -512.3, -100, -12.34, 0, 0.5, 7.77, 100, 333.3, 1100};
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
        estimate_within("a plain carrier", offsets[i], 0, 1.0);
    }
    static const double ctcss_offsets[] = {-600, -100, -12.34, 0, 7.77, 333.3, 600};
    for (size_t i = 0; i < sizeof(ctcss_offsets) / sizeof(ctcss_offsets[0]); i++) {
        estimate_within("88.5 Hz CTCSS", ctcss_offsets[i], 88.5, 1.0);
        estimate_within("250.3 Hz CTCSS", ctcss_offsets[i], 250.3, 1.0);
    }
}

// Past the passband's room for the sidebands (a CTCSS carrier 1 kHz off): the spectrum is cut on one side, so the
// centre found is short of the carrier, but on its side and at least half way: the screen's next reading, after the
// correction is applied, is then within the room and right
static void estimate_edge(void)
{
    static const double offsets[] = {-1000, 1000};
    for (size_t i = 0; i < 2; i++) {
        char what[80];
        int32_t got = 0;

        carrier(offsets[i], 88.5, 500, 8000, 300);
        bool found = freq_cal_estimate(samples, SAMPLES, &got);
        snprintf(what, sizeof(what), "88.5 Hz CTCSS %+.0f Hz: on its side, at least half way (%+.2f)", offsets[i],
                 got / 100.0);
        check(what, found && ((got / 100.0) * offsets[i] > 0) && (fabs(got / 100.0) >= fabs(offsets[i]) / 2));
    }
}

// No carrier: the noise alone, and a weak one (12 dB over the noise in power, under CARRIER_MIN's 24 dB) refused; a
// recording shorter than a segment (512) refused, the offset left alone
static void estimate_none(void)
{
    int32_t got = 777;

    carrier(0, 0, 0, 0, 3000);
    check("the noise alone: no carrier", !freq_cal_estimate(samples, SAMPLES, &got));
    check_int("the noise alone: the offset left alone", got, 777);
    carrier(0, 0, 0, 3000, 3000);
    check("a carrier at the noise's level: no carrier", !freq_cal_estimate(samples, SAMPLES, &got));
    carrier(100, 0, 0, 8000, 300);
    check("511 samples: refused", !freq_cal_estimate(samples, 511, &got));
    check("512 samples: one segment, found", freq_cal_estimate(samples, 512, &got) && (abs(got - 10000) <= 1000));
}

static const scenario_t scenarios[] = {
    {"load", load},
    {"set", set},
    {"keep", keep},
    {"estimate", estimate},
    {"estimate_edge", estimate_edge},
    {"estimate_none", estimate_none},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, NULL);
}
