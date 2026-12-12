// The radio's options kept over a power cycle (src/services/settings.c settings_save_if_changed(), settings_load()
// and its range check), PC test. The flash is an array (tests/lib/c/flash_window.c). pytest -k options_restart, or
// from the root:
//   gcc -O2 -Wall -Wextra -Wno-type-limits -Itests/lib/c -Isrc/services -Isrc/drivers -Isrc/config -Isrc/hal
//       -Isrc/freertos/include -Isrc/freertos/portable/CK803 -o options_restart_test
//       tests/settings/options_restart_test.c tests/lib/c/flash_window.c src/services/settings.c
//       src/services/codeplug.c tests/lib/c/critical_none.c
//   ./options_restart_test
#include <stdio.h>
#include <string.h>

#include "flash_window.h"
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

// As the editing screen turns an option on or off (src/app/dual_watch.c dual_watch_set()): set it, mark the settings
// changed, save what changed. The test never calls settings_save() itself.
static void turn(uint32_t bit, bool on)
{
    settings_set_option(bit, on);
    settings_changed();
    check("saved when changed", settings_save_if_changed());
}

static void options_after_power_cycle(const char *name, uint32_t want)
{
    power_cycle();
    if (settings.bitfield_options != want) {
        printf("FAIL options after a power cycle, %s: 0x%08X, expected 0x%08X%s\n", name,
               (unsigned)settings.bitfield_options, (unsigned)want,
               ((settings.bitfield_options ^ want) & BIT_DUAL_WATCH) ? " (dual watch differs)" : "");
        failures++;
    }
}

int main(void)
{
    fw_erase();
    check("defaults on a new radio", settings_load()); // all 0xFF: the defaults, saved
    uint32_t defaults = settings.bitfield_options;
    check("dual watch off by default", (defaults & BIT_DUAL_WATCH) == 0);
    check("PTT latch off by default", (defaults & SETTINGS_BIT_PTT_LATCH) == 0);
    check("scan on boot off by default", (defaults & SETTINGS_BIT_SCAN_ON_BOOT) == 0);

    // va3bpf/OpenDMR#176: dual watch turned on, then off after a power cycle. The maintainer there: "The settings
    // check took its bit for an unknown one and reset all the options at the next power on" (fixed in bcfaefd).
    // Expected: the options turned on are on after a power cycle, the dual watch and the others with it.
    turn(BIT_DUAL_WATCH, true);
    turn(SETTINGS_BIT_PTT_LATCH, true);
    turn(SETTINGS_BIT_SCAN_ON_BOOT, true);
    options_after_power_cycle("dual watch, PTT latch, scan on boot turned on (#176)",
                              defaults | BIT_DUAL_WATCH | SETTINGS_BIT_PTT_LATCH | SETTINGS_BIT_SCAN_ON_BOOT);

    // ... and dual watch turned off again stays off, the others on
    turn(BIT_DUAL_WATCH, false);
    options_after_power_cycle("dual watch turned off", defaults | SETTINGS_BIT_PTT_LATCH | SETTINGS_BIT_SCAN_ON_BOOT);

    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
