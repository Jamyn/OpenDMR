// The station's identity on the air: M17, YSF and D-STAR send the radio name (the CPS's callsign) as the sender, so
// a name with nothing of a callsign in it must not transmit; the ID modes do not send it. Flash: tests/lib/c.
#include <stdio.h>
#include <string.h>

#include "flash_window.h"
#include "radio_internal.h"
#include "scenario.h"
#include "settings.h"
#include "trx.h"

settings_t settings;
radio_shared_t rs;
volatile uint8_t ssb_tx_enabled; // ssb_tx.c: Radio options' SSB TX (codeplug_mode_can_transmit() reads it)

bool trx_locked(void) { return true; }

#define RADIO_NAME 0x00E0 // ADDR_USER_CALLSIGN (codeplug.c): 8 octets, 0xFF or 0 after the last character

static void name(const char *eight)
{
    fw_put(RADIO_NAME, eight, 8);
}

static radio_tx_check_t on(uint8_t mode)
{
    const codeplug_channel_t c = {.mode = mode, .rx_freq = 14652000, .tx_freq = 14652000};
    return tx_check(&c, true);
}

static void setup(void)
{
    fw_erase();
}

static const struct {
    uint8_t mode;
    const char *label;
} CALLSIGN_MODES[] = {{CODEPLUG_MODE_M17, "M17"}, {CODEPLUG_MODE_YSF, "YSF"}, {CODEPLUG_MODE_DSTAR, "D-STAR"}};

static const struct {
    const char *eight;
    const char *label;
} NOT_CALLSIGNS[] = {
    {"\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF", "the name erased"},
    {"\0\0\0\0\0\0\0\0", "the name empty"},
    {"        ", "the name all spaces"},
    {"-/.\xFF\xFF\xFF\xFF\xFF", "the name punctuation only"},
};

// No callsign in the name: the PTT is refused in the modes that send it
static void callsign_modes(void)
{
    char what[80];

    for (size_t m = 0; m < sizeof(CALLSIGN_MODES) / sizeof(CALLSIGN_MODES[0]); m++) {
        for (size_t n = 0; n < sizeof(NOT_CALLSIGNS) / sizeof(NOT_CALLSIGNS[0]); n++) {
            name(NOT_CALLSIGNS[n].eight);
            snprintf(what, sizeof(what), "%s, %s: refused", CALLSIGN_MODES[m].label, NOT_CALLSIGNS[n].label);
            check(what, on(CALLSIGN_MODES[m].mode) != RADIO_TX_OK);
        }
        name("VA3XYZ\xFF\xFF");
        snprintf(what, sizeof(what), "%s, a callsign: transmits", CALLSIGN_MODES[m].label);
        check_int(what, on(CALLSIGN_MODES[m].mode), RADIO_TX_OK);
        name("va3xyz\0\0");
        snprintf(what, sizeof(what), "%s, a callsign in lower case: transmits", CALLSIGN_MODES[m].label);
        check_int(what, on(CALLSIGN_MODES[m].mode), RADIO_TX_OK);
    }
}

// The modes that send an ID, not the name: an erased name changes nothing; the other refusals keep their reason
static void id_modes(void)
{
    static const uint8_t modes[] = {CODEPLUG_MODE_FM, CODEPLUG_MODE_DMR, CODEPLUG_MODE_P25, CODEPLUG_MODE_NXDN};
    char what[80];

    for (size_t m = 0; m < sizeof(modes); m++) {
        snprintf(what, sizeof(what), "mode %u, the name erased: transmits", (unsigned)modes[m]);
        check_int(what, on(modes[m]), RADIO_TX_OK);
    }
    codeplug_channel_t c = {.mode = CODEPLUG_MODE_M17, .tx_freq = 14652000, .flag4 = FLAG4_RX_ONLY};
    check_int("M17 receive only, the name erased: still Rx Only", tx_check(&c, true), RADIO_TX_RX_ONLY);
}

static const scenario_t scenarios[] = {
    {"callsign_modes", callsign_modes},
    {"id_modes", id_modes},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, setup);
}
