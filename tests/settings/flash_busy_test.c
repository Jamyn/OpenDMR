// The flash driver (src/drivers/flash.c) and a chip still busy: an erase that outlasts the driver's wait, an erase
// still running at a reset. The 25Q128 ignores every command but the status read while busy (its datasheet), so a
// command sent then is lost: the driver must wait for the chip to be idle first (audit C-19).
#include <string.h>

#include "flashsim.h"
#include "scenario.h"

#define SLOW     0x4000U // a sector whose erase outlasts the driver's wait
#define NEXT     0x5000U // the next save, in another sector that holds data of its own
#define ELSEWHERE (NEXT + 0x100U)
#define WAIT_POLLS (500 * 10 + 1) // flash.c: wait_ready(SECTOR_ERASE_MS), 500 ms in 100 us polls

static bool in_flash(uint32_t address, const uint8_t *data, uint32_t length)
{
    return memcmp(&flashsim_memory[FLASH_WINDOW_BASE + address], data, length) == 0;
}

static void setup(void)
{
    flashsim_reset();
    check("simulated flash initialized", flash_init());
}

// One erase 40 status reads slower than the driver waits: that write fails; the next save, to another sector, is
// sent to a chip still erasing unless the driver waits first (its bytes then programmed onto the old ones: 0x30)
static void after_erase_timeout(void)
{
    uint8_t slow[64], next[64], kept[64];

    memset(slow, 0x0F, sizeof(slow));
    memset(next, 0xF0, sizeof(next));
    memset(kept, 0x3C, sizeof(kept));
    check("the next sector's own data written", flash_write(NEXT, kept, sizeof(kept)) &&
                                                    flash_write(ELSEWHERE, kept, sizeof(kept)));
    flashsim_erase_busy_reads = WAIT_POLLS + 40;
    check("the slow erase's write reports its timeout", !flash_write(SLOW, slow, sizeof(slow)));
    flashsim_erase_busy_reads = 0;
    check("the next write returns true", flash_write(NEXT, next, sizeof(next)));
    check("the next write's bytes in the flash", in_flash(NEXT, next, sizeof(next)));
    check("the next write's sector keeps its other data", in_flash(ELSEWHERE, kept, sizeof(kept)));
    check("the chip idle at the end", flashsim_busy_reads == 0);
}

// A reset (watchdog, cable restart) while an erase runs: the chip is still busy when flash_init() reads its ID
static void boot_while_erasing(void)
{
    flashsim_reset();
    flashsim_busy_reads = 2000; // 200 ms of the erase left
    check("flash_init() true", flash_init());
    check_int("part id 0x4018", (long)flash_part_id(), 0x4018);
}

int main(int argc, char **argv)
{
    static const scenario_t scenarios[] = {
        {"after_erase_timeout", after_erase_timeout},
        {"boot_while_erasing", boot_while_erasing},
        {NULL, NULL},
    };

    return check_main(argc, argv, scenarios, setup);
}
