/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * OpenDMR, service: the radio, receive (radio_internal.h). After OpenDM32 functions/trx.c (trxSetModeAndBandwidth(),
 * trxSetFrequency(), trxActivateRx(), trxCheckAnalogSquelch()) and hardware/radioHardwareInterface.c (radioSetRx(),
 * radioAudioAmp(), radioReadRSSIAndNoiseFromRam()), DM32 branches: the channel set up, the FM / AM / SSB squelch, the
 * DMR signal, the S meter, the receive beeps, the audio switch and amplifier, the scan's readings. The squelch ran
 * from RAM while the FM audio went through the baseband and bus activity was heard in it; the FM audio has come
 * straight from the FD6818 since (docs/architecture.md 7), so it runs from the flash. In RAM still: what the DMR
 * interrupts call (radio_dmr_audio()).
 */

#include <stdlib.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "hw.h"
#include "hal.h"
#include "leds.h"
#include "extra_options.h"
#include "trx.h"
#include "modem.h"
#include "settings.h"
#include "factory_cal.h"
#include "ui.h"
#include "sound.h"
#include "codeplug.h"
#include "dmr.h"
#include "p25_radio.h"
#include "nxdn_radio.h"
#include "aprs_radio.h"
#include "aprs.h"
#include "m17_radio.h"
#include "ysf_radio.h"
#include "dstar_radio.h"
#include "dmr_soft.h"
#include "ssb_radio.h"
#include "radio_internal.h"

#define TUNE_SETTLE_MS 20 // after a channel change the FD6818 noise reading is low a moment: no squelch opening
#define SCAN_SETTLE_MS 10 // scanning a digital channel: the signal read only from this long after the retune

#define SQUELCH_MAX        70
#define SQUELCH_STEP       3
#define SQUELCH_STEEP_TO   13 // 60 %: 3 a step up to it (noise 34), then SQUELCH_TIGHTEST
#define SQUELCH_TIGHTEST   32 // a strong signal's speech reads up to it: tighter, the speaker breaks up
#define SQUELCH_HYSTERESIS 3
#define SQUELCH_OPEN_READS  2  // readings under the level in a row that open it: not one dip of the noise (#473); one
                               // while scanning: a step (30 ms by default) has time for one reading after the settle
                               // only, the scan went past every signal (#515)
#define SQUELCH_CLOSE_READS 2  // over the level and the hysteresis in a row that close it: not a loud word
#define SQUELCH_FAST_CLOSE  15 // this far over them: closed at once (the carrier gone), no tail
#define SQUELCH_OPEN       256 // over any noise reading: always open
#define RSSI_SQUELCH_MIN_DBM (-128)
#define RSSI_SQUELCH_STEP    3
#define CSS_HOLD           6 // checks a receive tone may be missing before the speaker closes
// SSB: how long the signal stays under the closing level before the squelch closes (no carrier: the RSSI drops to the
// noise between words). AM closes by the noise, as FM (squelch_check())
#define SQUELCH_HOLD_SSB_MS 500
#define SIGNAL_SAMPLES     10
#define SIGNAL_MOVE        2 // the shown signal follows the average when it moved this much
#define SIGNAL_REDRAW_MS   500 // receiving: a UI_DATA_SIGNAL at least this often, the signal moved or not (#344)
#define RX_END_BEEP_MS     150 // the carrier end beep waits this long, a new carrier in it cancels both
#define BEEP_RX_CARRIER    0x04 // settings.beep_options

// Receive
// Scanning a digital channel: the strongest reading since the retune (SCAN_SETTLE_MS on), and how many were taken
static volatile uint8_t scan_peak;
static volatile uint16_t scan_samples;
static TickType_t scan_settled_at;
static TickType_t settled_at;           // after a channel change, the squelch may open from then on
static uint8_t css_missing = 0;
static uint8_t signal_low = 0; // AM, SSB: checks in a row the signal was under the closing level
static bool rx_end_beep = false; // the carrier end beep is waiting
static TickType_t rx_end_beep_at;
static volatile uint8_t signal_raw = 0;
static volatile uint8_t noise_raw = 255;
static uint8_t samples[SIGNAL_SAMPLES];
static uint8_t sample_index = 0;
static bool samples_empty = true; // tuned: the next reading fills them all
#define DMR_PEAK_SAMPLES 4        // dmr_signal()
static uint8_t dmr_recent[DMR_PEAK_SAMPLES]; // dmr_signal()'s last readings, cleared with the channel
static volatile uint8_t signal_shown = 0;

/* Channel facts */

// FM: transmits, has the noise squelch and the tones
bool is_fm(void)
{
    return rs.has_channel && (rs.channel.mode == CODEPLUG_MODE_FM);
}

// FM, AM, USB, LSB: the FD6818 demodulates, the speaker from its audio output (USB / LSB through the CPU: not, they
// go as the software receivers do, ssb_radio.c)
bool is_analog(void)
{
    return rs.has_channel && codeplug_mode_is_analog(rs.channel.mode) && !ssb_radio_wanted(rs.channel.mode);
}

static trx_demod_t demod_of(uint8_t mode)
{
    return (mode == CODEPLUG_MODE_AM) ? TRX_DEMOD_AM
                                      : (codeplug_mode_is_ssb(mode) ? TRX_DEMOD_SSB : TRX_DEMOD_FM);
}

bool is_wide(void)
{
    return is_fm() && ((rs.channel.flag4 & FLAG4_WIDE) != 0);
}

int radio_band_of(uint32_t frequency)
{
    return (frequency >= UHF_FROM) ? 2 : ((frequency >= B220_FROM) ? 1 : 0);
}

// The noise level a squelch setting opens under (trxCheckAnalogSquelch()); level 1 (0 %): open whatever the noise, as
// on most radios (the noise reading is 8 bits, so it never reaches the level and the hysteresis over it).
// Measured on the FD6818 (#473, HackRF): no signal 60-70, then about 1 a dB lower as a signal rises; a strong carrier
// 16, a strong signal with a 1 kHz tone at 2.5 kHz deviation 28-32 (the modulation counts as noise). 3 a step up to
// 60 % (34; 10 %: 64, a very weak signal opens it); past it 3 a step went under 32 (from 75 %: never open), so 65 to
// 100 % are the tightest that still holds a strong signal's speech
static int noise_level(int sql)
{
    if (sql <= 1) {
        return SQUELCH_OPEN;
    }
    if (sql > SQUELCH_STEEP_TO) {
        return SQUELCH_TIGHTEST;
    }
    return SQUELCH_MAX - ((sql - 1) * SQUELCH_STEP);
}

static int band_default_sql(void)
{
    return settings.squelch_defaults[radio_band_of(rs.channel.rx_freq)];
}

// The channel's (its 0: the band's default)
static int squelch_level(void)
{
    return noise_level((rs.channel.sql != 0) ? rs.channel.sql : band_default_sql());
}

// A carrier by the noise against the squelch level, without the squelch's side effects (the speaker, the LED, the
// beeps): the beacon's busy check on its own frequency. A fully open squelch (level 1) can't tell: free
bool rx_noise_busy(void)
{
    uint8_t signal;
    uint8_t noise;
    int level = squelch_level();

    trx_read_signal(&signal, &noise);
    return (level < SQUELCH_OPEN) && (noise < level);
}

// AM and SSB: the FM noise reading means nothing there, the squelch is on the signal (raw RSSI, 1 dB a step): level 1
// (0 %) always open, then from -128 dBm up by 3 dB a level (-71 dBm at 100 %). 0: open.
static int rssi_squelch_level(void)
{
    int level = (rs.channel.sql != 0) ? rs.channel.sql : settings.squelch_defaults[radio_band_of(rs.channel.rx_freq)];

    if (level <= 1) {
        return 0;
    }
    return RSSI_SQUELCH_MIN_DBM + ((level - 2) * RSSI_SQUELCH_STEP) + ((rs.channel.rx_freq >= UHF_FROM) ? 167 : 177);
}

/* Pins */

void lna(bool on, uint32_t frequency)
{
    gpio_output(PIN_LNA_VHF, on && (frequency < UHF_FROM));
    gpio_output(PIN_LNA_UHF, on && (frequency >= UHF_FROM));
}

// The speaker amplifier: on for the received audio or for a beep (sound.c), off when neither needs it. The audio
// switch: high in FM (the speaker from the FD6818), low during a beep (the beeps come from the baseband's DAC; with the
// switch high they don't reach the speaker). The FM broadcast receiver is on the switch's FD6818 side too: on a
// digital channel the switch is high for it (radio_broadcast_amp())
static volatile bool beep_path = false; // the audio switch to the baseband for a beep
static volatile bool audio_sw_fm = false;
static volatile bool aprs_low = false; // the APRS receiver has the switch low (aprs_gate())
static volatile bool audio_sw_broadcast = false;

static void audio_switch(void)
{
    gpio_output(PIN_AUDIO_SW, (audio_sw_fm || audio_sw_broadcast) && !beep_path);
}

static void RAM_CODE audio_amp(bool on)
{
    taskENTER_CRITICAL();
    rs.audio_needs_amp = on;
    gpio_output(PIN_AUDIO_AMP, rs.audio_needs_amp || rs.beep_needs_amp || rs.broadcast_needs_amp);
    taskEXIT_CRITICAL();
}

/* The APRS receiver (#366): the FD6818's audio through the baseband (the switch low) into the modem's recording,
   aprs_radio.c decoding it. On the channels radio.h names: the channel's rule worked out when it is set up.
   The switch stays high (the FM audio straight from the FD6818, the broadcast receiver heard) until a signal is on
   the channel (aprs_gate()): then low for a look for a packet's preamble; none, back high for the rest of it */

static volatile uint8_t aprs_rx_asked; // RADIO_APRS_RX_* bits
static bool aprs_rx_channel;           // the channel's APRS configuration beacons on it
static uint8_t aprs_rx_config;         // the configuration last read, its beacon frequency (a satellite's Doppler
static uint32_t aprs_rx_config_freq;   // retunes every few seconds: the codeplug not read each time)

void radio_aprs_receive(uint8_t who, bool on)
{
    taskENTER_CRITICAL();
    aprs_rx_asked = on ? (uint8_t)(aprs_rx_asked | who) : (uint8_t)(aprs_rx_asked & ~who);
    taskEXIT_CRITICAL();
    radio_wake();
}

static bool aprs_rx_rule(const codeplug_channel_t *c)
{
    static codeplug_aprs_config_t config; // not on the radio task's stack

    if ((c->mode != CODEPLUG_MODE_FM) || (c->aprs_config_index == 0)) {
        return false;
    }
    if (c->aprs_config_index != aprs_rx_config) {
        if (!codeplug_get_aprs_config(c->aprs_config_index, &config)) {
            return false;
        }
        aprs_rx_config = c->aprs_config_index;
        aprs_rx_config_freq = aprs_config_frequency(&config);
    }
    return (aprs_rx_config_freq == 0) || (aprs_rx_config_freq == c->rx_freq);
}

// The FD6818's audio out with the squelch closed: muted, but on while the APRS receiver has the switch low (#393). It
// decodes the baseband, so a muted audio out left it deaf until the squelch opened, at a high squelch level not even
// under a strong packet; the speaker stays quiet, its amplifier off until the squelch opens
static bool af_out_closed(void)
{
    return aprs_low && is_fm();
}

/* The APRS gate: a signal on the channel by the noise reading, against a level of its own (not the squelch's, nor its
   tone: a packet is decoded under a closed squelch, #393). The switch moves only with the speaker's amplifier off
   (switched under it: a click): an amplifier on goes off first, the switch after APRS_GATE_AMP_STOP_MS.
     IDLE    the switch high, nothing heard
     SETTLE  heard, the amplifier stopping
     CHECK   the switch low, the preamble's flags looked for. The amplifier held off while it is quiet (the baseband's
             whine alone), on from the first loud half as the squelch has it (a voice through the baseband: little
             of it lost). A transmitter's carrier comes
             before its audio (ours ~300 ms): the quiet before is waited out (the speaker had nothing to play),
             APRS_GATE_VOICE_HALVES loud halves without a flag are a voice, APRS_GATE_HINT_HALVES with some
             (a short preamble, or a voice's chance one); aprs_gate_check_ms at most (a carrier quiet so long: no
             packet, the switch high unheard). The first
             APRS_GATE_TRANSIENT_MS after the switch are loud whatever comes (the audio out opened, the carrier
             rising): not counted
     PACKET  found: the switch low until the signal is gone APRS_GATE_HANG_MS (a fade in a satellite's pass is no
             end), the speaker as the squelch has it (through the baseband)
     UP      none: the amplifier stopping before the switch goes high (a gap of ~40 ms in the voice)
     VOICE   the switch high until the signal ends
     LEAVE   the signal ended (a packet's, or in the check), the amplifier stopping before the switch goes high
   A signal is a reading under the channel's quiet noise by APRS_GATE_QUIET_MARGIN, aprs_gate_level at most: on some
   frequencies the noise alone reads about that level (437.8 MHz: 53-66), so one fixed level took the noise for a signal
   about once a second, a cut in an open squelch's sound each time (#394).
   The broadcast receiver playing (its amplifier on) keeps the switch high: a packet heard there is the one that
   opens the squelch and makes it give way (fm_radio.c) */
#define APRS_GATE_AMP_STOP_MS 20 // the amplifier off: silent after this (BROADCAST_AMP_STOP_MS)
#define APRS_GATE_SETTLE_MS   10 // the switch moved: the amplifier on after this (BROADCAST_PATH_SETTLE_MS)
#define APRS_GATE_FLAG_RUNS   6  // flags after flags (all slicers) that make a preamble (3: a voice now and then)
#define APRS_GATE_HANG_MS     250
#define APRS_GATE_VOICE_HALVES 3 // loud halves (32 ms) without a flag after a flag: a voice
#define APRS_GATE_HINT_HALVES  6 // with one or a few
#define APRS_GATE_TRANSIENT_MS 128 // the loud halves not counted from the switch low
#define APRS_GATE_QUIET_MARGIN 12  // a signal this far under the quiet noise (about 1 a dB); the noise alone dips ~10
#define APRS_GATE_QUIET_FALL_MS 1000 // the quiet noise down by 1 this often

enum { GATE_IDLE, GATE_SETTLE, GATE_CHECK, GATE_PACKET, GATE_UP, GATE_VOICE, GATE_LEAVE };

// For the cable (dm32dbg): signals looked at, packets and voices found, how long the last / longest find took
typedef struct {
    uint32_t checks;
    uint32_t packets;
    uint32_t voices;
    uint32_t found_ms;
    uint32_t found_ms_max;
} aprs_gate_stats_t;

volatile uint8_t aprs_gate_level = 61;      // a signal under this noise reading (squelch level 4: 61)
volatile uint16_t aprs_gate_check_ms = 1000; // the look for a preamble, quiet carrier included
volatile aprs_gate_stats_t aprs_gate_stats;
static uint8_t gate = GATE_IDLE;
static TickType_t gate_at;  // the state's start (CHECK, SETTLE, LEAVE), the switch's last move (the others)
static uint32_t gate_runs;  // aprs_radio_flag_runs() at the check's start
static uint32_t gate_loud;  // aprs_radio_loud_halves() at the check's start
static TickType_t gate_heard_at; // PACKET: the signal last there
static bool gate_audio;     // CHECK: a loud half came (the amplifier may be on)
static uint8_t gate_quiet;  // the channel's noise without a signal: its highest readings, up at once, down 1 every
                            // APRS_GATE_QUIET_FALL_MS while nothing is heard; 0: none yet (another channel)
static TickType_t gate_quiet_at; // its last move
static uint8_t gate_reads;  // readings under the gate's level in a row: a signal from SQUELCH_OPEN_READS, as the squelch
                            // has it (one dip of the noise started a check: the speaker cut twice in an open squelch, #394)

static void gate_switch(bool low)
{
    if (low) {
        trx_af_out(true);
    }
    taskENTER_CRITICAL();
    aprs_low = low;
    audio_sw_fm = is_analog() && !low;
    audio_switch();
    taskEXIT_CRITICAL();
    if (!low && is_fm() && !rs.is_transmitting) {
        trx_af_out(rs.has_carrier);
    }
    gate_at = xTaskGetTickCount();
}

// The receiver stopped or not started: the switch high
static void gate_reset(void)
{
    gate = GATE_IDLE;
    gate_switch(false);
}

// The speaker's amplifier may be on (the squelch open): not while the switch is about to move, has just moved
static bool gate_amp_ok(void)
{
    return ((gate == GATE_IDLE) || ((gate == GATE_CHECK) && gate_audio) || (gate == GATE_PACKET) ||
            (gate == GATE_VOICE)) &&
           ((xTaskGetTickCount() - gate_at) >= pdMS_TO_TICKS(APRS_GATE_SETTLE_MS));
}

static void gate_check(TickType_t now)
{
    gate_switch(true);
    gate_runs = aprs_radio_flag_runs();
    gate_loud = aprs_radio_loud_halves();
    gate_audio = false;
    gate = GATE_CHECK;
    gate_at = now;
    aprs_gate_stats.checks++;
}

// The quiet noise followed (gate_quiet), the level a signal reads under: the quiet noise less the margin, not over
// aprs_gate_level
static int gate_level(uint8_t noise, TickType_t now)
{
    if (noise >= gate_quiet) {
        gate_quiet = noise;
        gate_quiet_at = now;
    } else if ((gate == GATE_IDLE) && (gate_reads == 0) &&
               ((now - gate_quiet_at) >= pdMS_TO_TICKS(APRS_GATE_QUIET_FALL_MS))) {
        gate_quiet--;
        gate_quiet_at = now;
    }
    int level = (int)gate_quiet - APRS_GATE_QUIET_MARGIN;
    return (level < aprs_gate_level) ? level : aprs_gate_level;
}

// FM, the receiver running: each squelch check, its noise reading
static void aprs_gate(uint8_t noise)
{
    TickType_t now = xTaskGetTickCount();
    bool broadcast = rs.broadcast_needs_amp;
    bool settled = ((int32_t)(now - settled_at) >= 0); // the readings just after a channel change are low
    int level = settled ? gate_level(noise, now) : aprs_gate_level;
    bool under = !broadcast && settled && (noise < level);

    gate_reads = under ? (uint8_t)((gate_reads < SQUELCH_OPEN_READS) ? (gate_reads + 1) : gate_reads) : 0;
    bool heard = (gate_reads >= SQUELCH_OPEN_READS);
    bool gone = broadcast || (noise > (level + SQUELCH_HYSTERESIS));
    bool stopped = (now - gate_at) >= pdMS_TO_TICKS(APRS_GATE_AMP_STOP_MS);

    if (broadcast && aprs_low) { // its amplifier came on (fm_radio.c after a call): its sound first
        gate_reset();
        return;
    }
    switch (gate) {
    case GATE_IDLE:
        if (heard) {
            if (rs.audio_needs_amp) {
                gate = GATE_SETTLE;
                gate_at = now;
            } else {
                gate_check(now);
            }
        }
        break;
    case GATE_SETTLE:
        if (gone) {
            gate = GATE_IDLE;
        } else if (stopped) {
            gate_check(now);
        }
        break;
    case GATE_CHECK: {
        uint32_t ms = (uint32_t)(now - gate_at) * portTICK_PERIOD_MS;
        uint32_t runs = aprs_radio_flag_runs() - gate_runs;

        if (ms < APRS_GATE_TRANSIENT_MS) {
            gate_loud = aprs_radio_loud_halves();
        }
        uint32_t loud = aprs_radio_loud_halves() - gate_loud;

        gate_audio = gate_audio || (loud > 0);

        if (runs >= APRS_GATE_FLAG_RUNS) {
            gate = GATE_PACKET;
            gate_heard_at = now;
            aprs_gate_stats.packets++;
            aprs_gate_stats.found_ms = ms;
            aprs_gate_stats.found_ms_max = (ms > aprs_gate_stats.found_ms_max) ? ms : aprs_gate_stats.found_ms_max;
        } else if (gone || (ms >= aprs_gate_check_ms) ||
                   (loud >= ((runs == 0) ? APRS_GATE_VOICE_HALVES : APRS_GATE_HINT_HALVES))) {
            gate = gone ? GATE_LEAVE : GATE_UP;
            gate_at = now;
            aprs_gate_stats.voices += gone ? 0 : 1;
            if (!rs.audio_needs_amp) { // nothing to wait for
                gate_switch(false);
                gate = gone ? GATE_IDLE : GATE_VOICE;
            }
        }
        break;
    }
    case GATE_UP:
        if (!rs.audio_needs_amp || stopped) {
            gate_switch(false);
            gate = GATE_VOICE;
        }
        break;
    case GATE_PACKET:
        if (!gone) {
            gate_heard_at = now;
        } else if ((now - gate_heard_at) >= pdMS_TO_TICKS(APRS_GATE_HANG_MS)) {
            gate = GATE_LEAVE;
            gate_at = now;
        }
        break;
    case GATE_LEAVE:
        if (!rs.audio_needs_amp || stopped) {
            gate_switch(false);
            gate = GATE_IDLE;
        }
        break;
    default: // GATE_VOICE
        if (gone) {
            gate = GATE_IDLE;
        }
        break;
    }
}

// Started or stopped as the channel and the requests want it (the radio task: set up, each receive tick)
void aprs_rx_update(void)
{
    bool want = is_fm() && !rs.is_transmitting && !rs.is_scanning && !aprs_tuned_away() &&
                (aprs_rx_asked || aprs_rx_channel);

    if (want == rs.aprs_running) {
        return;
    }
    if (want) {
        rs.aprs_running = aprs_radio_start();
    } else {
        aprs_radio_stop();
        rs.aprs_running = false;
    }
    gate_reset(); // started: the switch high until a signal comes
}

// The speaker's amplifier off first, silent before the recording stops and the switch goes high: both under it were a
// click with the squelch open, at the PTT (#394), as the gate never moves the switch under it
void aprs_rx_stop(void)
{
    if (rs.aprs_running) {
        if (rs.audio_needs_amp) {
            audio_amp(false); // the squelch's: closed by the callers after (transmit_on(), the channel's set up)
            vTaskDelay(pdMS_TO_TICKS(APRS_GATE_AMP_STOP_MS));
        }
        aprs_radio_stop();
        rs.aprs_running = false;
        gate_reset();
    }
}

/* Receive */

void post_signal(void)
{
    ui_event_t ev = {.type = UI_EVENT_DATA, .what = UI_DATA_SIGNAL};

    ui_post(&ev);
}

void squelch_close(void)
{
    audio_amp(false);
    trx_af_out(af_out_closed());
    leds_green(false);
    if (rs.has_carrier || rs.speaker_open) {
        rs.has_carrier = false;
        rs.speaker_open = false;
        post_signal();
    }
    css_missing = 0;
    signal_low = 0;
}

// The standby LED (#415): with the option on, the green LED flashes STANDBY_LED_ON_MS every STANDBY_LED_EVERY_MS
// while nothing is heard and the radio doesn't transmit. A signal owns the LED (the squelch, the voice): a flash it
// meets is left to it
#define STANDBY_LED_EVERY_MS 4000
#define STANDBY_LED_ON_MS    50
static bool standby_lit = false;
static TickType_t standby_at = 0; // lit: when it goes dark; dark: when the next flash is due

static bool rx_heard(void)
{
    return rs.has_carrier || rs.speaker_open || rs.audio_needs_amp;
}

static bool standby(void)
{
    return extra_option(EXTRA_OPTION_STANDBY_LED) && !rx_heard() && !rs.is_transmitting;
}

void standby_led_pass(void)
{
    TickType_t now = xTaskGetTickCount();

    if (standby_lit) {
        if ((int32_t)(now - standby_at) >= 0) {
            standby_lit = false;
            standby_at = now + pdMS_TO_TICKS(STANDBY_LED_EVERY_MS - STANDBY_LED_ON_MS);
            if (!rx_heard()) {
                leds_green(false);
            }
        }
    } else if (standby() && ((int32_t)(now - standby_at) >= 0)) {
        standby_lit = true;
        standby_at = now + pdMS_TO_TICKS(STANDBY_LED_ON_MS);
        leds_green(true);
    }
}

// The squelch may open from ms on (the FD6818's noise reading is low a moment after it is set up)
void rx_settle(uint32_t ms)
{
    settled_at = xTaskGetTickCount() + pdMS_TO_TICKS(ms);
}

// Receive on the channel: radioSetRx(), radioSetFrequency(), radioSetIF(). NXDN96 through the 25 kHz IF bandwidth
// (trx.c bandwidth(); it never transmits)
void receive_on(void)
{
    bool wide = is_wide() || codeplug_channel_nxdn96(&rs.channel);

    modem_pa_drive(0);
    gpio_output(PIN_PA_VHF, false);
    gpio_output(PIN_PA_UHF, false);
    lna(true, rs.channel.rx_freq);
    trx_receive(wide);
    if (is_analog()) {
        modem_fm_receive(wide, factory_cal_rx_dac_gain());
    }
    trx_set_frequency(rs.channel.rx_freq, wide);
    trx_receive(wide);
    trx_set_rx_tone(is_fm() ? rs.channel.rx_tone : CODEPLUG_CSS_NONE);
}

// The channel asked for (radio_set_channel())
void apply_channel(void)
{
    static codeplug_channel_t next; // not on the radio task's stack
    bool valid;

    taskENTER_CRITICAL();
    memcpy(&next, &rs.requested, sizeof(next));
    valid = rs.has_requested;
    rs.has_new_channel = false;
    taskEXIT_CRITICAL();
    tune_channel(&next, valid);
}

#define RETUNE_ONLY_MAX 5000 // 50 kHz (10 Hz units): farther, the whole set up (another band's LNA, calibration)

// The same channel but its frequencies, a little apart (the satellites' Doppler correction, the VFO tuned)
static bool only_retuned(const codeplug_channel_t *next)
{
    static codeplug_channel_t moved; // not on the radio task's stack
    int32_t apart = (int32_t)(next->rx_freq - rs.channel.rx_freq);

    if ((apart > RETUNE_ONLY_MAX) || (apart < -RETUNE_ONLY_MAX)) {
        return false;
    }
    memcpy(&moved, &rs.channel, sizeof(moved));
    moved.rx_freq = next->rx_freq;
    moved.tx_freq = next->tx_freq;
    return memcmp(&moved, next, sizeof(moved)) == 0;
}

void p25_follow_apply(void)
{
    uint32_t frequency;
    uint32_t generation;
    taskENTER_CRITICAL();
    if (!rs.p25_follow_pending) {
        taskEXIT_CRITICAL();
        return;
    }
    frequency = rs.p25_follow_frequency;
    generation = rs.p25_follow_generation;
    rs.p25_follow_pending = false;
    taskEXIT_CRITICAL();

    if (!rs.p25_running || !rs.has_channel || rs.channel.mode != CODEPLUG_MODE_P25 ||
        !codeplug_frequency_is_valid(frequency) || rs.is_transmitting || generation != rs.channel_gen) {
        return;
    }
    if (frequency == rs.channel.rx_freq) {
        return;
    }
    rs.channel.rx_freq = frequency;
    lna(true, frequency);
    trx_tune(frequency);
    p25_radio_rx_retuned();
}

// The radio set up on a channel: the one asked for, or the beacon's frequency for a frame (radio_aprs.c)
void tune_channel(const codeplug_channel_t *next, bool valid)
{
    const factory_cal_t *cal = factory_cal_get();
    bool was_analog = is_analog();

    eco_reset(); // the channel is set up receiving: the power saving starts over

    // An analog channel only retuned: the receiver moved as it is, the squelch and the speaker left as they are (the
    // whole set up below closed the squelch at each step: a gap and a click in a satellite's downlink every few
    // seconds, #104)
    // USB / LSB through the CPU only retuned (the VFO's knob): its oscillator moved, the receiver going on
    if (valid && rs.has_channel && rs.ssbs_running && only_retuned(next)) {
        rs.channel.rx_freq = next->rx_freq;
        rs.channel.tx_freq = next->tx_freq;
        lna(true, rs.channel.rx_freq);
        ssb_radio_retune(rs.channel.rx_freq);
        return;
    }
    if (valid && rs.has_channel && was_analog && only_retuned(next)) {
        rs.channel.rx_freq = next->rx_freq;
        rs.channel.tx_freq = next->tx_freq;
        lna(true, rs.channel.rx_freq);
        trx_tune(rs.channel.rx_freq);
        trx_am_gain_reset(); // AM: the gain from the top on the new frequency
        aprs_rx_channel = aprs_rx_rule(&rs.channel);
        aprs_rx_update();
        return;
    }

    // P25: the modem back to DMR while the channel changes (p25_radio.c), started again below on a P25 channel
    if (rs.p25_running) {
        p25_radio_stop();
        rs.p25_running = false;
    }
    if (rs.nxdn_running) {
        nxdn_radio_stop();
        rs.nxdn_running = false;
    }
    aprs_rx_stop();
    if (rs.m17_running) {
        m17_radio_stop();
        rs.m17_running = false;
    }
    if (rs.ysf_running) {
        ysf_radio_stop();
        rs.ysf_running = false;
    }
    if (rs.dstar_running) {
        dstar_radio_stop();
        rs.dstar_running = false;
    }
    if (rs.dmrs_running) {
        dmr_soft_stop();
        rs.dmrs_running = false;
    }
    if (rs.ssbs_running) {
        ssb_radio_stop();
        rs.ssbs_running = false;
    }

    if (valid) {
        if (!rs.has_channel || (next->rx_freq != rs.channel.rx_freq) || (next->mode != rs.channel.mode)) {
            // not the last channel's peak in the new one's S meter (on the same frequency and mode: still its signal)
            memset(dmr_recent, 0, sizeof(dmr_recent));
        }
        memcpy(&rs.channel, next, sizeof(rs.channel));
    }
    rs.has_channel = valid;
    rs.tx[RFSM_TX_KIND_VOICE] = tx_backend_of(&rs.channel, rs.has_channel);

    // The FM squelch of the channel left; in DMR the engine has the speaker and the LED, and the FD6818 audio register
    // its DMR setting (the FM value there stops the baseband to the HR_C7000: no DMR sync after a retune)
    if (was_analog) {
        squelch_close();
    }
    settled_at = xTaskGetTickCount() + pdMS_TO_TICKS(TUNE_SETTLE_MS);
    gate_quiet = 0; // the APRS gate's quiet noise taken again (aprs_gate())
    scan_settled_at = xTaskGetTickCount() + pdMS_TO_TICKS(SCAN_SETTLE_MS);
    scan_peak = 0;
    scan_samples = 0;
    // FM as the stock firmware: the speaker from the FD6818's audio output; through the baseband (switch low, as the
    // DMR receive needs it) the CPU, flash and display activity was heard in the FM audio
    taskENTER_CRITICAL();
    audio_sw_fm = is_analog();
    audio_switch();
    taskEXIT_CRITICAL();
    // The mic to the FD6818 for FM (high), to the modem's codec for DMR (low), set with the mode as the stock firmware
    // does: switched at each DMR transmission, it put a DC step and a click (to -32000) into the first 100 ms of the
    // capture, sent as a pop at the start of every transmission
    gpio_output(PIN_MIC_MUT, is_analog());
    samples_empty = true;
    signal_shown = 0;
    if (rs.dmr_running && (!rs.has_channel || is_analog())) {
        dmr_leave();
        rs.dmr_running = false;
    }
    if (!rs.has_channel) {
        lna(false, 0);
        trx_idle();
        vox_setup();
        post_signal();
        return;
    }

    if (is_analog()) {
        // FM set up (trxSetModeAndBandwidth()): the baseband, the FD6818 FM table and level, then the channel; AM and
        // SSB the same, then their demodulator
        modem_fm_receive(is_wide(), factory_cal_rx_dac_gain());
        trx_set_fm(factory_cal_analog_rx_volume());
        if (!is_fm()) {
            trx_set_demod(demod_of(rs.channel.mode));
        }
        modem_set_frequency_calibration(cal->valid, cal->osc_tune, cal->rx_adjust, factory_cal_mod_bias(rs.channel.tx_freq));
        receive_on();
        aprs_rx_channel = aprs_rx_rule(&rs.channel);
        aprs_rx_update();
    } else {
        // DMR (trxSetModeAndBandwidth(), trxSetFrequency()): the engine stopped while the frequency changes, the
        // FD6818 DMR table each time (as FM's above: not what the mode before left in it), then the engine started on
        // the channel
        if (rs.dmr_running) {
            dmr_retune();
        }
        trx_set_dmr();
        modem_set_frequency_calibration(cal->valid, cal->osc_tune, cal->rx_adjust, factory_cal_mod_bias(rs.channel.tx_freq));
        receive_on();
        if (rs.dmr_running) {
            dmr_channel(&rs.channel);
        } else {
            dmr_enter(&rs.channel);
            rs.dmr_running = true;
        }
        // P25: the DMR engine set the modem up for 4FSK; the P25 receiver takes it over (physical layer receive)
        if (rs.channel.mode == CODEPLUG_MODE_P25) {
            p25_radio_start();
            rs.p25_running = true;
        }
        // NXDN: the DMR engine stands aside too; the modem records the discriminator (FM) for the NXDN receiver
        if (rs.channel.mode == CODEPLUG_MODE_NXDN) {
            nxdn_radio_start(codeplug_channel_nxdn96(&rs.channel));
            rs.nxdn_running = true;
        }
        // M17: the discriminator recorded and demodulated in software, as NXDN (m17_radio.c)
        if (rs.channel.mode == CODEPLUG_MODE_M17) {
            m17_radio_start();
            rs.m17_running = true;
        }
        // YSF: the same, C4FM as P25's (ysf_radio.c)
        if (rs.channel.mode == CODEPLUG_MODE_YSF) {
            ysf_radio_start();
            rs.ysf_running = true;
        }
        // D-STAR: the same, GMSK (dstar_radio.c)
        if (rs.channel.mode == CODEPLUG_MODE_DSTAR) {
            dstar_radio_start();
            rs.dstar_running = true;
        }
        // DMR: received in software the same way (dmr_soft.c); the engine stands aside but transmits
        if ((rs.channel.mode == CODEPLUG_MODE_DMR) && dmr_soft_wanted()) {
            dmr_soft_start();
            rs.dmrs_running = true;
        }
        // USB / LSB through the CPU: the same recording, the SSB demodulator's audio (ssb_radio.c)
        if (ssb_radio_wanted(rs.channel.mode)) {
            ssb_radio_start(rs.channel.rx_freq, rs.channel.mode == CODEPLUG_MODE_LSB);
            rs.ssbs_running = true;
        }
    }
    vox_setup();
    post_signal();
}

// The shown signal: the average of the last readings, moved only by SIGNAL_MOVE or more (the stock firmware averages
// too; the raw reading jumps a step or two all the time)
static TickType_t signal_posted; // the last UI_DATA_SIGNAL of add_sample()

static void add_sample(uint8_t signal)
{
    uint32_t sum = 0;

    // after a change of channel: the average from the first reading, not climbing from 0 (a dual watch's path, 135 ms,
    // never got to half its signal, and each step of the climb was a UI_DATA_SIGNAL: 70 a second)
    if (samples_empty) {
        if ((int32_t)(xTaskGetTickCount() - settled_at) < 0) {
            return; // the reading not settled yet (rx_settle())
        }
        samples_empty = false;
        memset(samples, signal, sizeof(samples));
    }
    samples[sample_index] = signal;
    sample_index = (uint8_t)((sample_index + 1) % SIGNAL_SAMPLES);
    for (int i = 0; i < SIGNAL_SAMPLES; i++) {
        sum += samples[i];
    }

    int32_t average = (int32_t)(sum / SIGNAL_SAMPLES);
    bool moved = abs(average - (int32_t)signal_shown) >= SIGNAL_MOVE;
    TickType_t now = xTaskGetTickCount();

    if (moved) {
        signal_shown = (uint8_t)average;
    }
    // the signal moved, or something heard on a steady one (a weak signal): the screens drawn, a call's timer moves
    if (moved || (radio_is_receiving() && ((now - signal_posted) >= pdMS_TO_TICKS(SIGNAL_REDRAW_MS)))) {
        post_signal();
        signal_posted = now;
    }
}

/* The carrier beeps (applicationMain.c rxBeepsHandler()): the speaker on and off, the end beep a moment later; none
   while scanning (as the main firmware: beeps aren't allowed while scanning) */


void radio_set_scanning(bool on)
{
    if (on && !rs.dual_watch) { // a scan, not the dual watch (radio_set_dual_watch() comes first)
        radio_monitor(NULL);
    }
    rs.is_scanning = on;
}

bool radio_is_scanning(void)
{
    return rs.is_scanning;
}

void radio_set_dual_watch(bool on)
{
    rs.dual_watch = on;
}

static bool rx_beeps(void)
{
    return !rs.is_scanning && (settings.beep_options & BEEP_RX_CARRIER) && (settings.audio_prompt_mode != SOUND_PROMPT_SILENT);
}

static void rx_beep_begin(void)
{
    if (rx_end_beep) {
        rx_end_beep = false; // the same over, interrupted a moment: no beeps
    } else if (rx_beeps()) {
        sound_play(SOUND_RX_BEGIN);
    }
}

static void rx_beep_end(void)
{
    if (rx_beeps()) {
        rx_end_beep = true;
        rx_end_beep_at = xTaskGetTickCount() + pdMS_TO_TICKS(RX_END_BEEP_MS);
    }
}

// The receive beeps off (a transmission starts)
void rx_beep_cancel(void)
{
    rx_end_beep = false;
}

void rx_beep_end_check(void)
{
    if (rx_end_beep && ((int32_t)(xTaskGetTickCount() - rx_end_beep_at) >= 0)) {
        rx_end_beep = false;
        sound_play(SOUND_RX_END);
    }
}

// A digital channel with a signal on it (dmr_signal()): any, whatever its colour code or timeslot (the FM broadcast
// radio makes way for it: the channel is not received while the radio plays, broadcast_check()). Measured from the
// channel's noise floor, not in dBm: a radio's floor can sit at -107 dBm, where a fixed -105 / -110 took a noise peak
// for a call and never saw the channel free again (#398)
#define DIGITAL_BUSY_DB (8) // over the floor: a signal
#define DIGITAL_FREE_DB (4) // under this again: none
static volatile bool digital_carrier = false;

bool radio_channel_busy(void)
{
    return rs.audio_needs_amp || (digital_carrier && !is_analog());
}

// The channel quiet: not busy for RADIO_QUIET_MS (radio_channel_quiet()); a UI_DATA_SIGNAL when that begins (the
// digital receivers switch their audio without one)
static bool quiet = true;
static TickType_t heard_at;

void quiet_check(void)
{
    bool busy = radio_channel_busy();
    bool now;

    if (busy) {
        heard_at = xTaskGetTickCount();
    }
    now = !busy && ((xTaskGetTickCount() - heard_at) >= pdMS_TO_TICKS(RADIO_QUIET_MS));
    if (now != quiet) {
        quiet = now;
        if (quiet) {
            post_signal();
        }
    }
}

bool radio_channel_quiet(void)
{
    return quiet && !radio_channel_busy(); // busy just now: before quiet_check() sees it
}

// The end of a transmission (a beacon) sets the FD6818's audio out again (trx_dmr_burst_rx()): muted again while
// the FM broadcast receiver has the audio switch (radio_broadcast_amp())
void broadcast_check(void)
{
    static bool transmitted = false;

    if (rs.is_transmitting) {
        transmitted = true;
    } else if (transmitted) {
        transmitted = false;
        if (audio_sw_broadcast) {
            trx_dmr_af(false);
        }
    }
}

// The noise floor under the busy check: the lowest peak, followed down at once and up by 1 dB a second.
// - Not up under a signal: a long call doesn't become the floor. A peak between the two levels still lifts it, or a
//   floor taken from one low reading would hold the channel busy on noise.
// - Taken again on another frequency only, not after a pause in the readings (another mode, the power saving): the
//   receiver may wake under a call, which would become the floor.
// - The readings just after the receiver was tuned or started are low (measured: 6 dB under the floor): none taken
//   for FLOOR_SETTLE_MS. On another frequency no signal is seen meanwhile (UINT8_MAX over any peak); after a pause
//   the floor kept still tells one at once.
#define FLOOR_RISE_MS   1000
#define FLOOR_SETTLE_MS 500
#define FLOOR_PAUSE_MS  (4 * SAMPLE_MS)

static uint8_t noise_floor(uint8_t peak)
{
    static uint8_t level;
    static uint32_t level_freq;
    static TickType_t read_at, tuned_at, risen_at;
    TickType_t now = xTaskGetTickCount();

    if (rs.channel.rx_freq != level_freq) {
        level_freq = rs.channel.rx_freq;
        level = UINT8_MAX;
        tuned_at = now;
    } else if ((now - read_at) >= pdMS_TO_TICKS(FLOOR_PAUSE_MS)) {
        tuned_at = now;
    }
    read_at = now;
    if ((now - tuned_at) < pdMS_TO_TICKS(FLOOR_SETTLE_MS)) {
        // settling (then, on another frequency, the first reading is the floor: peak <= UINT8_MAX)
    } else if (peak <= level) {
        level = peak;
        risen_at = now;
    } else if ((peak < level + DIGITAL_BUSY_DB) && ((now - risen_at) >= pdMS_TO_TICKS(FLOOR_RISE_MS))) {
        level++;
        risen_at = now;
    }
    return level;
}

// DMR: the signal and the noise for the S meter and the engine's SNR check (trxGetSNRMargindBm()); the engine does
// the rest (the green LED, the speaker). The receiver follows the timeslots: a reading in the other slot is the noise
// floor, even under a steady carrier (measured: 120 and 85 in turn), so the S meter takes the highest of the last
// DMR_PEAK_SAMPLES readings (100 ms at SAMPLE_MS: always one in the 30 ms slot of every 60 ms), not their average
void dmr_signal(void)
{
    static uint8_t recent_index;
    uint8_t signal;
    uint8_t noise;
    uint8_t peak = 0;

    trx_read_signal(&signal, &noise);
    signal_raw = signal;
    noise_raw = noise;
    dmr_recent[recent_index] = signal;
    recent_index = (uint8_t)((recent_index + 1) % DMR_PEAK_SAMPLES);
    for (int i = 0; i < DMR_PEAK_SAMPLES; i++) {
        peak = (dmr_recent[i] > peak) ? dmr_recent[i] : peak;
    }
    add_sample(peak);

    int over = (int)peak - (int)noise_floor(peak); // dB: 1 dB a unit
    bool carrier = (over >= DIGITAL_BUSY_DB) || (digital_carrier && (over >= DIGITAL_FREE_DB));

    if (carrier != digital_carrier) {
        digital_carrier = carrier;
        post_signal();
    }
}

// The monitor on this channel (radio_monitor())
static bool monitored(void)
{
    return rs.monitor && (rs.channel.rx_freq == rs.monitor_freq) && (rs.channel.mode == rs.monitor_mode);
}

// Someone on the channel, for the listen before a beacon or a data burst (radio.c): the squelch. An FM squelch held
// open (level 1, the monitor) is open whatever the noise and tells nothing: then the noise against the band's default
// level, which says busy only for a carrier (an open squelch on a satellite's downlink sent nothing, #348)
bool rx_carrier_busy(void)
{
    if (!is_fm() || (!monitored() && (squelch_level() < SQUELCH_OPEN))) {
        return rs.has_carrier || rs.speaker_open;
    }

    int level = noise_level(band_default_sql());
    uint8_t signal;
    uint8_t noise;

    if (level >= SQUELCH_OPEN) {
        return false; // the default open as well: nothing to tell a carrier by
    }
    trx_read_signal(&signal, &noise);
    return noise < level;
}

static uint8_t open_reads;  // squelch_check(): readings under the opening level in a row
static uint8_t close_reads; // over the closing one

void squelch_check(void)
{
    uint8_t signal;
    uint8_t noise;
    bool fm = is_fm();
    // AM by the noise as FM: its gain follows the signal (trx_am_gain_step()), the RSSI stays near one reading
    bool by_noise = fm || (rs.channel.mode == CODEPLUG_MODE_AM);
    uint8_t am_cut = trx_am_gain_step(); // dB the AM gain took off (0 outside AM)
    bool monitor = monitored(); // held open: FM / AM over any noise reading, SSB from 0
    int level = monitor ? (by_noise ? SQUELCH_OPEN : 0) : (by_noise ? squelch_level() : rssi_squelch_level());
    // the receive tone of the channel, unless the analog filter of the quick menu is "none" (trxAnalogFilterLevel)
    bool tone = fm && !monitor && (rs.channel.rx_tone != CODEPLUG_CSS_NONE) && (settings.analog_filter_level != 0);
    bool open;
    bool close;

    trx_read_signal(&signal, &noise);
    signal = (uint8_t)(((signal + am_cut) > 255) ? 255 : (signal + am_cut)); // the S meter: the AM gain added back
    signal_raw = signal;
    noise_raw = noise;
    add_sample(signal);
    if (fm && rs.aprs_running) {
        aprs_gate(noise);
    }

    if (by_noise) {
        // a few readings in a row (interference dips the noise for one, a loud word lifts it), at once when it jumps
        // far over (the carrier gone); held open (SQUELCH_OPEN) over any noise
        open_reads = (noise < level) ? (uint8_t)((open_reads < SQUELCH_OPEN_READS) ? (open_reads + 1) : open_reads) : 0;
        close_reads = (noise > (level + SQUELCH_HYSTERESIS))
                          ? (uint8_t)((close_reads < SQUELCH_CLOSE_READS) ? (close_reads + 1) : close_reads)
                          : 0;
        open = (open_reads >= (rs.is_scanning ? 1 : SQUELCH_OPEN_READS)) || (level == SQUELCH_OPEN);
        close = (close_reads >= SQUELCH_CLOSE_READS) || (noise > (level + SQUELCH_HYSTERESIS + SQUELCH_FAST_CLOSE));
    } else {
        // 3 dB under the opening level, and for the hold time in a row: a moment under it (a dip of the modulation, a
        // pause between words) doesn't close it
        int hold = SQUELCH_HOLD_SSB_MS / SAMPLE_MS; // SSB: no carrier in the pauses

        open = (signal >= level);
        if (signal >= (level - SQUELCH_HYSTERESIS)) {
            signal_low = 0;
        } else if (signal_low < hold) {
            signal_low++;
        }
        close = (signal_low >= hold);
    }
    if (!rs.has_carrier && open && ((int32_t)(xTaskGetTickCount() - settled_at) >= 0)) {
        rs.has_carrier = true;
        css_missing = 0;
        trx_af_out(true);
        leds_green(true);
        post_signal();
    } else if (rs.has_carrier && close) {
        if (rs.speaker_open) {
            rx_beep_end();
        }
        squelch_close();
        return;
    }
    if (!rs.has_carrier) {
        return;
    }

    bool tone_ok = !tone || trx_rx_tone_detected(rs.channel.rx_tone);
    bool amp_ok = !rs.aprs_running || gate_amp_ok(); // the APRS gate moving the switch: the amplifier waits

    if (rs.speaker_open && (rs.audio_needs_amp != amp_ok)) {
        audio_amp(amp_ok);
    }
    if (!rs.speaker_open && tone_ok) {
        rs.speaker_open = true;
        css_missing = 0;
        modem_fm_audio(true);
        audio_amp(amp_ok);
        rx_beep_begin();
        post_signal();
    } else if (rs.speaker_open && !tone_ok) {
        if (++css_missing >= CSS_HOLD) { // a tone is often lost a moment on a strong deviation
            rs.speaker_open = false;
            css_missing = 0;
            audio_amp(false);
            rx_beep_end();
            post_signal();
        }
    } else {
        css_missing = 0;
    }
}

// Scanning a digital channel: a DMR transmission without a repeater is on the air 27.5 ms of every 60, so a step of
// 50 ms sees it only with readings every few ms (SAMPLE_MS would give one or two, maybe in the gap)
bool scan_sampling(void)
{
    return rs.is_scanning && rs.dmr_running && !rs.is_transmitting && !eco_rx_off();
}

void scan_sample(void)
{
    uint8_t signal;
    uint8_t noise;

    if ((int32_t)(xTaskGetTickCount() - scan_settled_at) < 0) {
        return;
    }
    trx_read_signal(&signal, &noise);
    if (signal > scan_peak) {
        scan_peak = signal;
    }
    if (scan_samples < UINT16_MAX) {
        scan_samples++;
    }
}

// The DMR engine's audio amplifier (enableAudioAmp(), disableAudioAmp()): from its task or its interrupts
void RAM_CODE radio_dmr_audio(bool on)
{
    uint32_t psr = irq_save();

    rs.audio_needs_amp = on;
    gpio_output(PIN_AUDIO_AMP, rs.audio_needs_amp || rs.beep_needs_amp || rs.broadcast_needs_amp);
    irq_restore(psr);
}

void radio_beep_path(bool on)
{
    taskENTER_CRITICAL();
    beep_path = on;
    audio_switch();
    taskEXIT_CRITICAL();
}

void radio_beep_amp(bool on)
{
    taskENTER_CRITICAL();
    rs.beep_needs_amp = on;
    gpio_output(PIN_AUDIO_AMP, rs.audio_needs_amp || rs.beep_needs_amp || rs.broadcast_needs_amp);
    taskEXIT_CRITICAL();
}

// The FM broadcast receiver's amplifier, from its task (this waits). As the voice (voice_play.c): the path first, then
// the amplifier; off, the amplifier first, then the path back (switched under a running amplifier: a click). On a
// digital channel the path is the audio switch high, the FD6818's raw audio out muted before: the digital receivers
// take it through the switch low (to the baseband); high, it would be heard (no squelch). The channel is not received
// meanwhile (measured 2026-11-23: the switch high, no DMR call heard); radio_channel_busy() still sees a signal.
#define BROADCAST_PATH_SETTLE_MS 10
#define BROADCAST_AMP_STOP_MS    20

void radio_broadcast_amp(bool on)
{
    if (on && rs.has_channel && !is_analog() && !audio_sw_broadcast) {
        trx_dmr_af(false);
        taskENTER_CRITICAL();
        audio_sw_broadcast = true;
        audio_switch();
        taskEXIT_CRITICAL();
        vTaskDelay(pdMS_TO_TICKS(BROADCAST_PATH_SETTLE_MS));
    }
    taskENTER_CRITICAL();
    rs.broadcast_needs_amp = on;
    gpio_output(PIN_AUDIO_AMP, rs.audio_needs_amp || rs.beep_needs_amp || rs.broadcast_needs_amp);
    taskEXIT_CRITICAL();
    if (!on && audio_sw_broadcast) {
        vTaskDelay(pdMS_TO_TICKS(BROADCAST_AMP_STOP_MS));
        taskENTER_CRITICAL();
        audio_sw_broadcast = false;
        audio_switch();
        taskEXIT_CRITICAL();
        if (rs.has_channel && !is_analog()) {
            trx_dmr_af(true);
        }
    }
}

// FM: the noise under the squelch level (before the tone check)
bool radio_has_carrier(void)
{
    return rs.has_carrier;
}

// The speaker plays a received signal (FM squelch and tone open, or DMR audio)
bool radio_audio_heard(void)
{
    return rs.audio_needs_amp;
}

// Something heard: the FM squelch (and tone) open, or DMR / P25 audio playing (the screens' green line and S meter;
// speaker is the FM squelch's only)
bool radio_is_receiving(void)
{
    return rs.speaker_open || rs.audio_needs_amp;
}

uint8_t radio_signal(void)
{
    return signal_shown;
}

int radio_signal_dbm(void)
{
    return (int)signal_shown - ((rs.channel.rx_freq >= UHF_FROM) ? 167 : 177);
}

uint8_t radio_signal_raw(void)
{
    return signal_raw;
}

uint8_t radio_scan_peak(uint16_t *samples)
{
    taskENTER_CRITICAL();
    uint8_t peak = scan_peak;
    uint16_t n = scan_samples;
    taskEXIT_CRITICAL();

    if (samples != NULL) {
        *samples = n;
    }
    return peak;
}

uint8_t radio_noise(void)
{
    return noise_raw;
}
