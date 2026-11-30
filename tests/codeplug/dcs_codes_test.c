// The DCS codes: the tone list (src/services/tones.c) and the tones of a channel or VFO read from the codeplug
// (src/services/codeplug.c), PC test. pytest -k dcs, or from the root:
//   gcc -O2 -Wall -Wextra -Itests/codeplug -Isrc/services -Isrc/drivers -Isrc/config -Isrc/hal
//       -Isrc/freertos/include -Isrc/freertos/portable/CK803 -o dcs_codes_test tests/codeplug/dcs_codes_test.c
//       tests/codeplug/flash_stub.c src/services/codeplug.c src/services/tones.c
//   ./dcs_codes_test
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "codeplug.h"
#include "flash_stub.h"
#include "tones.h"

// The OpenGD77 codeplug: channel 1 at 0x3790, VFO A at 0x7590, 56 octets each; frequencies BCD in 10 Hz, CTCSS tones
// BCD in 0.1 Hz, a DCS code its octal digits as hex with 0x8000 set (0x4000: inverted)
#define CHANNEL_1 0x3790
#define VFO_A     0x7590
#define D(code)   (TONES_DCS | (code))
#define DI(code)  (TONES_DCS | TONES_DCS_INVERTED | (code))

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
    codeplug_channel_t c;

    memset(&c, 0xFF, sizeof(c));
    memcpy(c.name, "Test", 4);
    c.rx_freq = c.tx_freq = 0x14652000;
    c.mode = 0;
    c.opendmr_mode = 0;
    c.rx_tone = rx_tone;
    c.tx_tone = tx_tone;
    c.sql = 0;
    flash_stub_erase();
    flash_stub_put(address, &c, 56);
}

static void channel_reads(const char *name, uint16_t rx_stored, uint16_t tx_stored, uint16_t rx_want, uint16_t tx_want)
{
    codeplug_channel_t c;
    char what[80];

    store(CHANNEL_1, rx_stored, tx_stored);
    if (!codeplug_get_channel(1, &c)) {
        printf("FAIL %s: channel 1 not read\n", name);
        failures++;
        return;
    }
    snprintf(what, sizeof(what), "channel %s, RX", name);
    check_tone(what, c.rx_tone, rx_want);
    snprintf(what, sizeof(what), "channel %s, TX", name);
    check_tone(what, c.tx_tone, tx_want);

    store(VFO_A, rx_stored, tx_stored);
    codeplug_read_vfo(CODEPLUG_VFO_A, &c);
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

int main(void)
{
    // va3bpf/OpenDMR#206: the list offered D345, which is not a DCS code (the standard list goes 343, 346, 351), and a
    // channel with it sent no valid code. Expected, as the maintainer put it there: "the list has D346, and a channel
    // or VFO saved with D345 is read as D346, so nothing needs to be changed in your codeplug" (fix #209).
    in_list(D(0x346), true);
    in_list(DI(0x346), true);
    in_list(D(0x345), false);
    in_list(DI(0x345), false);
    channel_reads("saved with D345N / D345I (#206)", D(0x345), DI(0x345), D(0x346), DI(0x346));

    // Its neighbours in the standard list are offered and read as they are
    in_list(D(0x343), true);
    in_list(D(0x351), true);
    channel_reads("saved with D343N / D351I", D(0x343), DI(0x351), D(0x343), DI(0x351));
    channel_reads("saved with D346N / D346I", D(0x346), DI(0x346), D(0x346), DI(0x346));

    // A CTCSS tone (BCD in the codeplug, 0.1 Hz once read) and no tone are not touched by the DCS mapping
    channel_reads("saved with 88.5 Hz / none", 0x0885, CODEPLUG_CSS_NONE, 885, CODEPLUG_CSS_NONE);

    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
