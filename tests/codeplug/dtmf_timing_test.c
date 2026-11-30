// The DTMF timing read from the codeplug (src/services/codeplug.c codeplug_get_dtmf_durations()), PC test. The flash is
// an array here; everything else is the firmware's own code. Run with python -m pytest -k dtmf, or from the root:
//   gcc -O2 -Wall -Wextra -Isrc/services -Isrc/drivers -Isrc/config -Isrc/hal -Isrc/freertos/include
//       -Isrc/freertos/portable/CK803 -o dtmf_timing_test tests/codeplug/dtmf_timing_test.c src/services/codeplug.c
//   ./dtmf_timing_test
#include <stdio.h>
#include <string.h>

#include "codeplug.h"
#include "flash.h"

// The OpenGD77 signalling settings at 0x1400, their DTMF durations at 0x72, one octet each in this order
#define DURATIONS 0x1472
enum { DELAY, FIRST, OTHER, RATE, TAIL };

// ---- the flash and the RTOS, as far as codeplug.c needs them ----
static uint8_t flash[0x2000]; // the start of the codeplug; read as 0xFF past it, like erased flash
static bool flash_fails;      // flash_read() returns false (an SPI error)

bool flash_read(uint32_t address, uint8_t *data, uint32_t length)
{
    for (uint32_t i = 0; i < length; i++) {
        data[i] = (address + i < sizeof(flash)) ? flash[address + i] : 0xFF;
    }
    return !flash_fails;
}

bool flash_write(uint32_t address, const uint8_t *data, uint32_t length)
{
    (void)address, (void)data, (void)length;
    return true;
}

void flash_batch_start(void) {}
bool flash_batch_end(void) { return true; }
void power_off_save_register(void (*save)(void)) { (void)save; }
void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}

// ---- the checks: in what the user hears (ms, digits a second), as tx_screen.c turns the octets into time ----
// The ranges are the ones our CPS offers (va3bpf/opendmr-cps#20): rate 1 - 10 a second, the rest 0 - 1000 ms.
#define IN_RANGE (-1) // an expected value: any time from 0 to 1000 ms, where nothing says which one
static int failures;

static void read_timing(const char *name, const uint8_t octets[5], int delay_ms, int first_ms, int other_ms, int rate,
                        int tail_ms)
{
    codeplug_dtmf_durations_t d;

    memset(flash, 0xFF, sizeof(flash));
    if (octets) {
        memcpy(&flash[DURATIONS], octets, 5);
    }
    codeplug_get_dtmf_durations(&d);
    int got[5] = {d.first_digit_delay * 100, d.first_duration * 10, d.other_duration * 10, d.rate, d.tail * 100};
    int want[5] = {delay_ms, first_ms, other_ms, rate, tail_ms};
    static const char *what[5] = {"wait before the first digit (ms)", "first digit longer by (ms)",
                                  "* and # longer by (ms)", "digits a second", "hold after the last digit (ms)"};

    for (int i = 0; i < 5; i++) {
        if ((want[i] == IN_RANGE) ? ((got[i] < 0) || (got[i] > 1000)) : (got[i] != want[i])) {
            printf("FAIL %s: %s is %d, expected %s%d\n", name, what[i], got[i], (want[i] == IN_RANGE) ? "0 to " : "",
                   (want[i] == IN_RANGE) ? 1000 : want[i]);
            failures++;
        }
    }
}

int main(void)
{
    // va3bpf/OpenDMR#177: a codeplug written by the stock firmware has 0xFF in these octets. The radio keyed up and
    // waited 25.5 s before the first tone, then sent * 2.55 s long (#182), at a rate it took as 2 a second (#192), so
    // an AllStar node did not take "*" and a node number. Expected, as the maintainer set it there: at most 1 s for
    // the wait and the extra times (out of range: 500 ms wait, no extra), 5 digits a second without a valid rate.
    read_timing("erased codeplug (#177)", NULL, 500, 0, 0, 5, IN_RANGE);

    // Every value in range is used as the codeplug has it (our CPS writes these: Radio settings, DTMF)
    read_timing("longest in range", (const uint8_t[5]){10, 100, 100, 10, 10}, 1000, 1000, 1000, 10, 1000);
    read_timing("shortest in range", (const uint8_t[5]){0, 0, 0, 1, 0}, 0, 0, 0, 1, 0);
    read_timing("our CPS's defaults (opendmr-cps#20)", (const uint8_t[5]){5, 1, 1, 5, 5}, 500, 10, 10, 5, 500);

    // One step past each limit: the default, never more than 1 s
    read_timing("one past each limit (#182)", (const uint8_t[5]){11, 101, 101, 11, 11}, 500, 0, 0, 5, IN_RANGE);
    read_timing("rate 0 (#192: 1000 / (2 x rate) in tx_screen.c)", (const uint8_t[5]){5, 0, 0, 0, 5}, 500, 0, 0, 5,
                500);
    // Today's choice for a hold out of range, from the comment in codeplug.c (the old default codeplugs had 128)
    read_timing("the old default tail of 128", (const uint8_t[5]){0, 0, 0, 5, 128}, 0, 0, 0, 5, 500);

    // The flash read failing: 5 digits a second ("an unread one", codeplug.c) and no time above 1 s, whatever the
    // flash or the caller's variable held
    codeplug_dtmf_durations_t d;
    memset(flash, 0xFF, sizeof(flash));
    memset(&d, 0xFF, sizeof(d));
    flash_fails = true;
    codeplug_get_dtmf_durations(&d);
    flash_fails = false;
    if ((d.rate != 5) || (d.first_digit_delay > 10) || (d.first_duration > 100) || (d.other_duration > 100) ||
        (d.tail > 10)) {
        printf("FAIL flash read fails: wait %d ms, extras %d / %d ms, rate %d, hold %d ms (expected rate 5, all <= "
               "1000 ms)\n", d.first_digit_delay * 100, d.first_duration * 10, d.other_duration * 10, d.rate,
               d.tail * 100);
        failures++;
    }

    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
