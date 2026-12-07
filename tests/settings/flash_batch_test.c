// The flash driver's batch (src/drivers/flash.c) and the other tasks: their writes neither held back by a batch they
// did not start nor dropped by one. One thread, the tasks' calls in the order they interleave (flashsim_task).
#include <string.h>

#include "flashsim.h"
#include "scenario.h"

#define CHANNEL  0x3790U // codeplug.c: a channel, its power byte set by Power To All (codeplug_set_all_power())
#define SETTINGS 0x604BU // settings.c: saved by the power off, on the input task
#define CUSTOM   0x20100U // another sector

static int ui, input; // the tasks: their handles' addresses
static const uint8_t power = 0x42, other = 0x77;

static bool in_flash(uint32_t address, const uint8_t *data, uint32_t length)
{
    return memcmp(&flashsim_memory[FLASH_WINDOW_BASE + address], data, length) == 0;
}

static void setup(void)
{
    flashsim_reset();
    check("simulated flash initialized", flash_init());
    flashsim_task = &ui;
}

// Power To All on the UI task, the power off saving the settings on the input task meanwhile: the power is cut once
// the settings' write returns
static void other_task_write(void)
{
    uint8_t s[108];

    memset(s, 0x11, sizeof(s));
    flash_batch_start();
    check("UI: a channel's power written", flash_write(CHANNEL, &power, 1));
    flashsim_task = &input;
    check("input: the settings written", flash_write(SETTINGS, s, sizeof(s)));
    check("input: the settings in the flash when the write returns", in_flash(SETTINGS, s, sizeof(s)));
    flashsim_task = &ui;
    check("UI: the batch ended", flash_batch_end());
    check("UI: the channel's power in the flash", in_flash(CHANNEL, &power, 1));
    check("the settings in the flash after the batch", in_flash(SETTINGS, s, sizeof(s)));
}

// The same in the batch's own sector
static void other_task_same_sector(void)
{
    flash_batch_start();
    check("UI: a channel's power written", flash_write(CHANNEL, &power, 1));
    flashsim_task = &input;
    check("input: a byte of the same sector written", flash_write(CHANNEL + 0x100, &other, 1));
    check("input: its byte in the flash when the write returns", in_flash(CHANNEL + 0x100, &other, 1));
    flashsim_task = &ui;
    check("UI: the batch ended", flash_batch_end());
    check("UI: the channel's power in the flash", in_flash(CHANNEL, &power, 1));
    check("input's byte in the flash after the batch", in_flash(CHANNEL + 0x100, &other, 1));
}

// A batch started by the input task (custom_data_write() at the power off) while the UI's is open
static void second_start(void)
{
    flash_batch_start();
    check("UI: a channel's power written", flash_write(CHANNEL, &power, 1));
    flashsim_task = &input;
    flash_batch_start();
    check("input: a byte written", flash_write(CUSTOM, &other, 1));
    check("input: its batch ended", flash_batch_end());
    check("input: its byte in the flash after its batch", in_flash(CUSTOM, &other, 1));
    flashsim_task = &ui;
    check("UI: the batch ended", flash_batch_end());
    check("UI: the channel's power in the flash after its batch", in_flash(CHANNEL, &power, 1));
}

// The batch's own task goes on after another task's writes, in another sector and in the batch's: nothing lost
static void owner_goes_on(void)
{
    static const uint8_t later = 0x24;

    for (int same = 0; same <= 1; same++) {
        const uint32_t at = same ? (CHANNEL + 0x100) : CUSTOM;

        setup();
        flash_batch_start();
        check("UI: a channel's power written", flash_write(CHANNEL, &power, 1));
        flashsim_task = &input;
        check("input: a byte written", flash_write(at, &other, 1));
        flashsim_task = &ui;
        check("UI: another channel's power written", flash_write(CHANNEL + 0x40, &later, 1));
        check("UI: the batch ended", flash_batch_end());
        check("the first channel's power in the flash", in_flash(CHANNEL, &power, 1));
        check("the other channel's power in the flash", in_flash(CHANNEL + 0x40, &later, 1));
        check("input's byte in the flash", in_flash(at, &other, 1));
    }
}

// A task's batch alone: its writes to one sector programmed once, at its end
static void own_batch(void)
{
    flash_batch_start();
    for (uint32_t i = 0; i < 4; i++) {
        check("UI: a channel's power written", flash_write(CHANNEL + (i * 0x40), &power, 1));
    }
    check_int("sectors erased before the end", (long)flashsim_erases, 0);
    check("UI: the batch ended", flash_batch_end());
    check_int("sectors erased at the end", (long)flashsim_erases, 1);
    for (uint32_t i = 0; i < 4; i++) {
        check("the channels' power in the flash", in_flash(CHANNEL + (i * 0x40), &power, 1));
    }
}

int main(int argc, char **argv)
{
    static const scenario_t scenarios[] = {
        {"other_task_write", other_task_write},
        {"other_task_same_sector", other_task_same_sector},
        {"second_start", second_start},
        {"owner_goes_on", owner_goes_on},
        {"own_batch", own_batch},
        {NULL, NULL},
    };

    return check_main(argc, argv, scenarios, setup);
}
