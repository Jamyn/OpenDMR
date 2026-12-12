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
    // NXDN96 is received only (#510: nxdn_radio.c sends NXDN48)
    channel.mode = CODEPLUG_MODE_NXDN;
    channel.flag3 = 0;
    check("an NXDN48 channel can transmit", tx_check(&channel, true), RADIO_TX_OK);
    channel.flag3 = CODEPLUG_FLAG3_NXDN96;
    check("an NXDN96 channel is receive only", tx_check(&channel, true), RADIO_TX_RX_ONLY);
    channel.mode = CODEPLUG_MODE_P25;
    check("the NXDN96 bit means nothing on P25", tx_check(&channel, true), RADIO_TX_OK);
    channel.mode = CODEPLUG_MODE_FM;
    channel.flag3 = 0;
    channel.mode = CODEPLUG_MODE_AM;
    check("AM is receive only", tx_check(&channel, true), RADIO_TX_RX_MODE);

    rs.channel = fm;
    rs.has_channel = true;
    rs.requested = fm;
    rs.requested.flag4 = FLAG4_RX_ONLY;
    check("UI reports no pending channel until requested", radio_tx_check(), RADIO_TX_NO_CHANNEL);
    rs.has_requested = true;
    check("UI checks requested channel while radio still has a different channel", radio_tx_check(), RADIO_TX_RX_ONLY);
}

// #481: USB / LSB transmit only while Radio options' SSB TX is on (RAM only, off at every start); off, refused as AM
// is (the transmit screen shows why from this check, radio.c fsm_ptt_refused())
volatile uint8_t ssb_tx_enabled;

static void ssb_tx_off(void)
{
    codeplug_channel_t channel = {.mode = CODEPLUG_MODE_USB, .tx_freq = 14652000};

    ssb_tx_enabled = 0;
    check("SSB TX off: USB is receive only", tx_check(&channel, true), RADIO_TX_RX_MODE);
    channel.mode = CODEPLUG_MODE_LSB;
    check("SSB TX off: LSB is receive only", tx_check(&channel, true), RADIO_TX_RX_MODE);
}

static void ssb_tx_on(void)
{
    static const uint8_t modes[2] = {CODEPLUG_MODE_USB, CODEPLUG_MODE_LSB};

    ssb_tx_enabled = 1;
    for (int m = 0; m < 2; m++) {
        const char *name = (m == 0) ? "USB" : "LSB";
        char label[96];
        codeplug_channel_t channel = {.mode = modes[m], .tx_freq = 14652000};

        snprintf(label, sizeof(label), "SSB TX on: %s can transmit", name);
        check(label, tx_check(&channel, true), RADIO_TX_OK);
        channel.flag4 = FLAG4_RX_ONLY;
        snprintf(label, sizeof(label), "SSB TX on: %s on a receive-only channel refused", name);
        check(label, tx_check(&channel, true), RADIO_TX_RX_ONLY);
        channel.flag4 = 0;
        channel.tx_freq = 12000000;
        snprintf(label, sizeof(label), "SSB TX on: %s in the air band refused", name);
        check(label, tx_check(&channel, true), RADIO_TX_OUT_OF_BAND);
        channel.tx_freq = 15500000;
        settings.tx_freq_limited = 1;
        snprintf(label, sizeof(label), "SSB TX on: %s outside the band limits refused", name);
        check(label, tx_check(&channel, true), RADIO_TX_OUT_OF_BAND);
        settings.tx_freq_limited = 0;
        channel.tx_freq = 14652000;
        locked = false;
        snprintf(label, sizeof(label), "SSB TX on: %s without RF lock refused", name);
        check(label, tx_check(&channel, true), RADIO_TX_RF_NO_LOCK);
        locked = true;
    }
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

// argv: the scenario, then --no-dump (testlib known_fault.run(): nothing else is printed here anyway)
int main(int argc, char **argv)
{
    if ((argc == 3) && (strcmp(argv[2], "--no-dump") == 0)) {
        argc = 2;
    }
    if ((argc == 2) && (strcmp(argv[1], "refusals") == 0)) {
        refusals();
    } else if ((argc == 2) && (strcmp(argv[1], "bands") == 0)) {
        band_limits();
    } else if ((argc == 2) && (strcmp(argv[1], "ssb_tx_off") == 0)) {
        ssb_tx_off();
    } else if ((argc == 2) && (strcmp(argv[1], "ssb_tx_on") == 0)) {
        ssb_tx_on();
    } else {
        return 2;
    }
    printf("END %d\n", failures);
    return failures != 0;
}
