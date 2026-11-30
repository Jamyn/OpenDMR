// The radio's bands: where it tunes and where it may transmit (src/services/codeplug.c codeplug_frequency_is_valid(),
// codeplug_frequency_can_transmit(), which radio_tx.c checks before keying up), PC test. pytest -k bands, or:
//   gcc -O2 -Wall -Wextra -Itests/codeplug -Isrc/services -Isrc/drivers -Isrc/config -Isrc/hal
//       -Isrc/freertos/include -Isrc/freertos/portable/CK803 -o bands_test tests/codeplug/bands_test.c
//       tests/codeplug/flash_stub.c src/services/codeplug.c
//   ./bands_test
#include <stdio.h>

#include "codeplug.h"

enum { OUT_OF_BAND, RECEIVE_ONLY, TRANSMIT };
static const char *const names[] = {"out of band", "receive only", "transmit"};
static int failures;

static void band(uint32_t hz10, int want) // the frequency in 10 Hz, as the codeplug has it
{
    int got = !codeplug_frequency_is_valid(hz10) ? OUT_OF_BAND
              : codeplug_frequency_can_transmit(hz10) ? TRANSMIT : RECEIVE_ONLY;

    if (got != want) {
        printf("FAIL %u.%05u MHz is %s, expected %s\n", (unsigned)(hz10 / 100000), (unsigned)(hz10 % 100000),
               names[got], names[want]);
        failures++;
    }
}

int main(void)
{
    // va3bpf/OpenDMR#36 (and #54, 121.5 MHz could not be entered): the aviation band. Expected, from the maintainer
    // there and the manual: "108 - 137 MHz (aviation) is receive only, in any mode" ("the transmit check refuses it,
    // whatever the Band Limits setting"); 137 MHz and up is the radio's VHF band.
    band(10800000, RECEIVE_ONLY); // 108.000, the band's first frequency
    band(11800000, RECEIVE_ONLY); // 118.000, the maintainer's example
    band(12150000, RECEIVE_ONLY); // 121.500, the emergency frequency of #54
    band(13697500, RECEIVE_ONLY); // 136.975, the top 25 kHz channel
    band(13700000, TRANSMIT);     // 137.000: VHF
    band(10799999, OUT_OF_BAND);  // below 108 MHz: broadcast FM is the FM radio's, not a channel's

    // The amateur bands the radio is sold for
    band(14652000, TRANSMIT); // 146.520 MHz, 2 m calling
    band(44600000, TRANSMIT); // 446.000 MHz, 70 cm

    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
