/*
 * The flash batch (src/drivers/flash.c) and the other tasks, on the PC over a played 25Q128 (flashsim.c): the UI
 * task's batch (Power To All) open while the input task saves at the power off. The tasks' calls in one thread, in
 * the order they interleave; flashsim_task is the running one.
 */

#include <stdio.h>
#include <string.h>
#include "flashsim.h"

#define CHANNEL  0x3790U  // a channel's power byte (codeplug.c)
#define SETTINGS 0x604BU  // the settings (settings.c), another sector
#define OTHER    0x20100U // the custom data (custom_data.c)

static int ui, input, failures;
static const uint8_t power = 0x42, byte = 0x77;

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static bool in_flash(uint32_t address, const uint8_t *data)
{
    return flashsim_memory[FLASH_WINDOW_BASE + address] == *data;
}

static void start_ui_batch(void)
{
    flashsim_reset();
    flash_init();
    flashsim_task = &ui;
    flash_batch_start();
    flash_write(CHANNEL, &power, 1);
}

int main(void)
{
    static const uint32_t at[] = {SETTINGS, CHANNEL + 0x100}; // another sector, the batch's

    for (int i = 0; i < 2; i++) {
        start_ui_batch();
        flashsim_task = &input;
        check("another task's write in the flash when it returns",
              flash_write(at[i], &byte, 1) && in_flash(at[i], &byte));
        flashsim_task = &ui;
        check("the batch's write after it", flash_write(CHANNEL + 0x40, &power, 1) && flash_batch_end());
        check("both in the flash",
              in_flash(CHANNEL, &power) && in_flash(CHANNEL + 0x40, &power) && in_flash(at[i], &byte));
    }

    start_ui_batch(); // a second start, by another task, while the batch is open
    flashsim_task = &input;
    flash_batch_start();
    check("its own write", flash_write(OTHER, &byte, 1) && flash_batch_end() && in_flash(OTHER, &byte));
    flashsim_task = &ui;
    check("the first batch's write kept", flash_batch_end() && in_flash(CHANNEL, &power));

    start_ui_batch(); // the batch alone: one sector programmed once, at the end
    flash_write(CHANNEL + 0x40, &power, 1);
    check("nothing programmed before the end", flashsim_erases == 0);
    check("one erase at the end", flash_batch_end() && (flashsim_erases == 1) && in_flash(CHANNEL + 0x40, &power));

    printf("%s\n", failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
