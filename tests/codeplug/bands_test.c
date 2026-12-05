// The radio's bands: where it tunes and where it may transmit (src/services/codeplug.c codeplug_frequency_is_valid(),
// codeplug_frequency_can_transmit(), which radio_tx.c checks before keying up), PC test. pytest -k bands, or:
//   gcc -O2 -Wall -Wextra -Itests/lib/c -Isrc/services -Isrc/drivers -Isrc/config -Isrc/hal
//       -Isrc/freertos/include -Isrc/freertos/portable/CK803 -o bands_test tests/codeplug/bands_test.c
//       tests/lib/c/flash_window.c tests/lib/c/critical_none.c src/services/codeplug.c
//   ./bands_test
#include <stdbool.h>
#include <stdio.h>

#include "codeplug.h"

static int failures;

// Tuning and transmitting are checked apart, so a transmit check that says yes outside the bands is caught too
static void band(uint32_t hz10, bool tunes, bool transmits) // the frequency in 10 Hz, as the codeplug has it
{
    bool t = codeplug_frequency_is_valid(hz10), x = codeplug_frequency_can_transmit(hz10);

    if ((t != tunes) || (x != transmits)) {
        printf("FAIL %u.%05u MHz: tunes %s, transmits %s; expected tunes %s, transmits %s\n", (unsigned)(hz10 / 100000),
               (unsigned)(hz10 % 100000), t ? "yes" : "no", x ? "yes" : "no", tunes ? "yes" : "no",
               transmits ? "yes" : "no");
        failures++;
    }
}

int main(void)
{
    // va3bpf/OpenDMR#36 (and #54, 121.5 MHz could not be entered): the aviation band. Expected, from the maintainer
    // there and the manual: "108 - 137 MHz (aviation) is receive only, in any mode" ("the transmit check refuses it,
    // whatever the Band Limits setting"); 137 MHz and up is the radio's VHF band.
    band(10800000, true, false);  // 108.000, the band's first frequency
    band(11800000, true, false);  // 118.000, the maintainer's example
    band(12150000, true, false);  // 121.500, the emergency frequency of #54
    band(13697500, true, false);  // 136.975, the top 25 kHz channel
    band(13700000, true, true);   // 137.000: VHF
    band(10799999, false, false); // below 108 MHz: broadcast FM is the FM radio's, not a channel's; never a transmit

    // The amateur bands the radio is sold for
    band(14652000, true, true);   // 146.520 MHz, 2 m calling
    band(44600000, true, true);   // 446.000 MHz, 70 cm

    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
