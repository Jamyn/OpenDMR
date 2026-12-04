// Transmit eligibility as seen by the radio task and the UI. Only RF lock is simulated.
#include <stdio.h>
#include <string.h>

#include "radio_internal.h"
#include "settings.h"
#include "trx.h"

settings_t settings;
radio_shared_t rs;
static bool locked = true;
static int failures;

bool trx_locked(void) { return locked; }

static void check(const char *label, int got, int expected)
{
    if (got != expected) {
        printf("FAIL %s: got %d, expected %d\n", label, got, expected);
        failures++;
    }
}

static void refusals(void)
{
    const codeplug_channel_t fm = {.mode = CODEPLUG_MODE_FM, .tx_freq = 14652000};
    codeplug_channel_t channel = fm;

    check("a tuned VHF FM channel can transmit", tx_check(&channel, true), RADIO_TX_OK);
    locked = false;
    check("RF unlock refuses an otherwise valid channel", tx_check(&channel, true), RADIO_TX_RF_NO_LOCK);
    check("RF unlock also refuses a bare frequency", tx_frequency_ok(channel.tx_freq), false);
    locked = true;
    check("missing channel is refused", tx_check(&channel, false), RADIO_TX_NO_CHANNEL);

    channel.flag4 = FLAG4_RX_ONLY;
    check("receive-only channel is refused", tx_check(&channel, true), RADIO_TX_RX_ONLY);
    channel.flag4 = 0;
    // a P25 trunked system's control channel never transmits (codeplug_channel_rx_only(), dff4f3e)
    channel.mode = CODEPLUG_MODE_P25;
    check("a P25 channel can transmit", tx_check(&channel, true), RADIO_TX_OK);
    channel.flag3 = CODEPLUG_FLAG3_P25_TRUNK;
    check("a P25 control channel is receive only", tx_check(&channel, true), RADIO_TX_RX_ONLY);
    channel.mode = CODEPLUG_MODE_FM;
    check("the P25 trunk bit means nothing on FM", tx_check(&channel, true), RADIO_TX_OK);
    channel.flag3 = 0;
    channel.mode = CODEPLUG_MODE_AM;
    check("AM is receive only", tx_check(&channel, true), RADIO_TX_RX_MODE);
    channel.mode = CODEPLUG_MODE_USB;
    check("USB is receive only", tx_check(&channel, true), RADIO_TX_RX_MODE);
    channel.mode = CODEPLUG_MODE_LSB;
    check("LSB is receive only", tx_check(&channel, true), RADIO_TX_RX_MODE);

    rs.channel = fm;
    rs.has_channel = true;
    rs.requested = fm;
    rs.requested.flag4 = FLAG4_RX_ONLY;
    check("UI reports no pending channel until requested", radio_tx_check(), RADIO_TX_NO_CHANNEL);
    rs.has_requested = true;
    check("UI checks requested channel while radio still has a different channel", radio_tx_check(), RADIO_TX_RX_ONLY);
}

static void band_limits(void)
{
    // Frequencies are in 10 Hz units. The manual distinguishes Off, On, and CPS modes.
    // Each row checks both the standalone frequency gate and the per-channel result.
    static const struct {
        const char *label;
        uint8_t mode;
        uint32_t frequency;
        bool allowed;
    } cases[] = {
        {"Off still refuses airband", 0, 12500000, false},
        {"Off still refuses the hardware gap", 0, 19000000, false},
        {"Off accepts VHF outside the amateur band", 0, 15500000, true},
        {"On includes the lower two-metre edge", 1, 14400000, true},
        {"On excludes just below the edge", 1, 14399999, false},
        {"On includes the upper two-metre edge", 1, 14800000, true},
        {"On excludes just above the edge", 1, 14800001, false},
        {"On includes the 222 MHz band", 1, 22350000, true},
        {"CPS excludes the 222 MHz band", 2, 22350000, false},
        {"CPS includes a two-metre channel", 2, 14652000, true},
        {"CPS includes a UHF channel", 2, 44600000, true},
        {"CPS excludes outside the UHF limit", 2, 45100000, false},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const codeplug_channel_t channel = {.mode = CODEPLUG_MODE_FM, .rx_freq = 14652000,
                                           .tx_freq = cases[i].frequency};
        settings.tx_freq_limited = cases[i].mode;
        check(cases[i].label, tx_frequency_ok(channel.tx_freq), cases[i].allowed);
        check(cases[i].label, tx_check(&channel, true), cases[i].allowed ? RADIO_TX_OK : RADIO_TX_OUT_OF_BAND);
    }
}

int main(int argc, char **argv)
{
    if ((argc == 2) && (strcmp(argv[1], "refusals") == 0)) {
        refusals();
    } else if ((argc == 2) && (strcmp(argv[1], "bands") == 0)) {
        band_limits();
    } else {
        return 2;
    }
    return failures != 0;
}
