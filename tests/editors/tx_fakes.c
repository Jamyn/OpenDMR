// Under the real transmit screen (tx_screen.c, the TX_SCREEN program): the radio's transmitter, the signals it sends,
// the sounds, the DMR repeater and the APRS PTT beacon, each recorded in order (fake_tx_log).
#include <stdio.h>
#include <string.h>

#include "harness.h"
#include "tx_fakes.h"

#include "aprs.h"
#include "dmr.h"
#include "radio.h"
#include "sound.h"

char fake_tx_log[512];
uint32_t fake_tx_at[32]; // fake_now_ms() of each change logged
int fake_tx_changes;
radio_tx_check_t fake_tx_check = RADIO_TX_OK;
bool fake_repeater_failed;
bool fake_sound_playing;
int fake_aprs_after_ptt;

const int16_t SOUND_TX_TIMEOUT[] = {6, 0};
const int16_t SOUND_DMR_TX_START[] = {7, 0};
const int16_t SOUND_1750[] = {8, 0};

static void log_it(const char *what)
{
    if (fake_tx_log[0] == '\0') {
        fake_tx_changes = 0;
    }
    if (fake_tx_changes < 32) {
        fake_tx_at[fake_tx_changes++] = fake_now_ms();
    }
    strncat(fake_tx_log, what, sizeof(fake_tx_log) - strlen(fake_tx_log) - 1);
}

// What the transmitter does, not each call: keyed or not, with its tones or plain (radio.c: radio_transmit(true)
// after radio_transmit_plain() gives the tones back), the signal it sends; a repeat is a no-op there too
static bool keyed;
static bool plain;
static uint16_t signal1, signal2;
static const int16_t speaker_dtmf[] = {9, 0}; // fake_sound while sound_play_dtmf() has the speaker

radio_tx_check_t radio_tx_check(void) { return fake_tx_check; }
void radio_transmit(bool on)
{
    if ((on != keyed) || (on && plain)) {
        log_it(on ? "on;" : "off;");
    }
    keyed = on;
    plain = false;
}
void radio_transmit_plain(void)
{
    if (!keyed || !plain) {
        log_it("plain;");
    }
    keyed = true;
    plain = true;
}
void radio_tx_signal(uint16_t hz1, uint16_t hz2)
{
    if ((hz1 != signal1) || (hz2 != signal2)) {
        char s[32];
        snprintf(s, sizeof(s), "sig %u %u;", hz1, hz2);
        log_it(s);
    }
    signal1 = hz1;
    signal2 = hz2;
}
bool fake_tx_keyed(void) { return keyed; }
void sound_play_dtmf(uint16_t low, uint16_t high)
{
    (void)low;
    (void)high;
    fake_sound = speaker_dtmf; // the speaker kept on, a pair or silence, until sound_play()
}
bool fake_speaker_quiet(void) { return (fake_sound != speaker_dtmf) && (fake_sound != SOUND_1750); }
bool sound_is_playing(void) { return fake_sound_playing; }
bool dmr_repeater_failed(void) { return fake_repeater_failed; }
void aprs_after_ptt(void) { fake_aprs_after_ptt++; }
