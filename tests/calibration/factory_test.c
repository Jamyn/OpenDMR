// Startup calibration selection with the real SPI flash driver and simulated flash.
#include <stdio.h>
#include <string.h>

#include "factory_cal.h"
#include "flashsim.h"

#define STOCK_SECTOR 0x3000U
#define COPY_SECTOR (FLASH_WINDOW_BASE + FACTORY_CAL_COPY)

static int failures;

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static bool no_writes(void)
{
    return (flashsim_erases == 0) && (flashsim_pages == 0);
}

static bool wrote_copy_only(void)
{
    return (flashsim_erases == 1) && (flashsim_pages == FLASH_SECTOR_SIZE / FLASH_PAGE_SIZE) &&
           (flashsim_erased_from == COPY_SECTOR) && (flashsim_erased_to == COPY_SECTOR + FLASH_SECTOR_SIZE);
}

static void reset_flash(void)
{
    flashsim_reset();
    check("flash initializes", flash_init());
}

// Literal bytes in the stock layout documented in docs/factory-calibration.md.
// The two five-point frequency grids are stored in little-endian BCD, in 10 Hz units.
static void stock_fixture(uint8_t image[FLASH_SECTOR_SIZE])
{
    static const uint8_t uhf[] = {
        0, 0, 0x00, 0x40, 0, 0, 0x75, 0x41, 0, 0, 0x50, 0x43, 0, 0, 0x25, 0x45, 0, 0, 0x00, 0x47,
    };
    static const uint8_t vhf[] = {
        0, 0, 0x60, 0x13, 0, 0, 0x55, 0x14, 0, 0, 0x50, 0x15, 0, 0, 0x45, 0x16, 0, 0, 0x40, 0x17,
    };
    memset(image, 0xFF, FLASH_SECTOR_SIZE);
    image[0x016] = 121;
    image[0x017] = 80;
    image[0x040] = 100;
    image[0x045] = 160;
    image[0x04A] = 200;
    image[0x20A] = 11;
    image[0x20B] = 39;
    image[0x900] = 0xA5; // a byte outside the parsed fields travels with the whole sector
    memcpy(image + 0x300, uhf, sizeof(uhf));
    memcpy(image + 0x328, vhf, sizeof(vhf));
    image[0xFFF] = 0x02;
}

static void factory_and_copy(void)
{
    uint8_t stock[FLASH_SECTOR_SIZE];
    reset_flash();
    stock_fixture(stock);
    flashsim_memory[0x1FFF] = 0x02; // unrelated sector has the tag but no valid frequency grid
    memcpy(flashsim_memory + STOCK_SECTOR, stock, sizeof(stock));
    // Seed an older usable copy so source precedence is observable.
    memcpy(flashsim_memory + COPY_SECTOR, stock, sizeof(stock));
    flashsim_memory[COPY_SECTOR + 0x016] = 99;

    factory_cal_init();
    const factory_cal_t *cal = factory_cal_get();
    check("real factory table wins over a usable copy and an invalid tagged sector",
          cal->valid && cal->source == FACTORY_CAL_FROM_FACTORY && cal->sector == STOCK_SECTOR);
    check("stock fields decode from their documented offsets",
          cal->osc_tune == 121 && cal->rx_adjust == 505 && factory_cal_analog_rx_volume() == 11 &&
          cal->freqs[FACTORY_CAL_UHF][0] == 40000000 && cal->freqs[FACTORY_CAL_VHF][4] == 17400000);
    uint16_t drive[FACTORY_CAL_LEVELS];
    factory_cal_pa_drive(40000000, drive);
    check("PA drive and modulation bias match the first UHF calibration point",
          drive[0] == 1600 && drive[1] == 2560 && drive[2] == 3200 && factory_cal_mod_bias(40000000) == 0x5050);
    check("only the copy sector was erased and programmed", wrote_copy_only());
    check("stock sector is byte-for-byte unchanged", memcmp(flashsim_memory + STOCK_SECTOR, stock, sizeof(stock)) == 0);
    check("entire stock sector was copied", memcmp(flashsim_memory + COPY_SECTOR, stock, sizeof(stock)) == 0);

    flashsim_reset_counters();
    factory_cal_init();
    check("unchanged stock and copy require no flash writes", no_writes());

    memset(flashsim_memory + STOCK_SECTOR, 0xFF, sizeof(stock));
    factory_cal_init();
    check("copy is used when the stock table disappears",
          cal->valid && cal->source == FACTORY_CAL_FROM_COPY && cal->sector == COPY_SECTOR && cal->osc_tune == 121);
    check("using a valid copy requires no flash writes", no_writes());
}

static void defaults(void)
{
    reset_flash();
    flashsim_memory[COPY_SECTOR + 0xFFF] = 0x02; // tagged but unusable copy
    factory_cal_init();
    const factory_cal_t *cal = factory_cal_get();
    check("unusable factory and copy select a marked default table",
          cal->valid && cal->source == FACTORY_CAL_FROM_DEFAULT && cal->sector == COPY_SECTOR &&
          flashsim_memory[COPY_SECTOR + 0xFFE] == 'D');
    check("default tune and receive levels match the documented table",
          cal->osc_tune == 110 && cal->rx_adjust == 494 && cal->rx_levels[0] == 13 && cal->rx_levels[1] == 39);
    check("only the default copy was written", wrote_copy_only());

    flashsim_reset_counters();
    factory_cal_init();
    check("the saved table still identifies as default and is not rewritten",
          cal->valid && cal->source == FACTORY_CAL_FROM_DEFAULT && no_writes());
}

static void unavailable_flash(void)
{
    reset_flash();
    flashsim_ops_left = 0;
    flashsim_busy = true;
    factory_cal_init();
    check("failed default write leaves calibration invalid", !factory_cal_get()->valid && no_writes());
    check("invalid calibration uses fallback receive level and bias",
          factory_cal_analog_rx_volume() == 13 && factory_cal_mod_bias(40000000) == 0x4D4D);

    flashsim_ops_left = -1;
    flashsim_busy = false;
    factory_cal_init();
    check("next startup retries the default write after flash recovers",
          factory_cal_get()->valid && factory_cal_get()->source == FACTORY_CAL_FROM_DEFAULT && wrote_copy_only());
}

int main(int argc, char **argv)
{
    if ((argc == 2) && (strcmp(argv[1], "factory") == 0)) {
        factory_and_copy();
    } else if ((argc == 2) && (strcmp(argv[1], "defaults") == 0)) {
        defaults();
    } else if ((argc == 2) && (strcmp(argv[1], "timeout") == 0)) {
        unavailable_flash();
    } else {
        return 2;
    }
    return failures != 0;
}
