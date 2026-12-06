// The DCS codes: the tone list (src/services/tones.c) and the tones of a channel or VFO read from the codeplug
// (src/services/codeplug.c), PC test. pytest -k dcs, or from the root:
//   gcc -O2 -Wall -Wextra -Itests/lib/c -Isrc/services -Isrc/drivers -Isrc/config -Isrc/hal
//       -Isrc/freertos/include -Isrc/freertos/portable/CK803 -o dcs_codes_test tests/codeplug/dcs_codes_test.c
//       tests/lib/c/flash_window.c tests/lib/c/critical_none.c src/services/codeplug.c src/services/tones.c
//   ./dcs_codes_test
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "codeplug.h"
#include "flash_window.h"
#include "tones.h"

// The OpenGD77 codeplug: channel 1 at 0x3790, VFO A at 0x7590, 56 octets each, little endian. Octets 16-23 the RX
// and TX frequency (BCD, 10 Hz), 32-35 the RX and TX tone (tools/debug/codeplug_zone.py writes the same). A
// stored tone: CTCSS BCD in 0.1 Hz; DCS its octal digits as hex with 0x8000 set (0x4000: inverted); 0xFFFF none.
#define CHANNEL_1 0x3790
#define VFO_A     0x7590
#define STORED_DCS(code)  (0x8000 | (code))
#define STORED_DCSI(code) (0xC000 | (code))
// ... and as the firmware gives them once read (tones.h)
#define D(code)  (TONES_DCS | (code))
#define DI(code) (TONES_DCS | TONES_DCS_INVERTED | (code))

static int failures;

static void check_tone(const char *name, uint16_t got, uint16_t want)
{
    char g[16], w[16];

    if (got != want) {
        tones_format(got, g, sizeof(g));
        tones_format(want, w, sizeof(w));
        printf("FAIL %s: %s (0x%04X), expected %s (0x%04X)\n", name, g, got, w, want);
        failures++;
    }
}

// A channel 1 or VFO A as the CPS stored it, with these RX / TX tones (stored form), on 146.520 MHz FM
static void store(uint32_t address, uint16_t rx_tone, uint16_t tx_tone)
{
    uint8_t r[56];

    memset(r, 0xFF, sizeof(r));
    memcpy(r, "Test", 4);
    static const uint8_t mhz146_52[4] = {0x00, 0x20, 0x65, 0x14}; // BCD 14652000
    memcpy(&r[16], mhz146_52, 4);
    memcpy(&r[20], mhz146_52, 4);
    r[24] = 0; // FM
    r[32] = (uint8_t)rx_tone;
    r[33] = (uint8_t)(rx_tone >> 8);
    r[34] = (uint8_t)tx_tone;
    r[35] = (uint8_t)(tx_tone >> 8);
    r[37] = 0; // no AM / SSB mode
    r[55] = 0; // squelch
    fw_erase();
    fw_put(address, r, sizeof(r));
}

static void channel_reads(const char *name, uint16_t rx_stored, uint16_t tx_stored, uint16_t rx_want, uint16_t tx_want)
{
    codeplug_channel_t c;
    char what[80];

    store(CHANNEL_1, rx_stored, tx_stored);
    memset(&c, 0, sizeof(c));
    if (!codeplug_get_channel(1, &c)) {
        printf("FAIL %s: channel 1 not read\n", name);
        failures++;
    } else {
        snprintf(what, sizeof(what), "channel %s, RX", name);
        check_tone(what, c.rx_tone, rx_want);
        snprintf(what, sizeof(what), "channel %s, TX", name);
        check_tone(what, c.tx_tone, tx_want);
    }

    store(VFO_A, rx_stored, tx_stored);
    memset(&c, 0, sizeof(c)); // nothing left over from the channel
    if (!codeplug_read_vfo(CODEPLUG_VFO_A, &c) || (c.rx_freq != 14652000)) {
        printf("FAIL %s: VFO A not read (RX %u x 10 Hz, expected 14652000)\n", name, (unsigned)c.rx_freq);
        failures++;
        return;
    }
    snprintf(what, sizeof(what), "VFO A %s, RX", name);
    check_tone(what, c.rx_tone, rx_want);
    snprintf(what, sizeof(what), "VFO A %s, TX", name);
    check_tone(what, c.tx_tone, tx_want);
}

static void in_list(uint16_t tone, bool want)
{
    char name[16];

    tones_format(tone, name, sizeof(name));
    if ((tones_position(tone) != 0) != want) {
        printf("FAIL tone list: %s is %s, expected %s\n", name, want ? "missing" : "offered",
               want ? "offered" : "not offered");
        failures++;
    }
}

static void tone_picker(void)
{
    char label[16];
    const int end = tones_count() - 1;

    for (int position = 0; position <= end; position++) {
        check_tone("picker value and position agree", (uint16_t)tones_position(tones_at(position)),
                   (uint16_t)position);
    }
    check_tone("stepping below no tone clamps", tones_step(CODEPLUG_CSS_NONE, -1), CODEPLUG_CSS_NONE);
    check_tone("first CTCSS entry is 67.0 Hz", tones_step(CODEPLUG_CSS_NONE, 1), 670);
    check_tone("stepping beyond the last DCS clamps", tones_step(DI(0x754), 1), DI(0x754));
    check_tone("position beyond picker returns no tone", tones_at(end + 1), CODEPLUG_CSS_NONE);
    check_tone("unsupported CTCSS is absent from the picker", (uint16_t)tones_position(671), 0);
    tones_format(885, label, sizeof(label));
    if (strcmp(label, "88.5Hz") != 0) {
        printf("FAIL 88.5 Hz tone label: %s\n", label);
        failures++;
    }
    tones_format(CODEPLUG_CSS_NONE, label, sizeof(label));
    if (label[0]) {
        printf("FAIL no-tone label should be empty: %s\n", label);
        failures++;
    }
}

int main(void)
{
    tone_picker();
    // va3bpf/OpenDMR#206: the list offered D345, which is not a DCS code (the standard list goes 343, 346, 351), and a
    // channel with it sent no valid code. Expected, as the maintainer put it there: "the list has D346, and a channel
    // or VFO saved with D345 is read as D346, so nothing needs to be changed in your codeplug" (fix #209).
    in_list(D(0x346), true);
    in_list(DI(0x346), true);
    in_list(D(0x345), false);
    in_list(DI(0x345), false);
    channel_reads("saved with D345N / D345I (#206)", STORED_DCS(0x345), STORED_DCSI(0x345), D(0x346), DI(0x346));

    // Its neighbours in the standard list are offered and read as they are
    in_list(D(0x343), true);
    in_list(D(0x351), true);
    channel_reads("saved with D343N / D351I", STORED_DCS(0x343), STORED_DCSI(0x351), D(0x343), DI(0x351));
    channel_reads("saved with D346N / D346I", STORED_DCS(0x346), STORED_DCSI(0x346), D(0x346), DI(0x346));

    // va3bpf/OpenDMR#378: the 104 standard codes, not OpenGD77's 83. The 21 added are offered and read as they are
    // (D455 is common on GMRS repeaters, #375); a valid octal number that is not a DCS code is still not offered
    static const uint16_t added[] = {0x036, 0x053, 0x122, 0x145, 0x212, 0x225, 0x246, 0x252, 0x255, 0x266, 0x274,
                                     0x325, 0x332, 0x356, 0x446, 0x452, 0x454, 0x455, 0x462, 0x523, 0x526};
    for (size_t i = 0; i < sizeof(added) / sizeof(added[0]); i++) {
        in_list(D(added[i]), true);
        in_list(DI(added[i]), true);
    }
    int dcs_entries = tones_position(DI(0x754)) - tones_position(D(0x023)) + 1;
    if (dcs_entries != 104 * 2) {
        printf("FAIL tone list: %d DCS entries from D023N to D754I, expected 208 (104 codes, N and I)\n", dcs_entries);
        failures++;
    }
    in_list(D(0x457), false);
    channel_reads("saved with D455N / D036I (#378)", STORED_DCS(0x455), STORED_DCSI(0x036), D(0x455), DI(0x036));

    // A CTCSS tone (BCD in the codeplug, 0.1 Hz once read) and no tone are not touched by the DCS mapping
    channel_reads("saved with 88.5 Hz / none", 0x0885, 0xFFFF, 885, CODEPLUG_CSS_NONE);

    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
