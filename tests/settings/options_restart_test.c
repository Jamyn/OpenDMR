// The radio's options kept over a power cycle (src/services/settings.c settings_save(), settings_load() and its range
// check), PC test. The flash is an array (tests/codeplug/flash_stub.c). pytest -k options_restart, or from the root:
//   gcc -O2 -Wall -Wextra -Wno-type-limits -Itests/codeplug -Isrc/services -Isrc/drivers -Isrc/config -Isrc/hal
//       -Isrc/freertos/include -Isrc/freertos/portable/CK803 -o options_restart_test
//       tests/settings/options_restart_test.c tests/codeplug/flash_stub.c src/services/settings.c
//       src/services/codeplug.c
//   ./options_restart_test
#include <stdio.h>
#include <string.h>

#include "flash_stub.h"
#include "settings.h"

#define BIT_DUAL_WATCH (1UL << 10) // src/app/dual_watch.c: the main firmware's BIT_DUAL_WATCH

static int failures;

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static void power_cycle(void) // RAM lost, the settings read back as at boot
{
    memset(&settings, 0, sizeof(settings));
    check("settings read at boot", settings_load());
}

int main(void)
{
    flash_stub_erase();
    check("defaults on a new radio", settings_load()); // all 0xFF: the defaults, saved
    check("dual watch off by default", (settings.bitfield_options & BIT_DUAL_WATCH) == 0);

    // va3bpf/OpenDMR#176: dual watch turned on, then off after a power cycle. The maintainer there: "The settings
    // check took its bit for an unknown one and reset all the options at the next power on" (fixed in bcfaefd).
    // Expected: what was saved is what boots, the dual watch and the other options with it.
    settings_set_option(BIT_DUAL_WATCH, true);
    settings_set_option(SETTINGS_BIT_PTT_LATCH, true);
    settings_set_option(SETTINGS_BIT_SCAN_ON_BOOT, true);
    check("saved", settings_save());
    uint32_t saved = settings.bitfield_options;
    power_cycle();
    if (settings.bitfield_options != saved) {
        printf("FAIL options after a power cycle (#176): 0x%08X, expected 0x%08X as saved%s\n",
               (unsigned)settings.bitfield_options, (unsigned)saved,
               (settings.bitfield_options & BIT_DUAL_WATCH) ? "" : " (dual watch lost)");
        failures++;
    }

    // ... and turned off again, it stays off
    settings_set_option(BIT_DUAL_WATCH, false);
    check("saved", settings_save());
    power_cycle();
    check("dual watch off after a power cycle", (settings.bitfield_options & BIT_DUAL_WATCH) == 0);
    check("PTT latch still on after a power cycle", (settings.bitfield_options & SETTINGS_BIT_PTT_LATCH) != 0);

    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
