// The APRS "Send via" and the channel screen's recent callers, two settings of the extra options block
// (src/services/extra_options.c), PC test. The flash is an array (tests/codeplug/flash_stub.c). pytest -k aprs_via, or:
//   gcc -O2 -Wall -Wextra -Itests/codeplug -Isrc/services -Isrc/drivers -o aprs_via_test tests/settings/aprs_via_test.c
//       tests/codeplug/flash_stub.c src/services/extra_options.c
//   ./aprs_via_test
#include <stdio.h>
#include <string.h>

#include "dmr_sms.h"
#include "extra_options.h"
#include "flash.h"
#include "flash_stub.h"

// The block at 0x6140, 16 octets: "OPT1", the option bits, theme, APRS gateway (3), SMS format, then the octet that
// was padding until 0.10.3 (0xFF in a block written before) and is now the Send via
#define BLOCK 0x6140

static int failures;
static const char *const via_names[] = {"AFSK", "DMR", "Both"};

static void expect(const char *name, unsigned via, bool callers_hidden)
{
    unsigned got_via = extra_options_aprs_via();
    bool got_hidden = extra_option(EXTRA_OPTION_HIDE_RECENT_CALLERS);

    if (got_via != via) {
        printf("FAIL %s: Send via is %s, expected %s\n", name, (got_via <= 2) ? via_names[got_via] : "?",
               via_names[via]);
        failures++;
    }
    if (got_hidden != callers_hidden) {
        printf("FAIL %s: recent callers %s, expected %s\n", name, got_hidden ? "hidden" : "shown",
               callers_hidden ? "hidden" : "shown");
        failures++;
    }
}

static void restart(void)
{
    extra_options_load();
}

// A block as the firmware before 0.10.3 left it: Send via in bits 1..2, the padding octet 0xFF
#define VIA_OCTET 13 // after "OPT1", the bits (4), theme, gateway (3), SMS format
static void old_block(uint8_t bits)
{
    const uint8_t b[16] = {'O', 'P', 'T', '1', bits, 0, 0, 0, 0xFF, 0x03, 0x67, 0x17, 0xFF, 0xFF, 0xFF, 0xFF};

    flash_stub_erase();
    flash_stub_put(BLOCK, b, sizeof(b));
    restart();
}

// The block in the flash after the first boot: the Send via written once, the option bits left as they were
static void saved(const char *name, uint8_t via, uint8_t bits)
{
    uint8_t b[16] = {0};

    if (!flash_read(BLOCK, b, sizeof(b)) || (b[VIA_OCTET] != via) || (b[4] != bits) || b[5] || b[6] || b[7]) {
        printf("FAIL %s: saved Send via octet 0x%02X, bits 0x%02X%02X%02X%02X; expected 0x%02X, 0x000000%02X\n", name,
               b[VIA_OCTET], b[7], b[6], b[5], b[4], via, bits);
        failures++;
    }
}

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static void cps_sector_write(void)
{
    uint8_t sector[FLASH_SECTOR_SIZE];
    const unsigned base = 0x6000;
    const unsigned at = BLOCK - base;
    static const uint8_t expected[] = {'O', 'P', 'T', '1', 0, 0, 0, 0, 3, 0x12, 0x34, 0x56,
                                       DMR_SMS_HYTERA, APRS_VIA_AFSK, 0xFF, 0xFF};

    flash_stub_erase();
    restart();
    check("blank options default to Motorola SMS and the default gateway",
          extra_options_sms_format() == DMR_SMS_MOTOROLA &&
          extra_options_aprs_dmr_gateway() == APRS_DMR_GATEWAY_DEFAULT);
    extra_options_set_theme(3);
    extra_options_set_sms_format(DMR_SMS_HYTERA);
    extra_options_set_sms_format(DMR_SMS_FORMATS);
    extra_options_set_aprs_dmr_gateway(0x123456);

    memset(sector, 0xA5, sizeof(sector));
    extra_options_keep_block(0x5000, sector);
    check("CPS write to another sector leaves incoming bytes alone", sector[at] == 0xA5);
    extra_options_keep_block(base, sector);
    check("CPS write preserves the exact stored options block", memcmp(sector + at, expected, sizeof(expected)) == 0);
    check("CPS incoming bytes next to the block are retained",
          sector[at - 1] == 0xA5 && sector[at + sizeof(expected)] == 0xA5);

    flash_stub_put(base, sector, sizeof(sector));
    restart();
    check("theme, SMS format and gateway survive a CPS sector write and reload",
          extra_options_theme() == 3 && extra_options_sms_format() == DMR_SMS_HYTERA &&
          extra_options_aprs_dmr_gateway() == 0x123456);
    extra_options_set_aprs_dmr_gateway(0);
    restart();
    check("clearing the gateway restores its default", extra_options_aprs_dmr_gateway() == APRS_DMR_GATEWAY_DEFAULT);
}

int main(void)
{
    // Since #72 Send via was kept in bits 1..2 of the extra options, but bit 2 is "hide the recent callers" (#59). The
    // maintainer's table in va3bpf/OpenDMR#261 (fix 08f0af1): "Send via -> Both: bits unchanged, callers still shown
    // (before: bits became 0x0C, callers hidden)"; "Recent callers hidden / shown: Send via unchanged".
    flash_stub_erase();
    restart(); // a new radio: AFSK, callers shown
    expect("new radio", APRS_VIA_AFSK, false);

    extra_options_set_aprs_via(APRS_VIA_BOTH);
    expect("Send via set to Both (#261)", APRS_VIA_BOTH, false);

    extra_options_set_aprs_via(APRS_VIA_DMR);
    extra_option_set(EXTRA_OPTION_HIDE_RECENT_CALLERS, true);
    expect("recent callers hidden (#261)", APRS_VIA_DMR, true);
    extra_option_set(EXTRA_OPTION_HIDE_RECENT_CALLERS, false);
    expect("recent callers shown again (#261)", APRS_VIA_DMR, false);

    // Both kept over a power cycle, apart
    extra_options_set_aprs_via(APRS_VIA_BOTH);
    restart();
    expect("Both, callers shown, after a power cycle", APRS_VIA_BOTH, false);
    extra_options_set_aprs_via(APRS_VIA_AFSK);
    extra_option_set(EXTRA_OPTION_HIDE_RECENT_CALLERS, true);
    restart();
    expect("AFSK, callers hidden, after a power cycle", APRS_VIA_AFSK, true);

    // The upgrade, from the same table: "Upgrade with Send via = DMR (bits 0x0A): via byte 1, both settings unchanged";
    // "Old block holding Both (bits 0x0C, via byte 0xFF), reboot: via 2 and callers hidden, as the old firmware showed"
    // The PR: "taken once from bits 1-2 ... and written back", so a second boot does not depend on the old bits.
    old_block(0x0A);
    expect("upgraded from Send via DMR (bits 0x0A)", APRS_VIA_DMR, false);
    saved("upgraded from Send via DMR (bits 0x0A)", APRS_VIA_DMR, 0x0A);
    old_block(0x0C);
    expect("upgraded from Send via Both (bits 0x0C)", APRS_VIA_BOTH, true);
    saved("upgraded from Send via Both (bits 0x0C)", APRS_VIA_BOTH, 0x0C);
    extra_option_set(EXTRA_OPTION_HIDE_RECENT_CALLERS, false); // then the callers shown, and a power cycle
    restart();
    expect("upgraded from Both, callers then shown, after a power cycle", APRS_VIA_BOTH, false);

    cps_sector_write();

    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
