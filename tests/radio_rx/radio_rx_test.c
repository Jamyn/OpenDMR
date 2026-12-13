// The radio task's receive side (src/services/radio_rx.c) and its task and API (src/services/radio.c), with the
// real state machine (radio_fsm.c) and transmit check (radio_tx_check.c). The chips, the DMR engine, the digital
// receivers, the transmit backends, the beacon and the data burst are fakes that log what the radio asks of them.
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "hw.h"
#include "hal.h"
#include "trx.h"
#include "modem.h"
#include "settings.h"
#include "factory_cal.h"
#include "ui.h"
#include "sound.h"
#include "leds.h"
#include "systime.h"
#include "dmr.h"
#include "p25_radio.h"
#include "nxdn_radio.h"
#include "m17_radio.h"
#include "dstar_radio.h"
#include "ysf_radio.h"
#include "dmr_soft.h"
#include "radio_internal.h"
#include "radio_task_fakes.h"

volatile uint8_t ssb_tx_enabled; // ssb_tx.c: Radio options' SSB TX (codeplug_mode_can_transmit() reads it)

// The task woken at once (radio_wake()) after ms went by: for timing to the millisecond
static void pass_after(uint32_t ms)
{
    now += ms;
    radio_wake();
    passes(1);
}

/* The chips */

static int pins[256];
static uint8_t air_signal;
static uint8_t air_noise = 255;
static uint16_t air_tone = CODEPLUG_CSS_NONE;
static int signal_reads;

void gpio_output(uint32_t pin, bool level)
{
    pins[pin & 0xFF] = level;
    ev("gpio(%02x,%d)", (unsigned)pin, level);
}

void trx_init(void) { ev("trx_init"); }
void trx_post_init(void) { ev("trx_post_init"); }
bool trx_locked(void) { return true; }
void trx_set_fm(uint8_t rx_volume) { ev("trx_set_fm(%u)", rx_volume); }
void trx_set_dmr(void) { ev("trx_set_dmr"); }
void trx_set_demod(trx_demod_t demod) { ev("trx_set_demod(%d)", (int)demod); }
static uint8_t air_am_cut; // the dB the AM gain loop took off (trx_fd68xx.c), 0 outside AM
void trx_am_gain_reset(void) { ev("trx_am_gain_reset"); }
uint8_t trx_am_gain_step(void) { return air_am_cut; }
void trx_set_frequency(uint32_t frequency, bool wide) { ev("trx_set_frequency(%u,%d)", (unsigned)frequency, wide); }
void trx_tune(uint32_t frequency) { ev("trx_tune(%u)", (unsigned)frequency); }
void trx_receive(bool wide) { ev("trx_receive(%d)", wide); }
void trx_idle(void) { ev("trx_idle"); }
void trx_dmr_af(bool on) { ev("trx_dmr_af(%d)", on); }
void trx_af_out(bool on) { ev("trx_af_out(%d)", on); }
void trx_set_rx_tone(uint16_t tone) { ev("trx_set_rx_tone(%u)", tone); }
bool trx_rx_tone_detected(uint16_t tone) { return (air_tone != CODEPLUG_CSS_NONE) && (tone == air_tone); }

void trx_read_signal(uint8_t *signal, uint8_t *noise)
{
    *signal = air_signal;
    *noise = air_noise;
    signal_reads++;
}

void modem_init(void) { ev("modem_init"); }
void modem_set_frequency_calibration(bool valid, uint8_t osc_tune, uint16_t rx_adjust, uint16_t mod_bias)
{
    ev("modem_cal(%d,%u,%u,%u)", valid, osc_tune, rx_adjust, mod_bias);
}
void modem_fm_receive(bool wide, uint8_t dac_gain) { ev("modem_fm_receive(%d,%u)", wide, dac_gain); }
void modem_fm_audio(bool on) { ev("modem_fm_audio(%d)", on); }
void modem_pa_drive(uint16_t value) { ev("modem_pa_drive(%u)", value); }

static const factory_cal_t cal = {.valid = true, .osc_tune = 85, .rx_adjust = 469};
void factory_cal_init(void) { ev("factory_cal_init"); }
const factory_cal_t *factory_cal_get(void) { return &cal; }
uint8_t factory_cal_analog_rx_volume(void) { return 13; }
uint8_t factory_cal_rx_dac_gain(void) { return 51; }
uint16_t factory_cal_mod_bias(uint32_t frequency) { return (uint16_t)(frequency / 100000); }

void leds_green(bool on) { ev("leds_green(%d)", on); }

static int signal_posts;
bool ui_post(const ui_event_t *e)
{
    if ((e->type == UI_EVENT_DATA) && (e->what == UI_DATA_SIGNAL)) {
        signal_posts++;
        ev("ui_signal");
    }
    return true;
}

settings_t settings;
const int16_t SOUND_RX_BEGIN[1];
const int16_t SOUND_RX_END[1];
void sound_play(const int16_t *melody)
{
    ev("%s", melody == SOUND_RX_BEGIN ? "beep_rx_begin" : (melody == SOUND_RX_END ? "beep_rx_end" : "beep_other"));
}

/* The DMR engine and the digital receivers */

static codeplug_channel_t engine_channel;
static bool engine_busy;
static bool soft_wanted;

void dmr_init(void) { ev("dmr_init"); }
void dmr_start(void) { ev("dmr_start"); }
void dmr_enter(const codeplug_channel_t *c) { ev("dmr_enter"); memcpy(&engine_channel, c, sizeof(engine_channel)); }
void dmr_retune(void) { ev("dmr_retune"); }
void dmr_channel(const codeplug_channel_t *c) { ev("dmr_channel"); memcpy(&engine_channel, c, sizeof(engine_channel)); }
void dmr_leave(void) { ev("dmr_leave"); }
bool dmr_channel_busy(void) { return engine_busy; }
void p25_radio_start(void) { ev("p25_start"); }
void p25_radio_stop(void) { ev("p25_stop"); }
void p25_radio_rx_retuned(void) { ev("p25_retuned"); }
void p25_ev_log(uint16_t event, uint16_t arg) { ev("p25_ev_log(%u,%u)", event, arg); }
void nxdn_radio_start(bool nxdn96) { ev(nxdn96 ? "nxdn96_start" : "nxdn_start"); }
void nxdn_radio_stop(void) { ev("nxdn_stop"); }
void m17_radio_start(void) { ev("m17_start"); }
void m17_radio_stop(void) { ev("m17_stop"); }
void ysf_radio_start(void) { ev("ysf_start"); }
void ysf_radio_stop(void) { ev("ysf_stop"); }
void dstar_radio_start(void) { ev("dstar_start"); }
void dstar_radio_stop(void) { ev("dstar_stop"); }
bool dmr_soft_wanted(void) { return soft_wanted; }
void dmr_soft_start(void) { ev("dmrs_start"); }
void dmr_soft_stop(void) { ev("dmrs_stop"); }

/* The radio's other parts: transmit backends, VOX, power saving, beacon, data burst */

static bool backend_sending;
static int vox_passes;
static bool eco_off;
static bool eco_wakes; // eco_tick() as radio_eco.c's for a beacon asked: the receiver back on, settling

static bool can_start(void) { return true; }
static bool sending(void) { return backend_sending; }
static void voice_start(void) { ev("voice_start"); rs.is_transmitting = true; }
static void voice_stop(void) { ev("voice_stop"); }
static void voice_finished(void) { ev("voice_finished"); rs.is_transmitting = false; }
static void beacon_start(void) { ev("beacon_start"); rs.is_transmitting = true; }
static void beacon_stop(void) { ev("beacon_stop"); }
static void beacon_finished(void) { ev("beacon_finished"); rs.is_transmitting = false; }
static void data_backend_start(void) { ev("data_tx_start"); rs.is_transmitting = true; }
static void data_backend_stop(void) { ev("data_tx_stop"); }
static void data_backend_finished(void) { ev("data_tx_finished"); rs.is_transmitting = false; }
static const tx_backend_t VOICE = {.can_start = can_start, .start = voice_start, .stop = voice_stop,
                                   .sending = sending, .finished = voice_finished};
static const tx_backend_t BEACON = {.can_start = can_start, .start = beacon_start, .stop = beacon_stop,
                                    .sending = sending, .finished = beacon_finished};
static const tx_backend_t DATA = {.can_start = can_start, .start = data_backend_start, .stop = data_backend_stop,
                                  .sending = sending, .finished = data_backend_finished};

const tx_backend_t *tx_backend_of(const codeplug_channel_t *c, bool valid)
{
    ev("tx_backend_of(%d,%d)", (c != NULL) ? c->mode : -1, valid);
    return &VOICE;
}
const tx_backend_t *tx_backend_beacon(void) { ev("tx_backend_beacon"); return &BEACON; }
const tx_backend_t *tx_backend_data(void) { ev("tx_backend_data"); return &DATA; }
void tx_signal_update(void) { ev("tx_signal_update"); }
void rf_start(void) { ev("rf_start"); }
void vox_setup(void) { ev("vox_setup"); }
void vox_pass(void) { vox_passes++; }
void eco_reset(void) { ev("eco_reset"); }
// radio_eco.c eco_tick() with a beacon pending: eco_stop(), rx_power(true): receive_on(), rx_settle(ECO_SETTLE_MS 25)
void eco_tick(void)
{
    if (eco_wakes && eco_off) {
        eco_off = false;
        rx_settle(25);
    }
}
bool eco_rx_off(void) { return eco_off; }
bool extra_option(uint32_t bit) { (void)bit; return false; } // the standby LED: off

static uint16_t aprs_request, data_request;
static bool away, away_busy, burst_ended, burst_failed;
static radio_result_t aprs_last = RADIO_PENDING, data_last = RADIO_PENDING;

void aprs_frame(void) { ev("aprs_frame"); }
bool aprs_take_request(uint16_t *id)
{
    *id = aprs_request;
    aprs_request = 0;
    return *id != 0;
}
void aprs_finished(uint16_t id, radio_result_t result) { ev("aprs_finished(%u,%d)", id, (int)result); aprs_last = result; }
radio_result_t aprs_result(uint16_t id) { (void)id; return aprs_last; }
void aprs_tune(void) { ev("aprs_tune"); }
void aprs_restore(void) { ev("aprs_restore"); }
bool aprs_tuned_away(void) { return away; }
bool aprs_channel_busy(void) { return away_busy; }
uint32_t aprs_listen_ms(void) { return 2000; }
// The APRS receiver (#381): started and stopped by the task; its configuration's frequency (0: any channel)
static uint32_t aprs_config_freq;
static bool aprs_start_ok = true;
uint32_t aprs_config_frequency(const codeplug_aprs_config_t *c)
{
    (void)c;
    return aprs_config_freq;
}
bool aprs_radio_start(void)
{
    ev("aprs_radio_start");
    return aprs_start_ok;
}
void aprs_radio_stop(void) { ev("aprs_radio_stop"); }
// The APRS receiver's counts the carrier gate reads (#475): HDLC flag runs found, loud halves (voice)
static uint32_t flag_runs, loud_halves;
uint32_t aprs_radio_flag_runs(void) { return flag_runs; }
uint32_t aprs_radio_loud_halves(void) { return loud_halves; }

// USB / LSB received through the CPU (ssb_radio.c): wanted for USB / LSB when ssb_rx_on, the calls logged
static bool ssb_rx_on;
bool ssb_radio_wanted(uint8_t mode) { return ssb_rx_on && codeplug_mode_is_ssb(mode); }
void ssb_radio_start(uint32_t rx_freq, bool lsb)
{
    (void)rx_freq;
    ev(lsb ? "ssb_radio_start lsb" : "ssb_radio_start usb");
}
void ssb_radio_stop(void) { ev("ssb_radio_stop"); }
void ssb_radio_retune(uint32_t rx_freq)
{
    (void)rx_freq;
    ev("ssb_radio_retune");
}
bool data_take_request(uint16_t *id)
{
    *id = data_request;
    data_request = 0;
    return *id != 0;
}
void data_finished(uint16_t id, radio_result_t result) { ev("data_finished(%u,%d)", id, (int)result); data_last = result; }
radio_result_t data_result(uint16_t id) { (void)id; return data_last; }
void data_start(void) { ev("data_start"); }
bool data_ended(void) { return burst_ended; }
bool data_failed(void) { return burst_failed; }
void data_cancel(void) { ev("data_cancel"); }
uint32_t data_listen_ms(void) { return 2000; }

/* Set up */

// A channel as the codeplug gives it (filled in place: the radio compares channels byte for byte, padding too)
static void chan(codeplug_channel_t *c, uint8_t mode, uint32_t frequency)
{
    memset(c, 0, sizeof(*c));
    memset(c->name, 0xFF, sizeof(c->name));
    c->rx_freq = frequency;
    c->tx_freq = frequency;
    c->mode = mode;
    c->rx_tone = CODEPLUG_CSS_NONE;
    c->tx_tone = CODEPLUG_CSS_NONE;
    c->sql = 5;
}

static void copy(codeplug_channel_t *to, const codeplug_channel_t *from)
{
    memcpy(to, from, sizeof(*to));
}

static void boot(void)
{
    settings.squelch_defaults[0] = 3;
    settings.squelch_defaults[1] = 4;
    settings.squelch_defaults[2] = 6;
    settings.analog_filter_level = 1;
    settings.audio_prompt_mode = SOUND_PROMPT_BEEP;
    radio_init();
    radio_start();
    log_reset();
}

// The channel given, and the task's pass that applies it
static void tune(const codeplug_channel_t *c)
{
    log_reset();
    signal_posts = 0;
    radio_set_channel(c);
    passes(1);
}

// The FM squelch level for a squelch setting (2 - 21; 1 opens on any noise): the noise reading it opens under. #480: 3 a step down to 34
// at 13 (60 %), then 32 from 14 (65 %) to 20, the tightest that a strong signal's speech still holds
static int fm_level(int sql)
{
    return (sql > 13) ? 32 : 70 - (sql - 1) * 3;
}

// #480: the squelch opens after 2 readings in a row under its level, closes after 2 over the level + 3, at once 15
// over that
#define SQUELCH_READS 2
#define FAST_CLOSE    (3 + 15 + 1)

static void expect_squelch(const char *label, bool carrier, bool speaker)
{
    check(radio_has_carrier() == carrier, "%s: carrier %d, expected %d", label, radio_has_carrier(), carrier);
    check(rs.speaker_open == speaker, "%s: speaker %d, expected %d", label, rs.speaker_open, speaker);
    check(radio_audio_heard() == speaker, "%s: audio heard %d, expected %d", label, radio_audio_heard(), speaker);
    check(pins[PIN_AUDIO_AMP] == speaker, "%s: speaker amplifier pin %d, expected %d", label, pins[PIN_AUDIO_AMP],
          speaker);
}

// radio_rx.c's digital noise floor (#404): no reading taken for FLOOR_SETTLE_MS (500) after a tune, then the first
// is the floor; busy DIGITAL_BUSY_DB (8) over it, free again under DIGITAL_FREE_DB (4); up 1 dB a FLOOR_RISE_MS (1000)
#define FLOOR_SETTLE_PASSES ((500 / SAMPLE_MS) + 1)
#define BUSY_DB             8
#define FREE_DB             4

/* Scenarios */

// Power on: the pins safe, the chips set up in order, the task and the engine started
static void init_order(void)
{
    codeplug_channel_t c;

    radio_init();
    ORDER("radio_init", "tx_backend_of(-1,0)", "tx_backend_beacon", "tx_backend_data", "gpio(2f,0)", "gpio(35,0)",
          "gpio(37,0)", "gpio(23,0)", "gpio(22,0)", "gpio(24,0)", "factory_cal_init", "trx_init", "modem_init",
          "trx_post_init", "modem_pa_drive(0)", "dmr_init");
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    radio_set_channel(&c);
    check(notifies == 0, "a channel given before the task exists woke it %d times", notifies);
    check(radio_rx_frequency() == 14652000, "radio_rx_frequency() is %u before the task", radio_rx_frequency());
    log_reset();
    radio_start();
    ORDER("radio_start", "rf_start", "dmr_start");
    check(strcmp(radio_state_name(), "rx") == 0, "the state after start is %s, expected rx", radio_state_name());
    passes(1);
    check(has("trx_set_frequency(14652000,0)"), "the channel given before start not tuned on the first pass");
}

// FM: opens under the level, closes over level + 3 (trxCheckAnalogSquelch()), each after 2 readings in a row (#480);
// level from the channel, else the band's
static void squelch_fm(void)
{
    codeplug_channel_t c;
    int level = fm_level(5);

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    air_noise = 200;
    tune(&c);
    expect_squelch("noise over the level", false, false);

    air_noise = (uint8_t)level;
    passes(SQUELCH_READS);
    expect_squelch("noise at the level", false, false);

    // #480: one reading under the level is a dip of the noise, not a signal
    air_noise = (uint8_t)(level - 1);
    passes(1);
    expect_squelch("one reading one under the level", false, false);
    air_noise = (uint8_t)level;
    passes(1);
    air_noise = (uint8_t)(level - 1);
    passes(1);
    expect_squelch("one under the level, at it, one under again", false, false);
    log_reset();
    signal_posts = 0;
    passes(1);
    expect_squelch("noise one under the level twice in a row", true, true);
    check(radio_is_receiving(), "the squelch open but not receiving");
    // the carrier first (audio out, green LED, the UI told), then the speaker (the audio, the amplifier, told again)
    ORDER("opening", "trx_af_out(1)", "leds_green(1)", "ui_signal", "modem_fm_audio(1)", "gpio(35,1)", "ui_signal");
    check(signal_posts == 2, "opening posted %d signal events, expected 2", signal_posts);

    air_noise = (uint8_t)(level + 3);
    passes(SQUELCH_READS + 1);
    expect_squelch("noise at level + hysteresis", true, true);

    // #480: one reading over the level + 3 is a loud word, not the carrier gone
    air_noise = (uint8_t)(level + 4);
    passes(1);
    expect_squelch("one reading over level + hysteresis", true, true);
    air_noise = (uint8_t)(level + 3);
    passes(1);
    air_noise = (uint8_t)(level + 4);
    passes(1);
    expect_squelch("over level + hysteresis, at it, over again", true, true);
    log_reset();
    signal_posts = 0;
    passes(1);
    expect_squelch("noise over level + hysteresis twice in a row", false, false);
    check(!radio_is_receiving(), "closed but still receiving");
    ORDER("closing", "gpio(35,0)", "trx_af_out(0)", "leds_green(0)", "ui_signal");
    check(signal_posts == 1, "closing posted %d signal events, expected 1", signal_posts);

    // #480: 15 over the level + 3, the carrier gone: closed by one reading, no tail; 14 over: a loud word
    air_noise = 0;
    passes(SQUELCH_READS);
    expect_squelch("open again", true, true);
    air_noise = (uint8_t)(level + FAST_CLOSE - 1);
    passes(1);
    expect_squelch("one reading 14 over level + hysteresis", true, true);
    air_noise = 0;
    passes(1);
    air_noise = (uint8_t)(level + FAST_CLOSE);
    passes(1);
    expect_squelch("one reading 15 over level + hysteresis: closed at once", false, false);

    // Another channel: the squelch closed at once, then held shut while the receiver settles (20 ms)
    air_noise = 0;
    passes(SQUELCH_READS);
    expect_squelch("open again", true, true);
    codeplug_channel_t u;
    chan(&u, CODEPLUG_MODE_FM, 44600000);
    u.sql = 8;
    tune(&u);
    expect_squelch("just after a channel change", false, false);
    check(has("ui_signal"), "a channel change didn't tell the UI");
    pass_after(19);
    expect_squelch("19 ms after the change", false, false);
    pass_after(1);
    passes(SQUELCH_READS);
    expect_squelch("settled, then 2 readings under the level", true, true);
    // the new channel's own level
    air_noise = (uint8_t)(fm_level(8) + 3);
    passes(SQUELCH_READS);
    expect_squelch("UHF channel at level + 3", true, true);
    air_noise = (uint8_t)(fm_level(8) + 4);
    passes(SQUELCH_READS);
    expect_squelch("UHF channel over level + 3", false, false);
    air_noise = (uint8_t)fm_level(8);
    passes(SQUELCH_READS);
    expect_squelch("UHF channel at its level", false, false);
    air_noise = (uint8_t)(fm_level(8) - 1);
    passes(SQUELCH_READS);
    expect_squelch("UHF channel under its level", true, true);

    // Squelch 0 on the channel: the settings' default of the band (VHF up to 200 MHz, 220 up to 280 MHz, UHF)
    static const struct {
        uint32_t frequency;
        int band;
    } edges[] = {{19999999, 0}, {20000000, 1}, {27999999, 1}, {28000000, 2}, {14652000, 0}};
    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); i++) {
        int l = fm_level(settings.squelch_defaults[edges[i].band]);

        check(radio_band_of(edges[i].frequency) == edges[i].band, "radio_band_of(%u) is %d, expected %d",
              (unsigned)edges[i].frequency, radio_band_of(edges[i].frequency), edges[i].band);
        chan(&c, CODEPLUG_MODE_FM, edges[i].frequency);
        c.sql = 0;
        air_noise = 255;
        tune(&c);
        passes(1);
        air_noise = (uint8_t)l;
        passes(SQUELCH_READS);
        check(!radio_has_carrier(), "squelch default at %u: open at noise %d (its level)", (unsigned)edges[i].frequency,
              l);
        air_noise = (uint8_t)(l - 1);
        passes(SQUELCH_READS);
        check(radio_has_carrier(), "squelch default at %u: closed at noise %d (under its level)",
              (unsigned)edges[i].frequency, l - 1);
    }

    // Squelch 1 (0 %): open whatever the noise, the beacon's busy check can't tell (free)
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    c.sql = 1;
    air_noise = 255;
    tune(&c);
    passes(1);
    expect_squelch("squelch 1 with full noise", true, true);
    check(!rx_noise_busy(), "squelch 1: the busy check says busy");
    c.sql = 5;
    tune(&c);
    air_noise = (uint8_t)(level - 1);
    check(rx_noise_busy(), "squelch 5: noise under the level not busy");
    air_noise = (uint8_t)level;
    check(!rx_noise_busy(), "squelch 5: noise at the level busy");
}

// CTCSS / DCS: the carrier alone keeps the speaker muted; a missing tone closes it after 6 checks in a row
static void tones(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    c.rx_tone = 1000; // 100.0 Hz
    air_noise = 0;
    tune(&c);
    check(has("trx_set_rx_tone(1000)"), "the channel's receive tone not set in the FD6818");
    passes(SQUELCH_READS);
    expect_squelch("carrier without the tone", true, false);
    check(!radio_is_receiving(), "a carrier without its tone counts as receiving");
    air_tone = 1035;
    passes(2);
    expect_squelch("carrier with another tone", true, false);

    air_tone = 1000;
    passes(1);
    expect_squelch("carrier with the tone", true, true);
    check(radio_is_receiving(), "carrier with the tone not receiving");

    air_tone = CODEPLUG_CSS_NONE;
    passes(5);
    expect_squelch("tone missing 5 checks", true, true);
    log_reset();
    passes(1);
    expect_squelch("tone missing 6 checks", true, false);
    ORDER("tone lost", "gpio(35,0)", "ui_signal");
    check(!has("trx_af_out(0)"), "the tone lost closed the carrier squelch too");

    // a tone back between the misses starts the count over
    air_tone = 1000;
    passes(1);
    air_tone = CODEPLUG_CSS_NONE;
    passes(5);
    air_tone = 1000;
    passes(1);
    air_tone = CODEPLUG_CSS_NONE;
    passes(5);
    expect_squelch("5 misses, the tone, 5 misses", true, true);
    passes(1);
    expect_squelch("then the sixth", true, false);

    // the analog filter "none" (the editing screen): the tone isn't asked for
    settings.analog_filter_level = 0;
    passes(1);
    expect_squelch("filter none without the tone", true, true);
    settings.analog_filter_level = 1;

    // DCS (octal digits and flags): the same decision, the channel's code asked
    chan(&c, CODEPLUG_MODE_FM, 14700000);
    c.rx_tone = 0x8023;
    air_tone = CODEPLUG_CSS_NONE;
    tune(&c);
    check(has("trx_set_rx_tone(%u)", 0x8023), "the channel's DCS code not set in the FD6818");
    passes(2);
    expect_squelch("carrier without the DCS code", true, false);
    air_tone = 0x8023;
    passes(1);
    expect_squelch("carrier with the DCS code", true, true);

    // AM: no tones (its receive tone is ignored, the FD6818's detector off)
    chan(&c, CODEPLUG_MODE_AM, 12000000);
    c.rx_tone = 1000;
    c.sql = 1;
    air_tone = CODEPLUG_CSS_NONE;
    tune(&c);
    check(has("trx_set_rx_tone(%u)", CODEPLUG_CSS_NONE), "an AM channel's receive tone set in the FD6818");
    passes(1);
    expect_squelch("AM channel with a receive tone, squelch 1", true, true);
}

// AM: the squelch on the noise reading, as FM (#374: the AM gain follows the signal, so the RSSI stays near one
// reading). SSB: on the signal (-128 dBm + 3 dB a level), closing 3 dB under it after the hold time
static void squelch_am_ssb(void)
{
    codeplug_channel_t c, n;
    int level = fm_level(5);

    boot();
    chan(&c, CODEPLUG_MODE_AM, 12000000);
    c.flag4 = FLAG4_WIDE;
    air_signal = 255; // a strong carrier doesn't open it: the noise does
    air_noise = 200;
    tune(&c);
    check(has("trx_set_demod(%d)", TRX_DEMOD_AM), "AM channel: AM demodulator not set");
    check(has("trx_set_frequency(12000000,0)"), "AM channel tuned wide (only FM has the 25 kHz flag)");
    check(has("trx_set_fm(13)"), "AM channel: the FD6818 analog table not loaded with the factory level");
    passes(1);
    expect_squelch("AM strong signal, noise over the level", false, false);
    air_noise = (uint8_t)level;
    passes(SQUELCH_READS);
    expect_squelch("AM noise at the level", false, false);
    // #480: AM by the noise as FM, so 2 readings in a row open and close it too
    air_signal = 0;
    air_noise = (uint8_t)(level - 1);
    passes(1);
    expect_squelch("AM noise one under the level once", false, false);
    passes(1);
    expect_squelch("AM noise one under the level twice, no RSSI", true, true);
    air_noise = (uint8_t)(level + 3);
    passes(SQUELCH_READS);
    expect_squelch("AM noise at level + hysteresis", true, true);
    air_noise = (uint8_t)(level + 4);
    passes(1);
    expect_squelch("AM noise over level + hysteresis once", true, true);
    passes(1);
    expect_squelch("AM noise over level + hysteresis twice: closed, no 500 ms hold", false, false);
    air_noise = 0;
    passes(SQUELCH_READS);
    air_noise = (uint8_t)(level + FAST_CLOSE);
    passes(1);
    expect_squelch("AM noise 15 over level + hysteresis: closed at once", false, false);

    // The S meter: the dB the AM gain took off added back, up to the top of the reading
    air_noise = 0;
    air_signal = 100;
    air_am_cut = 20;
    passes(1);
    check(radio_signal_raw() == 120, "AM S meter %u, expected 100 + the 20 dB gain cut", radio_signal_raw());
    air_signal = 250;
    passes(1);
    check(radio_signal_raw() == 255, "AM S meter %u past the top, expected 255", radio_signal_raw());
    air_am_cut = 0;

    // A retune (12.5 kHz): the AM gain from the top on the new frequency
    copy(&n, &c);
    n.rx_freq += 1250;
    n.tx_freq += 1250;
    tune(&n);
    check(has("trx_tune(12001250)") && count_prefix("trx_set_frequency") == 0, "AM 12.5 kHz move not a retune");
    check(has("trx_am_gain_reset"), "AM retune didn't start the gain over");

    // SSB: held 500 ms
    chan(&c, CODEPLUG_MODE_USB, 14652000);
    level = -128 + (5 - 2) * 3 + 177;
    air_signal = (uint8_t)level;
    tune(&c);
    check(has("trx_set_demod(%d)", TRX_DEMOD_SSB), "USB channel: SSB demodulator not set");
    passes(1);
    expect_squelch("USB at the level", true, true);
    air_signal = 0;
    passes(19);
    expect_squelch("USB quiet 475 ms", true, true);
    passes(1);
    expect_squelch("USB quiet 500 ms", false, false);

    // LSB at squelch 1: always open
    chan(&c, CODEPLUG_MODE_LSB, 14700000);
    c.sql = 1;
    air_signal = 0;
    tune(&c);
    check(has("trx_set_demod(%d)", TRX_DEMOD_SSB), "LSB channel: SSB demodulator not set");
    passes(1);
    expect_squelch("LSB squelch 1, no signal", true, true);
}

// FM set up: the codeplug's frequency, bandwidth, tone; the LNA of its band; the audio switch and mic to the FD6818
// The monitor (#313): on an analog channel the squelch held open over any noise and the tone not checked; never on a
// digital one; off with the PTT, another channel (frequency or mode) or a scan, not with the dual watch
static void monitor(void)
{
    codeplug_channel_t c, d;

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    c.rx_tone = 1000; // 100.0 Hz, never on the air here
    air_noise = 255;
    tune(&c);
    expect_squelch("monitor off: only noise", false, false);
    signal_posts = 0;
    radio_monitor(&c);
    check(radio_monitoring() && radio_monitoring_channel(&c), "the monitor not on");
    check(signal_posts == 1, "the monitor on: %d signal events, expected 1 (the status bar)", signal_posts);
    passes(1);
    expect_squelch("monitor: open over the noise, the tone not checked", true, true);
    radio_monitor(NULL);
    passes(1);
    expect_squelch("monitor off: shut again", false, false);

    chan(&d, CODEPLUG_MODE_DMR, 14652000);
    radio_monitor(&d);
    check(!radio_monitoring() && !radio_monitoring_channel(&d), "the monitor on for a DMR channel");

    // the PTT, and the plain FM transmission (DTMF), end it
    radio_monitor(&c);
    radio_transmit(true);
    check(!radio_monitoring(), "the monitor kept over the PTT");
    radio_transmit(false);
    passes(3);
    radio_monitor(&c);
    radio_transmit_plain();
    check(!radio_monitoring(), "the monitor kept over a plain transmission");
    radio_transmit(false);
    passes(3);

    // the same channel again keeps it; another frequency or another mode ends it
    radio_monitor(&c);
    copy(&d, &c);
    d.sql = 9;
    tune(&d);
    check(radio_monitoring_channel(&d), "the monitor ended by the same channel given again");
    d.rx_freq = 14654000;
    check(!radio_monitoring_channel(&d), "the monitor said on for another frequency");
    tune(&d);
    check(!radio_monitoring(), "the monitor kept on another frequency");
    tune(&c);
    radio_monitor(&c);
    copy(&d, &c);
    d.mode = CODEPLUG_MODE_AM;
    tune(&d);
    check(!radio_monitoring(), "the monitor kept on another mode");

    // AM held open from no signal at all
    air_signal = 0;
    radio_monitor(&d);
    passes(1);
    expect_squelch("AM monitor: open with no signal", true, true);
    radio_monitor(NULL);
    passes(30);
    expect_squelch("AM monitor off: shut", false, false);

    // a scan ends it, the dual watch (its paths as a scan) does not
    tune(&c);
    radio_monitor(&c);
    radio_set_scanning(true);
    check(!radio_monitoring(), "the monitor kept over a scan");
    radio_set_scanning(false);
    radio_monitor(&c);
    radio_set_dual_watch(true);
    radio_set_scanning(true);
    check(radio_monitoring(), "the monitor ended by the dual watch");
    radio_set_scanning(false);
    radio_set_dual_watch(false);
}

static void tune_fm(void)
{
    codeplug_channel_t c, same;

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    c.tx_freq = 14712000;
    c.flag4 = FLAG4_WIDE;
    c.rx_tone = 885;
    tune(&c);
    ORDER("FM wide VHF", "eco_reset", "tx_backend_of(0,1)", "gpio(2f,1)", "gpio(2e,1)", "modem_fm_receive(1,51)",
          "trx_set_fm(13)", "modem_cal(1,85,469,147)", "modem_pa_drive(0)", "gpio(37,0)", "gpio(23,0)", "gpio(22,1)",
          "gpio(24,0)", "trx_set_frequency(14652000,1)", "trx_set_rx_tone(885)", "vox_setup", "ui_signal");
    check(!has("trx_set_demod(%d)", TRX_DEMOD_FM) && count_prefix("trx_set_demod") == 0,
          "FM channel set a demodulator (trx_set_fm() is FM)");
    check(count_prefix("dmr_") == 0, "FM channel from none touched the DMR engine");
    check(pins[PIN_AUDIO_SW] == 1 && pins[PIN_MIC_MUT] == 1, "FM: audio switch %d, mic %d, expected both high",
          pins[PIN_AUDIO_SW], pins[PIN_MIC_MUT]);
    check(is_fm() && is_analog() && is_wide(), "FM wide channel facts wrong");
    check(radio_rx_frequency() == 14652000, "radio_rx_frequency() %u", radio_rx_frequency());
    check(radio_get_channel(&same) && memcmp(&same, &c, sizeof(c)) == 0, "radio_get_channel() not the channel given");
    check(!radio_channel_is_dmr(), "an FM channel is DMR");
    check(strcmp(radio_state_name(), "rx") == 0, "state %s, expected rx", radio_state_name());

    // the same channel again: nothing
    int before = notifies;
    log_reset();
    copy(&same, &c);
    radio_set_channel(&same);
    passes(1);
    check(notifies == before, "the same channel again woke the task");
    check(count_prefix("trx_") == 0, "the same channel again set the FD6818 up again");

    // narrow UHF: LNA UHF, narrow
    chan(&c, CODEPLUG_MODE_FM, 44600000);
    tune(&c);
    check(has("trx_set_frequency(44600000,0)"), "narrow UHF FM not tuned narrow");
    check(pins[PIN_LNA_UHF] == 1 && pins[PIN_LNA_VHF] == 0, "UHF channel: LNA VHF %d UHF %d", pins[PIN_LNA_VHF],
          pins[PIN_LNA_UHF]);
    check(!is_wide(), "narrow channel is wide");

    // the LNA band edge (280 MHz)
    chan(&c, CODEPLUG_MODE_FM, 27999999);
    tune(&c);
    check(pins[PIN_LNA_VHF] == 1 && pins[PIN_LNA_UHF] == 0, "279.99999 MHz: LNA VHF %d UHF %d", pins[PIN_LNA_VHF],
          pins[PIN_LNA_UHF]);
    chan(&c, CODEPLUG_MODE_FM, 28000000);
    tune(&c);
    check(pins[PIN_LNA_VHF] == 0 && pins[PIN_LNA_UHF] == 1, "280 MHz: LNA VHF %d UHF %d", pins[PIN_LNA_VHF],
          pins[PIN_LNA_UHF]);

    // none: receiver idle, LNAs off, muted
    air_noise = 0;
    passes(2);
    expect_squelch("open before none", true, true);
    log_reset();
    radio_set_channel(NULL);
    passes(1);
    ORDER("no channel", "tx_backend_of(0,0)", "gpio(35,0)", "trx_af_out(0)", "gpio(22,0)", "gpio(24,0)", "trx_idle",
          "vox_setup", "ui_signal");
    expect_squelch("no channel", false, false);
    check(pins[PIN_AUDIO_SW] == 0, "no channel: audio switch still to the FD6818");
    check(radio_rx_frequency() == 0 && !radio_get_channel(&same), "no channel still reported");
    check(!is_fm() && !is_analog(), "no channel is FM");
    passes(3);
    expect_squelch("no channel, noise low", false, false);
}

// Digital channels: the FD6818 DMR table at each change (#484: not what USB / LSB left in it), the engine on the
// codeplug's channel, each mode's receiver started and the last one stopped
static void tune_digital(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    c.tx_colour = 3;
    c.contact = 91;
    c.rx_group_list = 2;
    c.flag2 = 0x40;
    c.flag4 = FLAG4_WIDE;
    c.rx_tone = 1000;
    tune(&c);
    ORDER("DMR from none", "tx_backend_of(1,1)", "gpio(2f,0)", "gpio(2e,0)", "trx_set_dmr", "modem_cal(1,85,469,430)",
          "trx_set_frequency(43000000,0)", "trx_set_rx_tone(65535)", "dmr_enter", "vox_setup", "ui_signal");
    check(memcmp(&engine_channel, &c, sizeof(c)) == 0, "the DMR engine not given the codeplug's channel (colour code, "
          "timeslot, contact, group list)");
    check(count_prefix("modem_fm_receive") == 0 && count_prefix("trx_set_fm") == 0, "DMR channel set FM up");
    check(radio_channel_is_dmr() && !is_analog() && !is_wide(), "DMR channel facts wrong");

    codeplug_channel_t d;
    chan(&d, CODEPLUG_MODE_DMR, 43012500);
    d.tx_colour = 7;
    tune(&d);
    // #484: the DMR table written again on every change to a digital mode, the engine only retuned
    ORDER("DMR to DMR", "dmr_retune", "trx_set_dmr", "trx_set_frequency(43012500,0)", "dmr_channel");
    check(count("trx_set_dmr") == 1, "DMR to DMR: the FD6818 DMR table written %d times, expected once",
          count("trx_set_dmr"));
    check(!has("dmr_enter") && !has("dmr_leave"), "DMR to DMR entered the engine again");
    check(memcmp(&engine_channel, &d, sizeof(d)) == 0, "DMR to DMR: the engine not on the new channel");

    static const struct {
        uint8_t mode;
        const char *start, *stop_next;
    } modes[] = {{CODEPLUG_MODE_P25, "p25_start", "p25_stop"}, {CODEPLUG_MODE_NXDN, "nxdn_start", "nxdn_stop"},
                 {CODEPLUG_MODE_M17, "m17_start", "m17_stop"}, {CODEPLUG_MODE_YSF, "ysf_start", "ysf_stop"}};
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        chan(&c, modes[i].mode, 43000000 + (uint32_t)i * 10000);
        tune(&c);
        ORDER(modes[i].start, "dmr_retune", "trx_set_dmr", "dmr_channel", modes[i].start);
        check(count_prefix(modes[i].start) == 1, "%s once", modes[i].start);
        if (i > 0) {
            check(has(modes[i - 1].stop_next), "%s: %s missing", modes[i].start, modes[i - 1].stop_next);
        }
    }
    soft_wanted = true;
    chan(&c, CODEPLUG_MODE_DMR, 43100000);
    tune(&c);
    ORDER("DMR in software", "ysf_stop", "dmr_channel", "dmrs_start");
    soft_wanted = false;
    chan(&c, CODEPLUG_MODE_DMR, 43200000);
    tune(&c);
    check(has("dmrs_stop") && !has("dmrs_start"), "DMR in software not stopped when no longer wanted");

    // to FM: the engine left, FM set up; back to DMR: entered again
    chan(&c, CODEPLUG_MODE_FM, 44600000);
    tune(&c);
    ORDER("DMR to FM", "gpio(2f,1)", "dmr_leave", "modem_fm_receive(0,51)");
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    tune(&c);
    check(has("dmr_enter") && has("trx_set_dmr") && !has("dmr_retune"), "FM to DMR: the engine not entered");
    // to none: left
    log_reset();
    radio_set_channel(NULL);
    passes(1);
    ORDER("DMR to none", "dmr_leave", "trx_idle");
    // a digital channel's squelch: nothing (the engine has the speaker)
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    tune(&c);
    air_noise = 0;
    air_signal = 0;
    passes(3);
    check(!radio_has_carrier() && !radio_audio_heard(), "DMR channel opened the FM squelch");
}

// An analog channel moved a little (Doppler, the VFO): only retuned, the squelch kept open (#104)
static void retune(void)
{
    codeplug_channel_t c, n;

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    air_noise = 0;
    tune(&c);
    passes(SQUELCH_READS);
    expect_squelch("before the move", true, true);

    copy(&n, &c);
    n.rx_freq += 1250;
    n.tx_freq += 1250;
    tune(&n);
    check(has("trx_tune(14653250)") && count_prefix("trx_set_frequency") == 0, "12.5 kHz move not a retune");
    check(!has("trx_af_out(0)") && !has("gpio(35,0)"), "a retune closed the squelch");
    expect_squelch("after a 12.5 kHz move", true, true);
    check(rs.channel.rx_freq == 14653250 && rs.channel.tx_freq == 14653250, "retune didn't keep the new frequencies");

    copy(&c, &n);
    n.rx_freq -= 5000; // 50 kHz: still a retune
    n.tx_freq -= 5000;
    tune(&n);
    check(has("trx_tune(14648250)") && count_prefix("trx_set_frequency") == 0, "50 kHz down not a retune");
    copy(&c, &n);
    n.rx_freq += 5000;
    tune(&n);
    check(has("trx_tune(14653250)") && count_prefix("trx_set_frequency") == 0, "50 kHz up not a retune");

    copy(&c, &n);
    n.rx_freq += 5001; // farther: the whole set up, the squelch closed
    tune(&n);
    check(has("trx_set_frequency(14658251,0)") && !has("trx_tune(14658251)"), "50.01 kHz move only retuned");
    expect_squelch("after a far move", false, false);

    passes(1);
    copy(&c, &n);
    n.rx_freq += 1250;
    n.sql = 9; // another setting: the whole set up
    tune(&n);
    check(count_prefix("trx_set_frequency") == 1, "a near move with another squelch only retuned");

    // a DMR channel moved a little: set up again (the engine retuned)
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    tune(&c);
    copy(&n, &c);
    n.rx_freq += 1250;
    tune(&n);
    check(has("dmr_retune") && has("trx_set_frequency(43001250,0)"), "a DMR channel moved only retuned");
}

// P25 trunk following: on an RX-only P25 channel only, applied by the task, dropped when the channel changed
static void p25_follow(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_P25, 45100000);
    c.flag4 = FLAG4_RX_ONLY;
    tune(&c);
    check(!radio_p25_follow_allowed(), "RX only alone made a P25 channel a control channel (now flag3, dff4f3e)");
    c.flag4 = 0;
    c.flag3 = CODEPLUG_FLAG3_P25_TRUNK; // the channel's P25 trunking (channel details)
    tune(&c);
    check(radio_p25_follow_allowed(), "P25 control channel: following not allowed");
    check(!radio_p25_follow_frequency(100), "following an invalid frequency accepted");
    log_reset();
    check(radio_p25_follow_frequency(45112500), "following refused");
    passes(1);
    ORDER("follow", "gpio(22,0)", "gpio(24,1)", "trx_tune(45112500)", "p25_retuned");
    check(radio_rx_frequency() == 45100000, "following changed the channel given (%u)", radio_rx_frequency());
    log_reset();
    check(radio_p25_follow_frequency(45112500), "following the same frequency refused");
    passes(1);
    check(!has("trx_tune(45112500)"), "following the frequency already tuned tuned again");

    // a channel change cancels a follow not yet applied
    codeplug_channel_t d;
    copy(&d, &c);
    d.rx_freq = 45200000;
    check(radio_p25_follow_frequency(45300000), "following refused");
    radio_set_channel(&d);
    check(!radio_p25_follow_frequency(45300000), "following accepted with a channel change waiting");
    log_reset();
    passes(1);
    check(!has("trx_tune(45300000)") && has("trx_set_frequency(45200000,0)"), "the follow survived a channel change");

    radio_set_scanning(true);
    check(!radio_p25_follow_allowed() && !radio_p25_follow_frequency(45300000), "following allowed while scanning");
    radio_set_scanning(false);
    passes(1);

    rs.is_transmitting = true;
    check(!radio_p25_follow_frequency(45300000), "following accepted while transmitting");
    rs.is_transmitting = false;

    d.flag3 = 0; // not a control channel
    tune(&d);
    check(!radio_p25_follow_allowed() && !radio_p25_follow_frequency(45300000), "following on a P25 channel that "
          "is not a control channel");
    chan(&c, CODEPLUG_MODE_FM, 45100000);
    c.flag3 = CODEPLUG_FLAG3_P25_TRUNK; // the bit means nothing outside P25
    tune(&c);
    check(!radio_p25_follow_allowed(), "following allowed on an FM channel");
    radio_set_channel(NULL);
    passes(1);
    check(!radio_p25_follow_allowed(), "following allowed without a channel");
}

// A digital channel's signal (#398, #404): measured from the channel's noise floor, not at a fixed -105 / -110 dBm
// (a radio's floor can sit at -107 dBm, where a noise peak read as a call): busy 8 dB over the floor (any colour code
// or timeslot), free again under 4 dB over; the speaker only when the engine says (a call it decodes for this channel)
static void digital_signal(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    air_signal = 60; // the floor: -107 dBm
    tune(&c);
    passes(FLOOR_SETTLE_PASSES);
    check(!radio_channel_busy(), "a quiet DMR channel busy");
    air_signal = 60 + BUSY_DB - 1; // -100 dBm: over the old fixed -105
    passes(4);
    check(!radio_channel_busy(), "7 dB over the floor busy");
    signal_posts = 0;
    log_reset();
    air_signal = 60 + BUSY_DB;
    passes(1);
    check(radio_channel_busy(), "8 dB over the floor not busy");
    check(has("ui_signal"), "a digital signal not told to the UI");
    check(!radio_audio_heard() && !radio_is_receiving() && pins[PIN_AUDIO_AMP] == 0,
          "a digital signal alone unmuted the speaker");
    // the peak of the last 4 readings (a timeslot's gap is the noise floor)
    air_signal = 60 + FREE_DB - 1;
    passes(3);
    check(radio_channel_busy(), "the last 4 readings' peak not kept (a timeslot's gap freed the channel)");
    passes(1);
    check(!radio_channel_busy(), "3 dB over the floor still busy");
    // free only under 4 dB over once busy
    air_signal = 60 + BUSY_DB;
    passes(1);
    air_signal = 60 + FREE_DB;
    passes(8);
    check(radio_channel_busy(), "4 dB over the floor after a signal freed the channel");
    air_signal = 60 + FREE_DB - 1;
    passes(4);
    check(!radio_channel_busy(), "3 dB over the floor after 4 dB still busy");

    // the engine's call: the amplifier on and off from it
    radio_dmr_audio(true);
    check(pins[PIN_AUDIO_AMP] == 1 && radio_audio_heard() && radio_is_receiving() && radio_channel_busy(),
          "the engine's audio didn't unmute");
    check(!radio_channel_quiet(), "the engine's audio: quiet");
    radio_dmr_audio(false);
    check(pins[PIN_AUDIO_AMP] == 0 && !radio_audio_heard(), "the engine's audio off kept the amplifier on");

    // the S meter: the peak averaged over 10 readings, moved by 2 or more
    air_signal = 100;
    air_noise = 33;
    passes(10);
    check(radio_signal() == 100, "S meter %u after 10 readings of 100", radio_signal());
    check(radio_signal_dbm() == 100 - 167, "UHF dBm %d", radio_signal_dbm());
    check(radio_signal_raw() == 100 && radio_noise() == 33, "raw %u noise %u", radio_signal_raw(), radio_noise());
    air_signal = 101;
    passes(10);
    check(radio_signal() == 100, "S meter moved by 1 (%u)", radio_signal());
    air_signal = 102;
    passes(10);
    check(radio_signal() == 102, "S meter didn't move by 2 (%u)", radio_signal());

    // VHF: dBm = reading - 177; the busy check from the floor as in UHF
    chan(&c, CODEPLUG_MODE_DMR, 14652000);
    air_signal = 0;
    eco_off = true; // no reading in the tuning pass: what the channel change itself left
    tune(&c);
    eco_off = false;
    check(radio_signal() == 0, "S meter not cleared by a channel change (%u)", radio_signal());
    air_signal = 50;
    passes(FLOOR_SETTLE_PASSES);
    air_signal = 50 + BUSY_DB - 1;
    passes(4);
    check(!radio_channel_busy(), "VHF 7 dB over the floor busy");
    air_signal = 50 + BUSY_DB;
    passes(1);
    check(radio_channel_busy(), "VHF 8 dB over the floor not busy");
    check(radio_signal_dbm() == (int)radio_signal() - 177, "VHF dBm conversion");

    // on an FM channel the digital signal doesn't count
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    air_noise = 255;
    tune(&c);
    check(!radio_channel_busy(), "FM channel busy from a digital reading");
}

// The noise floor under the digital busy check (radio_rx.c noise_floor(), #404): nothing taken for 500 ms after a tune,
// then the first reading; down at once to a lower one; up 1 dB a second to readings between the floor and 8 dB over it,
// never under a signal; taken again on another frequency only: after a pause in the readings (the power saving) the
// floor kept, the readings of the next 500 ms not taken
static void noise_floor(void)
{
    codeplug_channel_t a, b;

    boot();
    chan(&a, CODEPLUG_MODE_DMR, 43000000);
    air_signal = 150;
    tune(&a);
    passes(FLOOR_SETTLE_PASSES - 2);
    check(!radio_channel_busy(), "a signal in the settle after a tune busy (nothing to measure it from)");
    air_signal = 60;
    passes(FLOOR_SETTLE_PASSES);
    air_signal = 60 + BUSY_DB - 1;
    passes(4);
    check(!radio_channel_busy(), "the floor from the readings after the settle: 7 dB over it busy");

    // down at once
    air_signal = 50;
    passes(4);
    air_signal = 50 + BUSY_DB;
    passes(1);
    check(radio_channel_busy(), "the floor not down at once: 8 dB over a lower reading not busy");
    air_signal = 50;
    passes(4);
    check(!radio_channel_busy(), "back to the floor: still busy");

    // up 1 dB a second, to a reading under 8 dB over it
    air_signal = 55;
    passes(100); // 2.5 s: 2 dB
    air_signal = 52 + BUSY_DB - 1;
    passes(1);
    check(!radio_channel_busy(), "up 2 dB in 2.5 s: 7 dB over it busy");
    air_signal = 52 + BUSY_DB;
    passes(1);
    check(radio_channel_busy(), "up 2 dB in 2.5 s: 8 dB over it not busy (risen faster)");
    air_signal = 52;
    passes(4);

    // never under a signal: a 60 s call busy to its end (1 dB a second would take the floor to it), then free
    air_signal = 100;
    passes(2400);
    check(radio_channel_busy(), "the floor up under a call: a 60 s call not busy at its end");
    air_signal = 52 + FREE_DB - 1;
    passes(4);
    check(!radio_channel_busy(), "the call over: 3 dB over the floor still busy");

    // a pause (the power saving): the floor kept, the readings of the next 500 ms not taken
    air_signal = 52; // the floor 52 again (a reading 3 dB over it lifted it a step: its last rise a second old)
    passes(4);
    eco_off = true;
    passes(10);
    eco_off = false;
    air_signal = 42;
    passes(10);
    air_signal = 42 + BUSY_DB;
    passes(1);
    check(!radio_channel_busy(), "after a pause: a low reading in the settle taken as the floor");
    air_signal = 52 + BUSY_DB;
    passes(1);
    check(radio_channel_busy(), "after a pause: the floor not kept, a signal not seen at once");

    // another frequency: taken again, higher
    chan(&b, CODEPLUG_MODE_DMR, 43100000);
    air_signal = 80;
    tune(&b);
    passes(FLOOR_SETTLE_PASSES + 4);
    air_signal = 80 + BUSY_DB - 1;
    passes(4);
    check(!radio_channel_busy(), "another frequency: its floor not taken again (7 dB over it busy)");
    air_signal = 80 + BUSY_DB;
    passes(1);
    check(radio_channel_busy(), "another frequency: 8 dB over its floor not busy");
}

// Known fault: tuned onto a channel with a call already on it, the first reading after the settle is the call and
// becomes the floor, which does not rise under a signal: the channel reads free for the whole call
static void digital_tuned_on_call(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    air_signal = 100; // a call at -67 dBm; the channel's noise is at 60
    tune(&c);
    passes(FLOOR_SETTLE_PASSES + 4);
    check(radio_channel_busy(), "a call on the channel tuned to: busy after the settle");
    passes(1200);
    check(radio_channel_busy(), "a call on the channel tuned to: busy 30 s on");
    // the call over: the floor falls to the noise, the next call busy
    air_signal = 60;
    passes(8);
    check(!radio_channel_busy(), "the call over: still busy");
    air_signal = 100;
    passes(1);
    check(radio_channel_busy(), "the next call not busy");
}

// 25 days (over 2^31 ticks) on one FM channel, no retune and no power saving cycle (eco_tick() is a fake): the
// squelch still opens
static void squelch_uptime(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    air_noise = 255;
    tune(&c);
    passes(4); // past the settling after the tune
    expect_squelch("closed on the quiet channel", false, false);
    now += 2160000000u;
    air_noise = 0;
    passes(SQUELCH_READS);
    expect_squelch("a carrier after 25 days on the channel", true, true);
}

// A strong DMR signal on one channel, then a change to a silent one: the passes after it
// radio_retune() (a new frequency correction, freq_cal.h): the channel tuned again where it is, an FM one moved
// (trx_tune(), the squelch kept open), a digital one set up again; no channel: nothing
static void radio_retune_same(void)
{
    codeplug_channel_t c;

    boot();
    log_reset();
    radio_retune();
    passes(1);
    check(count_prefix("trx_tune") == 0 && count_prefix("trx_set_frequency") == 0, "no channel: tuned");

    chan(&c, CODEPLUG_MODE_FM, 14652000);
    air_noise = 0;
    tune(&c);
    passes(SQUELCH_READS);
    expect_squelch("FM before the retune", true, true);
    log_reset();
    radio_retune();
    passes(1);
    check(has("trx_tune(14652000)") && count_prefix("trx_set_frequency") == 0,
          "FM: radio_retune() not a trx_tune() to the same frequency");
    check(!has("gpio(35,0)"), "FM: the retune closed the squelch");
    expect_squelch("FM after the retune", true, true);

    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    air_noise = 255;
    tune(&c);
    passes(2);
    log_reset();
    radio_retune();
    passes(1);
    check(count_prefix("trx_set_frequency(43000000") == 1, "DMR: radio_retune() did not set the channel up again");
}

static void retune_from_signal(void)
{
    codeplug_channel_t a, b;

    boot();
    chan(&a, CODEPLUG_MODE_DMR, 43000000);
    air_signal = 60; // the channel's noise
    tune(&a);
    passes(FLOOR_SETTLE_PASSES);
    air_signal = 150; // -17 dBm
    passes(10);
    check(radio_channel_busy(), "a strong DMR signal not busy");
    chan(&b, CODEPLUG_MODE_DMR, 43100000);
    air_signal = 0;
    tune(&b);
}

// A channel change starts the digital readings over, as it does the S meter and the scan peak (tune_channel()):
// dmr_signal()'s 4-reading peak window cleared on another frequency or mode (#447), the noise floor started over (#404)
static void digital_retune(void)
{
    retune_from_signal();
    check(!radio_channel_busy(), "a silent channel busy just after the change, from the last channel's signal");
    check(radio_signal() == 0, "a silent channel's S meter %u just after the change, from the last channel's signal",
          radio_signal());
    for (int pass = 2; pass <= 5; pass++) { // the last channel's readings still in the peak window
        passes(1);
        check(!radio_channel_busy(), "a silent channel busy %d passes after the change, from the last channel's signal",
              pass);
    }
}

// The S meter too: the first reading after the change fills its average (add_sample()), from the new channel's peak
// only (#447)
static void digital_retune_s_meter(void)
{
    retune_from_signal();
    for (int pass = 2; pass <= 12; pass++) {
        passes(1);
        check(radio_signal() == 0, "a silent channel's S meter after the change, from the last channel's signal: %u "
              "%d passes after", radio_signal(), pass);
    }
}

// The carrier beeps: the start beep on opening, the end beep 150 ms after closing, none for a short gap
static void beeps(void)
{
    codeplug_channel_t c;

    boot();
    settings.beep_options = 0x04;
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    air_noise = 255;
    tune(&c);
    log_reset();
    air_noise = 0;
    passes(SQUELCH_READS);
    check(count("beep_rx_begin") == 1, "no start beep on opening");
    air_noise = 255;
    passes(1);
    log_reset();
    pass_after(149);
    check(!has("beep_rx_end"), "end beep before 150 ms");
    pass_after(1);
    check(count("beep_rx_end") == 1, "no end beep at 150 ms");
    passes(10);
    check(count("beep_rx_end") == 1, "end beep repeated");

    // a gap shorter than 150 ms: neither
    air_noise = 0;
    passes(SQUELCH_READS);
    air_noise = 255;
    passes(1);
    log_reset();
    air_noise = 0;
    pass_after(50);
    pass_after(50);
    passes(10);
    check(!has("beep_rx_begin") && !has("beep_rx_end"), "a short gap beeped");

    // a transmission starting cancels the end beep
    air_noise = 255;
    passes(1);
    rx_beep_cancel();
    log_reset();
    passes(10);
    check(!has("beep_rx_end"), "end beep after cancel");

    // the tone lost: the end beep too
    c.rx_tone = 1000;
    air_noise = 0;
    air_tone = 1000;
    tune(&c);
    passes(SQUELCH_READS);
    log_reset();
    air_tone = CODEPLUG_CSS_NONE;
    passes(14);
    check(count("beep_rx_end") == 1, "no end beep on the tone lost");

    // none while scanning, silent, or with the option off
    air_tone = 1000;
    for (int i = 0; i < 3; i++) {
        air_noise = 255;
        passes(10);
        radio_set_scanning(i == 0);
        settings.audio_prompt_mode = (i == 1) ? SOUND_PROMPT_SILENT : SOUND_PROMPT_BEEP;
        settings.beep_options = (i == 2) ? 0 : 0x04;
        log_reset();
        air_noise = 0;
        passes(SQUELCH_READS);
        check(radio_has_carrier(), "case %d: the squelch not opened", i);
        air_noise = 255;
        passes(10);
        check(!has("beep_rx_begin") && !has("beep_rx_end"), "case %d: beeps while not allowed", i);
    }
    check(!radio_is_scanning(), "scanning left on");
}

// Quiet: not busy for 3 s, the UI told once when it begins
static void quiet(void)
{
    codeplug_channel_t c;
    TickType_t last_busy = 0;

    boot();
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    air_signal = 60;
    tune(&c);
    passes(FLOOR_SETTLE_PASSES);
    check(radio_channel_quiet(), "a quiet channel at start not quiet");
    air_signal = 100;
    passes(1);
    check(!radio_channel_quiet(), "busy but quiet");
    air_signal = 60;
    for (int i = 0; i < 200 && !radio_channel_quiet(); i++) {
        if (radio_channel_busy()) {
            last_busy = now;
        }
        log_reset();
        passes(1);
    }
    check(radio_channel_quiet(), "never quiet");
    check(now - last_busy == RADIO_QUIET_MS, "quiet %u ms after the last busy check, expected %d",
          (unsigned)(now - last_busy), RADIO_QUIET_MS);
    check(count("ui_signal") == 1, "quiet beginning posted %d signal events", count("ui_signal"));

    // FM: the speaker open is busy
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    air_noise = 0;
    tune(&c);
    passes(SQUELCH_READS);
    check(radio_channel_busy() && !radio_channel_quiet(), "FM speaker open not busy");
}

// The audio switch and amplifier shared by the receiver, the beeps and the FM broadcast receiver
static void audio_path(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    tune(&c);
    check(pins[PIN_AUDIO_SW] == 1, "FM: the audio switch not to the FD6818");
    radio_beep_path(true);
    check(pins[PIN_AUDIO_SW] == 0, "a beep's path didn't switch to the baseband");
    radio_beep_amp(true);
    check(pins[PIN_AUDIO_AMP] == 1, "a beep's amplifier off");
    radio_beep_amp(false);
    radio_beep_path(false);
    check(pins[PIN_AUDIO_AMP] == 0 && pins[PIN_AUDIO_SW] == 1, "after a beep: amplifier %d switch %d",
          pins[PIN_AUDIO_AMP], pins[PIN_AUDIO_SW]);
    // the amplifier kept on while another still needs it
    air_noise = 0;
    passes(2);
    radio_beep_amp(true);
    radio_beep_amp(false);
    check(pins[PIN_AUDIO_AMP] == 1, "a beep's end muted the received audio");
    air_noise = 255;
    passes(1);

    // the FM broadcast receiver on an FM channel: the amplifier only
    log_reset();
    radio_broadcast_amp(true);
    check(pins[PIN_AUDIO_AMP] == 1 && !has("trx_dmr_af(0)") && count_prefix("delay") == 0,
          "broadcast on an FM channel: switched the path");
    radio_broadcast_amp(false);
    check(pins[PIN_AUDIO_AMP] == 0, "broadcast off: amplifier on");

    // on a digital channel: the raw audio muted, the switch high, then the amplifier; off the other way round
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    tune(&c);
    check(pins[PIN_AUDIO_SW] == 0, "DMR: the audio switch not to the baseband");
    log_reset();
    radio_broadcast_amp(true);
    ORDER("broadcast on, DMR", "trx_dmr_af(0)", "gpio(2f,1)", "delay(10)", "gpio(35,1)");
    log_reset();
    radio_broadcast_amp(true);
    check(!has("trx_dmr_af(0)"), "broadcast on twice switched the path again");

    // a transmission meanwhile set the FD6818's audio out again: muted after it
    radio_transmit(true);
    passes(1);
    check(radio_is_transmitting(), "DMR channel didn't transmit");
    radio_transmit(false);
    log_reset();
    passes(1);
    passes(1);
    check(!radio_is_transmitting() && has("trx_dmr_af(0)"), "after transmitting the raw audio not muted again");

    log_reset();
    radio_broadcast_amp(false);
    ORDER("broadcast off, DMR", "gpio(35,0)", "delay(20)", "gpio(2f,0)", "trx_dmr_af(1)");
}

// Scanning a digital channel: a reading every 5 ms from 10 ms after the retune, the full pass every 25 ms
static void scan(void)
{
    codeplug_channel_t c;
    uint16_t n = 99;

    boot();
    radio_set_scanning(true);
    check(radio_is_scanning(), "scanning not recorded");
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    air_signal = 40;
    vox_passes = 0;
    radio_set_channel(&c);
    passes(1);
    check(strcmp(radio_state_name(), "scan") == 0, "state %s while scanning, expected scan", radio_state_name());
    check(scan_sampling(), "not sampling while scanning DMR");
    check(radio_scan_peak(&n) == 0 && n == 0, "a reading at the retune (%u)", n);
    // one run: a reading at each 5 ms wake from 10 ms on, the state machine's pass every 25 ms
    vox_passes = 0;
    passes(49);
    check(radio_scan_peak(&n) == 40 && n == 48, "peak %u after %u readings, expected 40 after 48",
          radio_scan_peak(NULL), n);
    check(vox_passes == 10, "%d full passes in 49 wakes of 5 ms, expected 10", vox_passes);

    // a retune clears the peak; nothing read for 10 ms after it; then the strongest reading kept
    c.rx_freq = 43100000;
    radio_set_channel(&c);
    passes(1);
    check(radio_scan_peak(&n) == 0 && n == 0, "the peak kept over a retune");
    TickType_t before = now;
    passes(1);
    check(now - before == 5, "scanning DMR woke after %u ms, expected 5", (unsigned)(now - before));
    radio_scan_peak(&n);
    check(n == 0, "a reading 5 ms after the retune");
    passes(1);
    check(radio_scan_peak(&n) == 40 && n == 1, "no reading 10 ms after the retune (%u)", n);
    air_signal = 90;
    passes(1);
    air_signal = 60;
    passes(3);
    check(radio_scan_peak(&n) == 90 && n == 5, "peak %u after %u readings, expected 90 after 5",
          radio_scan_peak(NULL), n);

    // no sampling while the power saving has the receiver off, on FM, or without scanning
    eco_off = true;
    check(!scan_sampling(), "sampling with the receiver off");
    eco_off = false;
    radio_set_scanning(false);
    check(!scan_sampling(), "sampling without scanning");
    radio_set_scanning(true);
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    tune(&c);
    check(!scan_sampling(), "sampling an FM channel");
    before = now;
    passes(1);
    check(now - before == SAMPLE_MS, "FM scanning wakes after %u ms, expected %d", (unsigned)(now - before), SAMPLE_MS);

    // a beacon refused while scanning
    aprs_request = 7;
    log_reset();
    passes(1);
    check(has("aprs_finished(7,%d)", RADIO_REFUSED) && !has("aprs_tune"), "a beacon while scanning not refused");
    radio_set_scanning(false);
}

// The receiver's reading skipped while the power saving has it off or a beacon is on its own frequency
static void read_skips(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    air_noise = 0;
    tune(&c);
    eco_off = true;
    int reads = signal_reads;
    passes(5);
    check(signal_reads == reads && !radio_has_carrier(), "the squelch read with the receiver off");
    eco_off = false;
    away = true;
    passes(5);
    check(signal_reads == reads && !radio_has_carrier(), "the squelch read on the beacon's frequency");
    away = false;
    passes(1);
    check(signal_reads == reads + 1, "the squelch not read again");
    passes(1);
    check(radio_has_carrier(), "the squelch not opened once read again");
}

// The PTT through the real transmit check: an RX-only channel keeps receiving; a channel asked for while
// transmitting is tuned after the transmission
static void ptt(void)
{
    codeplug_channel_t c, d;

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    c.flag4 = FLAG4_RX_ONLY;
    air_noise = 255;
    tune(&c);
    check(radio_tx_check() == RADIO_TX_RX_ONLY, "radio_tx_check() %d on an RX-only channel", radio_tx_check());
    log_reset();
    radio_transmit(true);
    passes(1);
    check(!has("voice_start") && !radio_is_transmitting(), "an RX-only channel transmitted");
    check(strcmp(radio_state_name(), "rx") == 0, "state %s after a refused PTT", radio_state_name());
    air_noise = 0;
    passes(SQUELCH_READS);
    expect_squelch("RX-only channel with the PTT held", true, true);
    radio_transmit(false);
    air_noise = 255;
    passes(1);

    static const struct {
        uint8_t mode;
        uint32_t tx;
        uint8_t limit;
        radio_tx_check_t why;
    } refused[] = {{CODEPLUG_MODE_AM, 14652000, 0, RADIO_TX_RX_MODE},
                   {CODEPLUG_MODE_FM, 15500000, 1, RADIO_TX_OUT_OF_BAND},
                   {CODEPLUG_MODE_FM, 12000000, 0, RADIO_TX_OUT_OF_BAND}};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        chan(&c, refused[i].mode, 14652000);
        c.tx_freq = refused[i].tx;
        settings.tx_freq_limited = refused[i].limit;
        tune(&c);
        check(radio_tx_check() == refused[i].why, "case %u: radio_tx_check() %d, expected %d", (unsigned)i,
              radio_tx_check(), refused[i].why);
        radio_transmit(true);
        passes(1);
        check(!has("voice_start"), "case %u: transmitted", (unsigned)i);
        radio_transmit(false);
        passes(1);
    }
    settings.tx_freq_limited = 0;

    chan(&c, CODEPLUG_MODE_FM, 14652000);
    air_noise = 0;
    tune(&c);
    passes(SQUELCH_READS);
    expect_squelch("before the PTT", true, true);
    log_reset();
    radio_transmit_plain();
    check(rs.tx_without_tones, "radio_transmit_plain() with tones");
    passes(1);
    ORDER("PTT", "p25_ev_log(29,0)", "voice_start", "tx_signal_update");
    check(radio_is_transmitting() && strcmp(radio_state_name(), "tx_voice") == 0, "not transmitting (%s)",
          radio_state_name());
    int reads = signal_reads;
    passes(3);
    check(signal_reads == reads, "the FM squelch read while transmitting");
    radio_transmit(true);
    check(!rs.tx_without_tones, "radio_transmit(true) kept no tones");

    // a channel asked for now waits for the end of the transmission
    chan(&d, CODEPLUG_MODE_FM, 44600000);
    log_reset();
    radio_set_channel(&d);
    passes(1);
    check(!has("trx_set_frequency(44600000,0)"), "a channel tuned while transmitting");
    backend_sending = true;
    radio_transmit(false);
    passes(1);
    check(has("voice_stop") && strcmp(radio_state_name(), "tx_ending") == 0, "PTT release: %s",
          radio_state_name());
    passes(2);
    check(!has("voice_finished") && !has("trx_set_frequency(44600000,0)"), "ended while the backend still sends");
    backend_sending = false;
    passes(1);
    ORDER("after the transmission", "voice_stop", "voice_finished", "trx_set_frequency(44600000,0)");
    check(strcmp(radio_state_name(), "rx") == 0 && !radio_is_transmitting(), "state %s after", radio_state_name());
}

// The beacon: listening for a free channel, sent, its result; busy, refused, abandoned
static void beacon(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    air_noise = 255;
    tune(&c);
    log_reset();
    aprs_request = 5;
    passes(1);
    ORDER("beacon", "aprs_tune", "beacon_start", "aprs_frame", "beacon_finished", "aprs_finished(5,1)",
          "aprs_restore");
    check(radio_result(5) == RADIO_SENT, "radio_result() %d after the beacon", radio_result(5));
    check(radio_result(0) == RADIO_REFUSED, "radio_result(0) not refused");

    // a carrier on the channel: busy after listening 2 s
    air_noise = 0;
    passes(2);
    log_reset();
    aprs_request = 6;
    passes(1);
    check(strcmp(radio_state_name(), "listen") == 0, "state %s while the channel is busy", radio_state_name());
    passes(78);
    check(!has("aprs_finished(6,%d)", RADIO_BUSY), "busy before 2 s");
    passes(2);
    check(has("aprs_finished(6,%d)", RADIO_BUSY) && !has("aprs_frame"), "a busy channel: no busy result");

    // on its own frequency, that frequency's busy check
    air_noise = 255;
    passes(1);
    away = true;
    away_busy = true;
    log_reset();
    aprs_request = 8;
    passes(3);
    check(!has("aprs_frame"), "sent on a busy frequency of its own");
    away_busy = false;
    passes(1);
    check(has("aprs_frame"), "not sent once its own frequency is free");
    away = false;

    // the PTT while listening: given up, the PTT wins
    air_noise = 0;
    passes(2);
    aprs_request = 9;
    passes(1);
    log_reset();
    radio_transmit(true);
    passes(1);
    ORDER("PTT over the beacon", "aprs_finished(9,4)", "aprs_restore", "voice_start");
    radio_transmit(false);
    passes(2);

    // a channel change while listening: given up, then the channel
    aprs_request = 10;
    passes(1);
    codeplug_channel_t d;
    chan(&d, CODEPLUG_MODE_FM, 14700000);
    log_reset();
    radio_set_channel(&d);
    passes(1);
    ORDER("channel over the beacon", "aprs_finished(10,4)", "aprs_restore", "trx_set_frequency(14700000,0)");

    // DMR channel: busy while the engine follows a call or plays one
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    tune(&c);
    engine_busy = true;
    log_reset();
    aprs_request = 11;
    passes(2);
    check(!has("aprs_frame"), "sent over a DMR call");
    engine_busy = false;
    radio_dmr_audio(true);
    passes(2);
    check(!has("aprs_frame"), "sent over DMR audio");
    radio_dmr_audio(false);
    passes(1);
    check(has("aprs_frame"), "not sent on a free DMR channel");

    // RX-only: refused
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    c.flag4 = FLAG4_RX_ONLY;
    tune(&c);
    log_reset();
    aprs_request = 12;
    passes(1);
    check(has("aprs_finished(12,%d)", RADIO_REFUSED) && !has("aprs_tune"), "a beacon on an RX-only channel");
    check(radio_result(12) == RADIO_REFUSED, "radio_result() not refused");
}

// The power saving's off phase when a beacon on the channel falls due: the receiver comes back on for it, and the
// beacon listens there before it keys, not over a station the squelch hasn't read yet (audit C-20, U4-4; the listen
// before transmitting: docs/manual.en.md, APRS, "a call being received holds the beacon")
static void beacon_eco(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    air_noise = 255;
    tune(&c);
    passes(2);
    eco_off = true; // the receiver off: the squelch not read
    air_noise = 0;  // a station on the channel meanwhile
    passes(2);
    check(!radio_has_carrier(), "the squelch read with the receiver off");
    log_reset();
    eco_wakes = true;
    aprs_request = 5;
    passes(1);
    check(!has("aprs_frame"), "keyed in the pass the receiver came back on");
    passes(2);
    check(!has("aprs_frame") && (strcmp(radio_state_name(), "listen") == 0),
          "keyed over the carrier the squelch then read");
    air_noise = 255;
    passes(3);
    check(has("aprs_frame") && (aprs_last == RADIO_SENT), "not sent once the channel is free");
    eco_wakes = false;
}

// A report queued behind a beacon (APRS "Both" on a DMR channel with a beacon frequency: the beacon listens there
// first) is refused when the channel changes meanwhile, not sent on the new channel's talk group (audit C-20, U4-12)
static void queued_channel(void)
{
    codeplug_channel_t c, d;

    boot();
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    tune(&c);
    log_reset();
    away = true; // the beacon on its own frequency, busy there
    away_busy = true;
    aprs_request = 5;
    data_request = 0x8001;
    passes(1);
    check(strcmp(radio_state_name(), "listen") == 0, "state %s while the beacon listens", radio_state_name());
    chan(&d, CODEPLUG_MODE_DMR, 43100000);
    radio_set_channel(&d);
    passes(1);
    away = false;
    away_busy = false;
    passes(2);
    check(has("aprs_finished(5,%d)", RADIO_ABANDONED), "the beacon not given up for the channel");
    check(!has("data_start") && has("data_finished(32769,%d)", RADIO_REFUSED),
          "a report asked on the last channel sent on the new one");
}

// A DMR data burst: listened, sent, its end or fault, its time limit
static void data(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    tune(&c);
    log_reset();
    data_request = 0x8001;
    passes(1);
    ORDER("burst", "data_tx_start", "data_start");
    check(strcmp(radio_state_name(), "data_send") == 0, "state %s, expected data_send", radio_state_name());
    passes(2);
    check(has("tx_signal_update") && !has("data_tx_finished"), "a burst ended without its end");
    burst_ended = true;
    passes(1);
    ORDER("burst end", "data_tx_finished", "data_finished(32769,1)");
    check(radio_result(0x8001) == RADIO_SENT, "radio_result() %d after the burst", radio_result(0x8001));
    burst_ended = false;

    log_reset();
    data_request = 0x8002;
    passes(1);
    burst_failed = true;
    passes(1);
    ORDER("burst fault", "data_cancel", "data_tx_finished", "data_finished(32770,5)");
    burst_failed = false;

    // no end in 5 s: a fault
    log_reset();
    data_request = 0x8003;
    passes(1);
    passes(199);
    check(!has("data_cancel"), "burst cut before 5 s");
    passes(1);
    check(has("data_cancel") && has("data_finished(32771,5)"), "a burst without its end not cut after 5 s");

    // not on an FM channel
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    tune(&c);
    log_reset();
    data_request = 0x8004;
    passes(1);
    check(has("data_finished(32772,2)") && !has("data_start"), "a burst on an FM channel");
}

/* #480: the FM squelch levels, measured on the FD6818 (#473): no signal 60 - 70, about 1 a dB lower as a signal rises,
   a strong signal with its modulation 28 - 32 */

// Each setting (5 % a step from 1) at the task: 2 readings one under its level open, 2 at it do not; up to 60 % (13)
// 3 a step as before (10 %: 64, a very weak signal), 65 - 100 % (14 - 21) all 32, so a strong signal's speech holds
static void squelch_curve(void)
{
    codeplug_channel_t c;
    static const struct {
        int sql, level;
    } curve[] = {{2, 67}, {3, 64}, {5, 58}, {10, 43}, {11, 40}, {13, 34}, {14, 32}, {15, 32}, {20, 32}, {21, 32}};

    boot();
    for (size_t i = 0; i < sizeof(curve) / sizeof(curve[0]); i++) {
        chan(&c, CODEPLUG_MODE_FM, 14652000 + (uint32_t)i * 10000);
        c.sql = (uint8_t)curve[i].sql;
        air_noise = 255;
        tune(&c);
        passes(1);
        air_noise = (uint8_t)curve[i].level;
        passes(SQUELCH_READS + 1);
        check(!radio_has_carrier(), "squelch %d: open at noise %d, expected it to open under %d", curve[i].sql,
              curve[i].level, curve[i].level);
        air_noise = (uint8_t)(curve[i].level - 1);
        passes(SQUELCH_READS);
        check(radio_has_carrier(), "squelch %d: closed at noise %d, expected it open under %d", curve[i].sql,
              curve[i].level - 1, curve[i].level);
    }

    // 100 %: a strong signal's speech, its peaks to 35, held; 36 twice (over the level + 3) closes it
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    c.sql = 21;
    air_noise = 16; // a strong carrier
    tune(&c);
    passes(SQUELCH_READS + 1);
    expect_squelch("100 %, a strong carrier", true, true);
    static const uint8_t speech[] = {28, 32, 35, 30, 35, 35, 29, 32};
    bool held = true;
    for (size_t i = 0; i < sizeof(speech); i++) {
        air_noise = speech[i];
        passes(1);
        held = held && radio_has_carrier();
    }
    check(held, "100 %: a strong signal's speech (28 - 35) broke up");
    air_noise = 36;
    passes(SQUELCH_READS);
    expect_squelch("100 %, noise 36 twice", false, false);

}

// #480's two readings in a row hold from the first settled reading after a channel change too (each scan step)
static void squelch_settle_reads(void)
{
    codeplug_channel_t a, b;

    boot();
    chan(&a, CODEPLUG_MODE_FM, 14652000);
    air_noise = 255;
    tune(&a);
    passes(2);
    chan(&b, CODEPLUG_MODE_FM, 14700000);
    air_noise = 0; // the FD6818's noise reading low a moment after it is set up (TUNE_SETTLE_MS)
    tune(&b);
    expect_squelch("in the settle after a change", false, false);
    passes(1);
    expect_squelch("one settled reading under the level after a change", false, false);
    passes(1);
    expect_squelch("two settled readings under the level after a change", true, true);
}

// #510 NXDN96: its receiver started at 4800 symbols/s and the FD6818 on the 25 kHz IF bandwidth (wide), NXDN48 narrow
// whatever its bandwidth flag; a rate change on the same frequency sets the receiver up again at the new rate
static void nxdn96_rx(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_NXDN, 43000000);
    c.flag4 = FLAG4_WIDE; // the bandwidth row does not choose NXDN's rate
    tune(&c);
    check(has("nxdn_start") && !has("nxdn96_start"), "NXDN48: its receiver not started at 2400 symbols/s");
    check(has("trx_set_frequency(43000000,0)") && has("trx_receive(0)") && !has("trx_receive(1)"),
          "NXDN48 not on the 12.5 kHz (DMR) bandwidth");

    c.flag3 = CODEPLUG_FLAG3_NXDN96;
    tune(&c);
    ORDER("NXDN48 to NXDN96", "nxdn_stop", "trx_set_dmr", "trx_set_frequency(43000000,1)", "nxdn96_start");
    check(has("trx_receive(1)") && !has("trx_receive(0)"), "NXDN96 not on the 25 kHz bandwidth");
    check(count_prefix("nxdn") == 2, "NXDN48 to NXDN96: %d NXDN starts and stops, expected 2", count_prefix("nxdn"));

    c.flag3 = 0;
    c.flag4 = 0;
    tune(&c);
    ORDER("NXDN96 to NXDN48", "nxdn_stop", "trx_set_frequency(43000000,0)", "nxdn_start");

    // flag3's NXDN96 bit on another digital mode: nothing of NXDN96's
    chan(&c, CODEPLUG_MODE_DMR, 43100000);
    c.flag3 = CODEPLUG_FLAG3_NXDN96;
    tune(&c);
    check(has("trx_set_frequency(43100000,0)") && !has("nxdn96_start"), "DMR with flag3 0x02 taken as NXDN96");
}

// #517: while scanning one settled reading under the level opens the squelch (a 30 ms scan step has time for one
// reading after the settle, #515); closing still takes two, and off the scan opening takes two again
static void squelch_scan_one_read(void)
{
    codeplug_channel_t a, b;
    const uint8_t level = 43; // squelch 10 (squelch_curve)

    boot();
    chan(&a, CODEPLUG_MODE_FM, 14652000);
    a.sql = 10;
    air_noise = 255;
    tune(&a);
    passes(2);
    radio_set_scanning(true);
    chan(&b, CODEPLUG_MODE_FM, 14700000);
    b.sql = 10;
    tune(&b);
    passes(2);
    check(!radio_has_carrier(), "scanning: open on the noise");
    air_noise = (uint8_t)(level - 1);
    passes(1);
    check(radio_has_carrier(), "scanning: one settled reading under the level, closed");
    air_noise = (uint8_t)(level + 3 + 1); // over the hysteresis, not the fast close
    passes(1);
    check(radio_has_carrier(), "scanning: closed after one reading over the level");
    passes(1);
    check(!radio_has_carrier(), "scanning: open after two readings over the level");

    radio_set_scanning(false);
    air_noise = 255;
    passes(2);
    air_noise = (uint8_t)(level - 1);
    passes(1);
    check(!radio_has_carrier(), "off the scan: open after one reading under the level");
    passes(1);
    check(radio_has_carrier(), "off the scan: closed after two readings under the level");
}

/* #475: the APRS receiver's carrier gate. The audio switch high (the FM audio straight from the FD6818) until a signal
   is under aprs_gate_level, then low while a packet's flags are looked for: a packet keeps it low, a voice or a quiet
   carrier puts it back high. The switch moves only with the speaker's amplifier off. #507: a signal is two settled
   readings under the level in a row, as the squelch (GATE_READS) */
extern volatile uint8_t aprs_gate_level;
extern volatile uint16_t aprs_gate_check_ms;
#define GATE_TRANSIENT_PASSES (128 / SAMPLE_MS + 1) // loud halves in the first 128 ms after the switch not counted
#define GATE_HANG_MS          250                   // a packet's signal gone this long: the end, not a fade
#define GATE_READS            2                     // radio_rx.c SQUELCH_OPEN_READS: readings under the level in a row

static void expect_gate(const char *label, bool low, bool amp)
{
    check(pins[PIN_AUDIO_SW] == !low, "%s: the audio switch %s, expected %s", label,
          pins[PIN_AUDIO_SW] ? "high" : "low", low ? "low (to the APRS receiver)" : "high (the FM audio straight)");
    check(pins[PIN_AUDIO_AMP] == amp, "%s: speaker amplifier pin %d, expected %d", label, pins[PIN_AUDIO_AMP], amp);
}

// An FM channel with the APRS receiver asked for (the cable's "aprs rx on"): squelch 5 opens under 58, the gate's
// level 61 (squelch level 4), so a noise of 59 - 60 is a signal for the gate under a closed squelch (#393)
static void aprs_channel(int sql)
{
    codeplug_channel_t c;

    boot();
    check(aprs_gate_level == 61, "the APRS gate's level %u, expected 61", aprs_gate_level);
    check(aprs_gate_check_ms == 1000, "the APRS gate's look for a packet %u ms, expected 1000", aprs_gate_check_ms);
    chan(&c, CODEPLUG_MODE_FM, 14439000);
    c.sql = (uint8_t)sql;
    air_noise = 255;
    tune(&c);
    radio_aprs_receive(RADIO_APRS_RX_CABLE, true);
    log_reset();
    passes(2);
    check(has("aprs_radio_start") && rs.aprs_running, "the APRS receiver asked for: not started");
    expect_gate("APRS receiver on, nothing heard", false, sql <= 1);
}

// A packet under a closed squelch: the switch low and the FD6818's audio out on for it from the signal's second reading,
// low through the preamble's flag runs and a fade under 250 ms, high again 250 ms after the signal is gone
static void aprs_gate_packet(void)
{
    codeplug_channel_t c;

    aprs_channel(5);
    air_noise = (uint8_t)aprs_gate_level;
    passes(3);
    expect_gate("noise at the gate's level", false, false);
    log_reset();
    air_noise = 60;
    passes(1);
    expect_gate("one reading under the gate's level: not a signal yet", false, false);
    check(!has("trx_af_out(1)"), "one reading under the gate's level: the FD6818's audio out on");
    passes(1);
    expect_gate("a signal under the gate's level", true, false);
    check(has("trx_af_out(1)"), "a signal looked at for a packet: the FD6818's audio out still muted");
    expect_squelch("the gate looking under a closed squelch", false, false);

    // 5 flag runs (a voice now and then has 3): no packet, the switch high after the look
    flag_runs += 5;
    passes((int)(aprs_gate_check_ms / SAMPLE_MS) - 1);
    expect_gate("5 flag runs, the look 975 ms on", true, false);
    passes(1);
    expect_gate("5 flag runs, the look over: no packet", false, false);
    air_noise = 255;
    passes(2);
    air_noise = 60;
    passes(GATE_READS);
    expect_gate("the next signal: looked at", true, false);
    flag_runs += 5;
    passes((int)(aprs_gate_check_ms / SAMPLE_MS) - 2);
    flag_runs += 1;
    passes(1);
    expect_gate("6 flag runs: a packet", true, false);
    passes(60); // 1.5 s, the look's time long over
    expect_gate("a packet, 1.5 s on", true, false);

    // a fade (a satellite's pass): gone 200 ms, back
    air_noise = 255;
    passes(200 / SAMPLE_MS);
    expect_gate("a packet's signal gone 200 ms", true, false);
    air_noise = 60;
    passes(1);
    air_noise = 255;
    passes(GATE_HANG_MS / SAMPLE_MS - 1);
    expect_gate("back, then gone 225 ms", true, false);
    log_reset();
    passes(2);
    expect_gate("gone 250 ms: the packet's end", false, false);
    check(has("trx_af_out(0)"), "the packet's end: the FD6818's audio out not muted again under the closed squelch");

    // the squelch closing in a packet (the signal weaker, still under the gate): the FD6818's audio out kept on for
    // the APRS receiver (#393), muted at the packet's end
    air_noise = 40;
    passes(GATE_READS); // the gate looking and the squelch open in the same pass
    flag_runs += 6;
    passes(1);
    expect_gate("a packet under an open squelch", true, true);
    log_reset();
    air_noise = 63; // over the squelch's level + 3 (61), not over the gate's (64)
    passes(SQUELCH_READS);
    expect_squelch("the squelch closed in a packet", false, false);
    expect_gate("the squelch closed in a packet", true, false);
    check(!has("trx_af_out(0)"), "the squelch closed in a packet: the FD6818's audio out muted");
    air_noise = 255;
    log_reset();
    passes(GATE_HANG_MS / SAMPLE_MS + 1);
    expect_gate("that packet's end", false, false);
    check(has("trx_af_out(0)"), "that packet's end: the FD6818's audio out not muted again");

    // just after a tune the reading is not settled: no look. #394: the settled readings are the new channel's quiet
    // noise, so a signal already on it at the tune is not looked at; once it goes, the next one is
    chan(&c, CODEPLUG_MODE_FM, 14480000);
    air_noise = 60;
    tune(&c);
    expect_gate("a signal in the settle after a tune", false, false);
    passes(1);
    expect_gate("one settled reading: the settle's not counted", false, false);
    passes(4);
    expect_gate("a signal on the channel from the tune: its quiet noise, not looked at", false, false);
    air_noise = 255;
    passes(2);
    air_noise = 60;
    passes(GATE_READS);
    expect_gate("the next signal after it", true, false);

    // the receiver stopped (a scan): the switch high
    log_reset();
    radio_set_scanning(true);
    passes(1);
    check(!rs.aprs_running && has("aprs_radio_stop"), "the APRS receiver kept over a scan");
    expect_gate("the APRS receiver stopped", false, false);
    radio_set_scanning(false);
}

// A voice: 3 loud halves without a flag run (after the first 128 ms), 6 with a few; the switch high again
static void aprs_gate_voice(void)
{
    aprs_channel(5);
    air_noise = 60;
    passes(GATE_READS);
    expect_gate("a signal: looked at", true, false);
    // the switch just moved (the audio out opened, the carrier rising): loud halves not counted
    loud_halves += 5;
    passes(GATE_TRANSIENT_PASSES - 1);
    expect_gate("5 loud halves in the first 128 ms", true, false);
    loud_halves += 2;
    passes(1);
    expect_gate("2 loud halves after the first 128 ms", true, false);
    loud_halves += 1;
    passes(1);
    expect_gate("3 loud halves, no flag run: a voice", false, false);
    passes(20);
    expect_gate("a voice: the switch kept high", false, false);
    air_noise = 255;
    passes(2);

    // a flag run or a few (a short preamble, or a voice's chance one): 6 loud halves
    air_noise = 60;
    passes(GATE_READS);
    expect_gate("another signal: looked at again", true, false);
    passes(GATE_TRANSIENT_PASSES - 1);
    flag_runs += 2;
    loud_halves += 5;
    passes(1);
    expect_gate("2 flag runs and 5 loud halves", true, false);
    loud_halves += 1;
    passes(1);
    expect_gate("2 flag runs and 6 loud halves: a voice", false, false);
    air_noise = 255;
    passes(2);

    // the signal gone while looking: the switch high, the next signal looked at
    air_noise = 60;
    passes(3);
    expect_gate("a third signal", true, false);
    air_noise = (uint8_t)(aprs_gate_level + 3);
    passes(1);
    expect_gate("noise at the gate's level + 3: not gone", true, false);
    air_noise = (uint8_t)(aprs_gate_level + 4);
    passes(1);
    expect_gate("gone while looking", false, false);
    air_noise = 60;
    passes(GATE_READS);
    expect_gate("a fourth signal", true, false);
}

// A quiet carrier: no packet after aprs_gate_check_ms, the switch high unheard; the speaker's amplifier held off while
// it is quiet under an open squelch, on from the first loud half
static void aprs_gate_quiet(void)
{
    int look_passes = (int)(aprs_gate_check_ms / SAMPLE_MS);

    aprs_channel(5);
    air_noise = 60; // under the gate, the squelch closed
    passes(GATE_READS);
    passes(look_passes - 1);
    expect_gate("a quiet carrier looked at 975 ms", true, false);
    passes(1);
    expect_gate("a quiet carrier 1 s: the switch high", false, false);
    passes(40);
    expect_gate("the quiet carrier on: the switch kept high", false, false);
    air_noise = 255;
    passes(2);

    // the squelch open as well: the amplifier off while it is quiet (the baseband's whine alone)
    air_noise = 40;
    passes(1);
    expect_gate("a carrier under the squelch, one reading: not looked at yet", false, false);
    passes(1);
    expect_gate("a carrier under the squelch: looked at", true, false);
    check(radio_has_carrier() && rs.speaker_open, "the squelch not open under the noise 40");
    expect_gate("the squelch open, quiet: the amplifier held off", true, false);
    passes(GATE_TRANSIENT_PASSES);
    loud_halves += 1;
    passes(1);
    expect_gate("the first loud half: the amplifier on (the voice through the baseband)", true, true);
    check(rs.speaker_open, "the speaker closed by the gate");
    loud_halves += 2;
    passes(1);
    expect_gate("3 loud halves: the amplifier off first, the switch still low", true, false);
    passes(1);
    expect_gate("25 ms later (20 ms for the amplifier): the switch high", false, false);
    passes(1);
    expect_gate("25 ms after the switch (10 ms to settle): the amplifier on", false, true);
    air_noise = 255;
    log_reset();
    passes(2);
    expect_gate("the voice gone", false, false);
    check(has("trx_af_out(0)"), "the voice gone: the FD6818's audio out not muted");

    // the squelch open and quiet for the whole look: high after it, and heard from then on
    air_noise = 40;
    passes(GATE_READS + look_passes - 1);
    expect_gate("the squelch open, quiet 975 ms: the amplifier held off", true, false);
    passes(1);
    expect_gate("1 s: the switch high", false, false);
    passes(1);
    expect_gate("25 ms on: the amplifier on", false, true);
}

// The amplifier already on as a signal comes (squelch 1: the speaker always on): off first, the switch low 20 ms or
// more after it, and the other way round at the packet's end
static void aprs_gate_amp(void)
{
    aprs_channel(1);
    expect_squelch("squelch 1", true, true);
    air_noise = 60;
    passes(1);
    expect_gate("one reading under the gate's level: the amplifier kept on", false, true);
    passes(1);
    expect_gate("a signal with the amplifier on: the amplifier off first", false, false);
    passes(1);
    expect_gate("25 ms later: the switch low", true, false);
    passes(GATE_TRANSIENT_PASSES - 1);
    expect_gate("quiet: the amplifier held off", true, false);
    flag_runs += 6;
    passes(1);
    passes(1);
    expect_gate("a packet: the speaker as the squelch has it", true, true);
    air_noise = 255;
    passes(GATE_HANG_MS / SAMPLE_MS);
    expect_gate("the packet gone 250 ms: the amplifier off first", true, false);
    passes(1);
    expect_gate("then the switch high", false, false);
    passes(1);
    expect_gate("then the amplifier on again", false, true);
}

// #507: one reading under the gate's level is not a signal (idle noise dips under it now and then): no look, the
// FD6818's audio out kept muted; a reading at the level itself is not under it and starts the count again
static void aprs_gate_dip(void)
{
    aprs_channel(5);
    log_reset();
    for (int i = 0; i < 40; i++) {
        air_noise = (i & 1) ? 255 : 60;
        passes(1);
        expect_gate("one reading under the gate's level at a time", false, false);
    }
    check(!has("trx_af_out(1)"), "one reading under the gate's level at a time: the FD6818's audio out opened");
    air_noise = 60;
    passes(1);
    air_noise = (uint8_t)aprs_gate_level;
    passes(1);
    air_noise = 60;
    passes(1);
    expect_gate("under, at the level, under: not two in a row", false, false);
    passes(1);
    expect_gate("then two in a row: looked at", true, false);
}

// #394: the squelch open (squelch 1, the speaker always on) and the noise dipping under the gate's level one reading
// at a time: the amplifier kept on and the switch not moved (each look cut the speaker twice, a stutter)
static void aprs_gate_dip_open(void)
{
    aprs_channel(1);
    for (int i = 0; i < 40; i++) {
        air_noise = (i & 1) ? 70 : 60;
        passes(1);
        expect_gate("an open squelch, one dip at a time", false, true);
    }
    air_noise = 60;
    passes(1);
    passes(1);
    expect_gate("an open squelch, two dips in a row: the amplifier off first", false, false);
}

// A voice found, the amplifier off: the switch high only APRS_GATE_AMP_STOP_MS (20) after it, also when the task is
// woken sooner than its 25 ms pass (radio_wake(): a channel, the PTT, a beacon asked)
static void aprs_gate_amp_wake(void)
{
    aprs_channel(5);
    air_noise = 40;
    passes(GATE_READS + 1);
    passes(GATE_TRANSIENT_PASSES - 1);
    loud_halves += 1;
    passes(1);
    expect_gate("the first loud half: the amplifier on", true, true);
    loud_halves += 2;
    passes(1);
    expect_gate("3 loud halves: the amplifier off first", true, false);
    pass_after(1);
    expect_gate("a wake 1 ms after the amplifier went off", true, false);
    pass_after(18);
    expect_gate("the amplifier off 19 ms", true, false);
    pass_after(1);
    expect_gate("the amplifier off 20 ms: the switch high", false, false);
}

// #394: a signal is a reading APRS_GATE_QUIET_MARGIN (12) under the channel's quiet noise (its highest readings, down 1
// a second while nothing is heard), aprs_gate_level at most: a channel whose noise alone reads around the level (437.8
// MHz: 53-66) never starts a look on its own dips, a signal well under it does; the quiet noise taken again after a tune
#define GATE_QUIET_MARGIN 12
static void aprs_gate_quiet_noise(void)
{
    codeplug_channel_t c;

    aprs_channel(5);
    chan(&c, CODEPLUG_MODE_FM, 43780000);
    c.sql = 9; // the squelch opens under 46: these readings are the gate's alone
    air_noise = 66; // a noisy channel: its quiet noise 66, a signal under 54
    tune(&c);
    passes(4);
    log_reset();
    for (int i = 0; i < 400; i++) { // 10 s of the noise between 54 and 66, two dips in a row now and then
        static const uint8_t NOISE[] = {66, 58, 55, 63, 54, 54, 60, 65, 57, 56};
        air_noise = NOISE[i % 10];
        passes(1);
        if (pins[PIN_AUDIO_SW] == 0) {
            expect_gate("the noise alone around the gate's level", false, false);
            break;
        }
    }
    check(!has("trx_af_out(1)"), "the noise alone around the gate's level: the FD6818's audio out opened");
    air_noise = 53; // 13 under the quiet noise
    passes(GATE_READS);
    expect_gate("a signal 13 under the quiet noise", true, false);
    air_noise = 255;
    passes(GATE_HANG_MS / SAMPLE_MS + 2);
    expect_gate("that signal gone", false, false);

    // the quiet noise held at its highest reading, then down 1 a second while nothing is heard
    chan(&c, CODEPLUG_MODE_FM, 14480000);
    c.sql = 9;
    air_noise = 72; // its quiet noise 72: a signal under 60
    tune(&c);
    passes(4);
    air_noise = 66;
    passes(1000 / SAMPLE_MS + 1);
    air_noise = 59;
    passes(GATE_READS + 1);
    expect_gate("the quiet noise down from 72 to 71 after 1 s: 59 not a signal", false, false);
    air_noise = 66;
    passes(8 * 1000 / SAMPLE_MS);
    air_noise = 54;
    passes(GATE_READS + 1);
    expect_gate("the quiet noise down to the readings' 66, not under them: 54 not a signal", false, false);
    air_noise = 53;
    passes(GATE_READS);
    expect_gate("53: a signal", true, false);
    air_noise = 255;
    passes(GATE_HANG_MS / SAMPLE_MS + 2);

    // a quiet channel: aprs_gate_level the most a signal reads (the margin never lifts it)
    air_noise = 255;
    passes(4);
    air_noise = (uint8_t)aprs_gate_level;
    passes(GATE_READS + 1);
    expect_gate("at the gate's level under a quiet noise of 255: not a signal", false, false);
    air_noise = (uint8_t)(aprs_gate_level - 1);
    passes(GATE_READS);
    expect_gate("under the gate's level: a signal", true, false);
}

// The FM broadcast receiver playing keeps the switch high; its amplifier coming on while looking puts it high at once
static void aprs_gate_broadcast(void)
{
    aprs_channel(5);
    radio_broadcast_amp(true);
    air_noise = 60;
    passes(3);
    expect_gate("the broadcast receiver playing: a signal not looked at", false, true);
    radio_broadcast_amp(false);
    passes(1);
    expect_gate("the broadcast receiver off, one reading: not counted while it played", false, false);
    passes(1);
    expect_gate("the broadcast receiver off: the signal looked at", true, false);
    // its amplifier on while looking or in a packet (fm_radio.c after a call): the switch high at once, no hang
    radio_broadcast_amp(true);
    passes(1);
    expect_gate("the broadcast receiver's amplifier on while looking", false, true);
    radio_broadcast_amp(false);
    air_noise = 255;
    passes(2);
    air_noise = 60;
    passes(GATE_READS);
    flag_runs += 6;
    passes(1);
    expect_gate("a packet", true, false);
    radio_broadcast_amp(true);
    passes(1);
    expect_gate("the broadcast receiver's amplifier on in a packet", false, true);
    radio_broadcast_amp(false);
}

/* #481: USB / LSB received through the CPU (ssb_radio.c, ssb_radio_wanted()): the DMR engine's set up and recording
   (as the software receivers), the SSB demodulator started on the channel's frequency and sideband; the VFO's step only
   retunes it; another channel stops it */
static void ssb_rx(void)
{
    codeplug_channel_t c, n;

    boot();
    ssb_rx_on = true;
    chan(&c, CODEPLUG_MODE_USB, 14420000);
    tune(&c);
    ORDER("USB through the CPU", "gpio(2f,0)", "gpio(2e,0)", "trx_set_dmr", "trx_set_frequency(14420000,0)",
          "dmr_enter", "ssb_radio_start usb", "vox_setup");
    check(count_prefix("ssb_radio_start") == 1, "USB: the SSB receiver started %d times",
          count_prefix("ssb_radio_start"));
    check(count_prefix("trx_set_demod") == 0 && count_prefix("modem_fm_receive") == 0,
          "USB through the CPU: the FD6818's own SSB set up");
    check(!is_analog(), "USB through the CPU read as analog (the FD6818's squelch and speaker)");
    air_signal = 255;
    air_noise = 0;
    passes(3);
    check(!radio_has_carrier() && pins[PIN_AUDIO_AMP] == 0, "USB through the CPU: the FD6818's squelch opened");

    // the VFO's step (100 Hz, and 50 kHz at most): the oscillator moved, the receiver going on
    copy(&n, &c);
    n.rx_freq += 10;
    n.tx_freq += 10;
    tune(&n);
    check(has("ssb_radio_retune") && !has("ssb_radio_stop") && count_prefix("ssb_radio_start") == 0,
          "a 100 Hz step in USB not only retuned");
    check(count_prefix("trx_set_frequency") == 0 && count_prefix("dmr_") == 0, "a 100 Hz step in USB set it up again");
    check(radio_rx_frequency() == 14420010, "after a 100 Hz step radio_rx_frequency() %u", radio_rx_frequency());
    n.rx_freq += 5000;
    n.tx_freq += 5000;
    tune(&n);
    check(has("ssb_radio_retune") && !has("ssb_radio_stop"), "a 50 kHz step in USB not only retuned");
    n.rx_freq += 5001;
    n.tx_freq += 5001;
    tune(&n);
    ORDER("over 50 kHz in USB: set up again", "ssb_radio_stop", "trx_set_dmr", "ssb_radio_start usb");
    check(!has("ssb_radio_retune"), "over 50 kHz in USB only retuned");

    // the other sideband: started again for it
    n.mode = CODEPLUG_MODE_LSB;
    tune(&n);
    ORDER("USB to LSB", "ssb_radio_stop", "ssb_radio_start lsb");
    check(!has("ssb_radio_retune"), "USB to LSB only retuned");

    // to FM, DMR, none: stopped, not started again
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    tune(&c);
    ORDER("LSB to FM", "ssb_radio_stop", "dmr_leave", "modem_fm_receive(0,51)");
    check(count_prefix("ssb_radio_start") == 0, "LSB to FM: the SSB receiver started");
    chan(&c, CODEPLUG_MODE_USB, 14420000);
    tune(&c);
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    tune(&c);
    ORDER("USB to DMR", "ssb_radio_stop", "dmr_retune", "trx_set_dmr", "dmr_channel");
    check(count_prefix("ssb_radio_start") == 0, "USB to DMR: the SSB receiver started");
    chan(&c, CODEPLUG_MODE_LSB, 14420000);
    tune(&c);
    log_reset();
    radio_set_channel(NULL);
    passes(1);
    ORDER("LSB to none", "ssb_radio_stop", "dmr_leave", "trx_idle");

    // not wanted (ssb_radio_wanted() false): the FD6818's own SSB, the CPU's receiver not started
    ssb_rx_on = false;
    chan(&c, CODEPLUG_MODE_USB, 14420000);
    tune(&c);
    check(has("trx_set_demod(%d)", TRX_DEMOD_SSB) && count_prefix("ssb_radio_") == 0 && count_prefix("dmr_") == 0,
          "USB not through the CPU: not the FD6818's own SSB");
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*run)(void);
    } scenarios[] = {
        {"init", init_order},     {"squelch_fm", squelch_fm}, {"tones", tones},   {"squelch_am_ssb", squelch_am_ssb},
        {"monitor", monitor},
        {"tune_fm", tune_fm},     {"tune_digital", tune_digital}, {"retune", retune}, {"p25_follow", p25_follow},
        {"digital_signal", digital_signal}, {"digital_retune", digital_retune},
        {"digital_retune_s_meter", digital_retune_s_meter},
        {"noise_floor", noise_floor}, {"digital_tuned_on_call", digital_tuned_on_call},
        {"squelch_uptime", squelch_uptime}, {"beeps", beeps}, {"quiet", quiet}, {"audio_path", audio_path},
        {"scan", scan},           {"read_skips", read_skips}, {"ptt", ptt},       {"beacon", beacon},
        {"beacon_eco", beacon_eco}, {"queued_channel", queued_channel},
        {"data", data},
        {"squelch_curve", squelch_curve}, {"squelch_settle_reads", squelch_settle_reads},
        {"squelch_scan_one_read", squelch_scan_one_read},
        {"nxdn96_rx", nxdn96_rx},
        {"aprs_gate_packet", aprs_gate_packet}, {"aprs_gate_voice", aprs_gate_voice},
        {"aprs_gate_quiet", aprs_gate_quiet}, {"aprs_gate_amp", aprs_gate_amp},
        {"aprs_gate_amp_wake", aprs_gate_amp_wake},
        {"aprs_gate_dip", aprs_gate_dip}, {"aprs_gate_dip_open", aprs_gate_dip_open},
        {"aprs_gate_broadcast", aprs_gate_broadcast}, {"aprs_gate_quiet_noise", aprs_gate_quiet_noise},
        {"radio_retune", radio_retune_same}, {"ssb_rx", ssb_rx},
    };

    if (argc < 2) { // [--no-dump]: nothing else is printed anyway (testlib/known_fault.py)
        printf("usage: %s <scenario>\n", argv[0]);
        return 2;
    }
    for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        if (strcmp(argv[1], scenarios[i].name) == 0) {
            scenarios[i].run();
            log_reset();
            printf("END %d\n", failures);
            return failures ? 1 : 0;
        }
    }
    printf("unknown scenario %s\n", argv[1]);
    return 2;
}
