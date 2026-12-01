// Exercise settings.c and the SPI flash driver through the same simulator as the custom-data tests.
#include <stdio.h>
#include <string.h>

#include "flashsim.h"
#include "power.h"
#include "settings.h"

#define SETTINGS_SECTOR 0x6000U // data flash window, shared with codeplug data

static const uint8_t neighbor[] = {0x12, 0xA5, 0x37, 0x6B};
#define NEIGHBOR_ADDR (SETTINGS_SECTOR + FLASH_SECTOR_SIZE - sizeof(neighbor))

static int failures;

// codeplug.c links its registration hook, though this fixture exercises settings saves directly.
void power_off_save_register(void (*save)(void)) { (void)save; }

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static bool neighbor_intact(void)
{
    uint8_t actual[sizeof(neighbor)];

    return flash_read(NEIGHBOR_ADDR, actual, sizeof(actual)) &&
           (memcmp(actual, neighbor, sizeof(actual)) == 0);
}

static void seed_flash(void)
{
    flashsim_reset();
    check("simulated flash initialized", flash_init());
    check("settings initialized on blank flash", settings_load());
    check("PTT latch off by default", !(settings.bitfield_options & SETTINGS_BIT_PTT_LATCH));
    settings_set_option(SETTINGS_BIT_SCAN_ON_BOOT, true);
    check("old settings saved", settings_save());
    check("neighboring record seeded", flash_write(NEIGHBOR_ADDR, neighbor, sizeof(neighbor)));
}

static void reload_settings(void)
{
    memset(&settings, 0, sizeof(settings));
    check("settings loaded at boot", settings_load());
}

static void retry_save(void)
{
    seed_flash();
    const uint32_t old_options = settings.bitfield_options;
    settings_set_option(SETTINGS_BIT_PTT_LATCH, true);
    settings_changed();

    flashsim_reset_counters();
    flashsim_ops_left = 0;
    flashsim_busy = true;
    check("save reports a timeout before the erase completes", !settings_save_if_changed());
    check("timed-out save left flash untouched", (flashsim_erases == 0) && (flashsim_pages == 0));

    flashsim_ops_left = -1;
    flashsim_busy = false;
    // Retry without another settings_changed() call.
    check("pending save succeeds after flash recovers", settings_save_if_changed());
    check("retry wrote the sector", (flashsim_erases == 1) && (flashsim_pages > 0));
    reload_settings();
    check("new and old options survive reboot",
          settings.bitfield_options == (old_options | SETTINGS_BIT_PTT_LATCH));
    check("retry preserved neighboring data", neighbor_intact());
}

static void unchanged_save(void)
{
    seed_flash();
    reload_settings();
    const uint32_t options = settings.bitfield_options;

    flashsim_reset_counters();
    // Call the unconditional save to exercise the driver's bytes-equal check.
    check("saving identical settings succeeds", settings_save());
    check("saving identical settings issues no erase or program", (flashsim_erases == 0) && (flashsim_pages == 0));
    reload_settings();
    check("identical settings survive reboot", settings.bitfield_options == options);
    check("identical save preserved neighboring data", neighbor_intact());
}

// Diagnostic only. The simulator cuts between completed operations, not within an erase or page program.
static void sweep_power_cuts(void)
{
    const int operations = 1 + FLASH_SECTOR_SIZE / FLASH_PAGE_SIZE;

    printf("Completed operations | Options after reboot | Neighbor\n");
    for (int cut = 0; cut <= operations; cut++) {
        seed_flash();
        const uint32_t old_options = settings.bitfield_options;
        const uint32_t new_options = old_options | SETTINGS_BIT_PTT_LATCH;
        settings_set_option(SETTINGS_BIT_PTT_LATCH, true);

        flashsim_reset_counters();
        flashsim_ops_left = cut;
        // A real power cut never returns to the running firmware. Only inspect the image after reboot.
        (void)settings_save();
        check("cut at requested operation", flashsim_erases + flashsim_pages == (unsigned)cut);
        flashsim_ops_left = -1;
        reload_settings();

        bool intact = neighbor_intact();
        const char *state = settings.bitfield_options == old_options ? "old" :
                            settings.bitfield_options == new_options ? "new" : "other";
        printf("%20d | 0x%08X (%s) | %s\n", cut, (unsigned)settings.bitfield_options,
               state, intact ? "intact" : "lost");
        if (cut == 0) {
            check("no completed operations preserve the old image", (settings.bitfield_options == old_options) && intact);
        } else if (cut == operations) {
            check("all operations complete the new image", (settings.bitfield_options == new_options) && intact);
        }
    }
}

int main(int argc, char **argv)
{
    if ((argc == 2) && (strcmp(argv[1], "retry") == 0)) {
        retry_save();
    } else if ((argc == 2) && (strcmp(argv[1], "unchanged") == 0)) {
        unchanged_save();
    } else if ((argc == 2) && (strcmp(argv[1], "sweep") == 0)) {
        sweep_power_cuts();
    } else {
        fprintf(stderr, "usage: %s retry|unchanged|sweep\n", argv[0]);
        return 2;
    }
    return failures != 0;
}
