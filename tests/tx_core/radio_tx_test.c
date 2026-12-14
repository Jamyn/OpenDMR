// The radio task's transmit side (src/services/radio_tx.c) and its VOX (src/services/radio_vox.c, src/services/vox.c),
// driven through the real task, state machine, transmit check and receive side (radio.c, radio_fsm.c,
// radio_tx_check.c, radio_rx.c). The chips, the DMR engine, the digital transmitters, the tones and the beacon / data
// requests are fakes that log what the radio asks of them.
#include <math.h>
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
#include "hotspot.h"
#include "mdc1200.h"
#include "adc.h"
#include "security.h"
#include "p25_radio.h"
#include "nxdn_radio.h"
#include "m17_radio.h"
#include "dstar_radio.h"
#include "ysf_radio.h"
#include "dmr_soft.h"
#include "vox.h"
#include "flash_window.h"
#include "radio_internal.h"
#include "radio_task_fakes.h"
#include "aprs.h"
#include "aprs_radio.h"
#include "dmr_compat.h"
#include "ssb_radio.h"
#include "ssb_tx.h"
#include "extra_options.h"


/* The chips */

static int pins[256];
static uint8_t air_noise = 255;
static bool rf_locked = true;

void gpio_output(uint32_t pin, bool level)
{
    pins[pin & 0xFF] = level;
    ev("gpio(%02x,%d)", (unsigned)pin, level);
}

void trx_init(void) { ev("trx_init"); }
void trx_post_init(void) { ev("trx_post_init"); }
bool trx_locked(void) { return rf_locked; }
void trx_set_fm(uint8_t rx_volume) { ev("trx_set_fm(%u)", rx_volume); }
void trx_set_dmr(void) { ev("trx_set_dmr"); }
void trx_set_demod(trx_demod_t demod) { ev("trx_set_demod(%d)", (int)demod); }
void trx_am_gain_reset(void) {}
uint8_t trx_am_gain_step(void) { return 0; }
void trx_set_frequency(uint32_t frequency, bool wide) { ev("trx_set_frequency(%u,%d)", (unsigned)frequency, wide); }
void trx_tune(uint32_t frequency) { ev("trx_tune(%u)", (unsigned)frequency); }
void trx_receive(bool wide) { ev("trx_receive(%d)", wide); }
void trx_idle(void) { ev("trx_idle"); }
void trx_dmr_af(bool on) { ev("trx_dmr_af(%d)", on); }
void trx_af_out(bool on) { ev("trx_af_out(%d)", on); }
void trx_set_rx_tone(uint16_t tone) { ev("trx_set_rx_tone(%u)", tone); }
bool trx_rx_tone_detected(uint16_t tone) { (void)tone; return false; }
void trx_read_signal(uint8_t *signal, uint8_t *noise)
{
    *signal = 0;
    *noise = air_noise;
}
void trx_set_tx_tone(uint16_t tone) { ev("trx_set_tx_tone(%u)", tone); }
void trx_set_mic_gain(uint8_t gain) { ev("trx_set_mic_gain(%u)", gain); }
void trx_transmit_prepare(void) { ev("trx_transmit_prepare"); }
void trx_fm_tx_cal(uint8_t deviation) { ev("trx_fm_tx_cal(%u)", deviation); }
void trx_transmit(bool wide) { ev("trx_transmit(%d)", wide); }
void trx_tx_tone(uint16_t hz1, uint16_t hz2, uint8_t gain) { ev("trx_tx_tone(%u,%u,%u)", hz1, hz2, gain); }
void trx_tx_tone_end(void) { ev("trx_tx_tone_end"); }
void trx_tx_tail(bool dcs, bool phase_shift) { ev("trx_tx_tail(%d,%d)", dcs, phase_shift); }
void trx_tx_tail_end(void) { ev("trx_tx_tail_end"); }
void trx_tx_fsk(const uint8_t *data, uint32_t length, bool wide)
{
    (void)data;
    ev("trx_tx_fsk(%u,%d)", (unsigned)length, wide);
}

void modem_init(void) { ev("modem_init"); }
void modem_set_frequency_calibration(bool valid, uint8_t osc_tune, uint16_t rx_adjust, uint16_t mod_bias)
{
    (void)valid, (void)osc_tune, (void)rx_adjust, (void)mod_bias;
    ev("modem_cal");
}
void modem_fm_receive(bool wide, uint8_t dac_gain) { ev("modem_fm_receive(%d,%u)", wide, dac_gain); }
void modem_fm_audio(bool on) { ev("modem_fm_audio(%d)", on); }
void modem_pa_drive(uint16_t value) { ev("modem_pa_drive(%u)", value); }
void modem_fm_transmit(bool wide, uint8_t mic_gain) { ev("modem_fm_transmit(%d,%u)", wide, mic_gain); }

// The factory PA drive of Low, Middle and High at the frequency asked
static uint16_t cal_points[FACTORY_CAL_LEVELS] = {1000, 2000, 4000};
static uint32_t cal_frequency;
static const factory_cal_t cal = {.valid = true, .osc_tune = 85, .rx_adjust = 469};
void factory_cal_init(void) { ev("factory_cal_init"); }
const factory_cal_t *factory_cal_get(void) { return &cal; }
uint8_t factory_cal_analog_rx_volume(void) { return 13; }
uint8_t factory_cal_rx_dac_gain(void) { return 51; }
uint16_t factory_cal_mod_bias(uint32_t frequency) { return (uint16_t)(frequency / 100000); }
// FM transmit deviation (#405): a byte from the frequency, MHz modulo 256, to tell one TX frequency's from another's
uint8_t factory_cal_fm_deviation(uint32_t frequency) { return (uint8_t)(frequency / 100000); }
void factory_cal_pa_drive(uint32_t frequency, uint16_t drive[FACTORY_CAL_LEVELS])
{
    cal_frequency = frequency;
    memcpy(drive, cal_points, sizeof(cal_points));
}

void leds_green(bool on) { ev("leds_green(%d)", on); }
void leds_red(bool on) { ev("leds_red(%d)", on); }

// The UI: the VOX's PTT, and (vox_loop) the UI's answer to it, as the transmit screen does; ui_refuse PTT events
// refused as by ui.c's full queue
static bool vox_loop;
static int vox_presses, vox_releases, ui_refuse, ui_refused;
bool ui_post(const ui_event_t *e)
{
    if ((e->type == UI_EVENT_KEY_PRESS || e->type == UI_EVENT_KEY_RELEASE) && (e->key == UI_KEY_PTT)) {
        bool press = (e->type == UI_EVENT_KEY_PRESS);

        if (ui_refuse > 0) {
            ui_refuse--;
            ui_refused++;
            return false;
        }

        check(e->what == UI_KEY_FROM_VOX, "a PTT event posted without UI_KEY_FROM_VOX");
        ev(press ? "vox_press" : "vox_release");
        vox_presses += press;
        vox_releases += !press;
        if (vox_loop) {
            radio_transmit(press);
        }
    }
    return true;
}

settings_t settings;
const int16_t SOUND_RX_BEGIN[1];
const int16_t SOUND_RX_END[1];
const int16_t SOUND_DMR_TX_STOP[1];
void sound_play(const int16_t *melody)
{
    ev("%s", melody == SOUND_DMR_TX_STOP ? "beep_dmr_tx_stop" : "beep_other");
}

// The transmit tones: pattern 0 off, 1 and 2 melodies of (Hz, ms) pairs
static const int16_t MELODY_1[] = {800, 50, 1200, 70, -1, -1};
static const int16_t MELODY_2[] = {600, 40, -1, -1};
sound_tx_tones_t sound_tx_tones;
const int16_t *sound_tx_tone(uint8_t pattern)
{
    return (pattern == 1) ? MELODY_1 : ((pattern == 2) ? MELODY_2 : NULL);
}
void sound_play_volume(const int16_t *melody, uint8_t volume_divider)
{
    ev("local(%d,%u)", (melody == MELODY_1) ? 1 : ((melody == MELODY_2) ? 2 : -1), volume_divider);
}

void mdc1200_encode(uint8_t packet[MDC1200_PACKET_SIZE], uint8_t op, uint8_t arg, uint16_t unit_id)
{
    memset(packet, 0, MDC1200_PACKET_SIZE);
    ev("mdc(%02x,%02x,%04x)", op, arg, unit_id);
}

/* The DMR engine and the digital transmitters: transmitting while asked, then while "tail" says it still sends */

static bool dmr_on, dmr_tail, repeater_failed, hotspot_on;
void dmr_init(void) { ev("dmr_init"); }
void dmr_start(void) { ev("dmr_start"); }
void dmr_enter(const codeplug_channel_t *c) { (void)c; ev("dmr_enter"); }
void dmr_retune(void) { ev("dmr_retune"); }
void dmr_channel(const codeplug_channel_t *c) { (void)c; ev("dmr_channel"); }
void dmr_leave(void) { ev("dmr_leave"); }
bool dmr_channel_busy(void) { return false; }
void dmr_transmit(bool on) { dmr_on = on; ev("dmr_transmit(%d)", on); }
bool dmr_is_transmitting(void) { return dmr_on || dmr_tail; }
bool dmr_repeater_failed(void) { return repeater_failed; }
bool hotspot_active(void) { return hotspot_on; }

enum { DIG_P25, DIG_NXDN, DIG_M17, DIG_YSF, DIG_DSTAR, DIGS };
static const char *const dig_name[DIGS] = {"p25", "nxdn", "m17", "ysf", "dstar"};
static bool dig_on[DIGS], dig_tail[DIGS];
static void dig_transmit(int d, bool on) { dig_on[d] = on; ev("%s_transmit(%d)", dig_name[d], on); }
void p25_radio_start(void) { ev("p25_start"); }
void p25_radio_stop(void) { ev("p25_stop"); }
void p25_radio_hold(uint16_t tg) { (void)tg; }
void p25_radio_rx_retuned(void) {}
void p25_ev_log(uint16_t event, uint16_t arg) { ev("p25_ev_log(%u,%u)", event, arg); }
void p25_radio_transmit(bool on) { dig_transmit(DIG_P25, on); }
bool p25_radio_transmitting(void) { return dig_on[DIG_P25] || dig_tail[DIG_P25]; }
void nxdn_radio_start(bool nxdn96) { ev(nxdn96 ? "nxdn96_start" : "nxdn_start"); }
void nxdn_radio_stop(void) { ev("nxdn_stop"); }
void nxdn_radio_transmit(bool on) { dig_transmit(DIG_NXDN, on); }
bool nxdn_radio_transmitting(void) { return dig_on[DIG_NXDN] || dig_tail[DIG_NXDN]; }
void m17_radio_start(void) { ev("m17_start"); }
void m17_radio_stop(void) { ev("m17_stop"); }
void m17_radio_transmit(bool on) { dig_transmit(DIG_M17, on); }
bool m17_radio_transmitting(void) { return dig_on[DIG_M17] || dig_tail[DIG_M17]; }
void ysf_radio_start(void) { ev("ysf_start"); }
void ysf_radio_stop(void) { ev("ysf_stop"); }
void dstar_radio_start(void) { ev("dstar_start"); }
void dstar_radio_stop(void) { ev("dstar_stop"); }
void ysf_radio_transmit(bool on) { dig_transmit(DIG_YSF, on); }
// YSF's GPS data in a transmission (#483): set before each, from the option, the beaconing and the channel's APRS
static bool aprs_active, aprs_has_config;
bool aprs_is_active(void) { return aprs_active; }
bool aprs_channel_has_config(void) { return aprs_has_config; }
void ysf_radio_set_gps(bool on) { ev("ysf_gps(%d)", on); }

// SSB (#481): received through the CPU when ssb_rx_wanted; transmitted by ssb_tx.c (the interrupt), the calls logged
static bool ssb_rx_wanted, ssb_running, ssb_start_ok = true;
volatile uint8_t ssb_tx_enabled;
volatile uint16_t ssb_tx_mic_peak;
bool ssb_radio_wanted(uint8_t mode) { return ssb_rx_wanted && codeplug_mode_is_ssb(mode); }
void ssb_radio_start(uint32_t rx_freq, bool lsb) { ev("ssb_rx_start(%u,%d)", (unsigned)rx_freq, lsb); }
void ssb_radio_stop(void) { ev("ssb_rx_stop"); }
void ssb_radio_retune(uint32_t rx_freq) { ev("ssb_rx_retune(%u)", (unsigned)rx_freq); }
static uint32_t ssb_pa_pin;
bool ssb_tx_start(const ssb_tx_test_t *test)
{
    ev("ssb_tx_start(%s,%s)", test->lsb ? "lsb" : "usb", test->mic ? "mic" : "test");
    ssb_pa_pin = test->pa_pin;
    ssb_running = ssb_start_ok;
    return ssb_start_ok;
}
void ssb_tx_stop(void)
{
    ev("ssb_tx_stop");
    ssb_running = false;
}
bool ssb_tx_running(void) { return ssb_running; }
void trx_tx_baseband(bool on) { ev("trx_tx_baseband(%d)", on); }
void modem_fm_ram_transmit(bool on) { ev("modem_fm_ram(%d)", on); }
void modem_mic_gain(uint8_t gain) { ev("modem_mic_gain(%u)", gain); }
void sound_mic_start(void) { ev("mic_start"); }
void soundStopMicCapture(void) { ev("mic_stop"); }
bool ysf_radio_transmitting(void) { return dig_on[DIG_YSF] || dig_tail[DIG_YSF]; }
void dstar_radio_transmit(bool on) { dig_transmit(DIG_DSTAR, on); }
bool dstar_radio_transmitting(void) { return dig_on[DIG_DSTAR] || dig_tail[DIG_DSTAR]; }
static uint32_t extra_bits; // the extra options on: none (the standby LED off) unless a scenario sets them
bool extra_option(uint32_t bit) { return (extra_bits & bit) != 0; }
bool dmr_soft_wanted(void) { return false; }
void dmr_soft_start(void) {}
void dmr_soft_stop(void) {}

/* The VOX input, the PIN lock, the DMR transmitter task, the power saving */

static uint16_t vox_adc;
static bool secured;
uint16_t adc_read_vox(void) { return vox_adc; }
bool security_secured(void) { return secured; }
void rf_start(void) { ev("rf_start"); }
void rf_set_drive(uint16_t drive) { ev("rf_set_drive(%u)", drive); }
void eco_reset(void) {}
void eco_tick(void) {}
bool eco_rx_off(void) { return false; }

/* The beacon and the data burst requests */

static uint16_t aprs_request, data_request;
static bool aprs_ok = true, burst_ended;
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
bool aprs_can_start(void) { return aprs_ok; }
void aprs_tune(void) { ev("aprs_tune"); }
void aprs_restore(void) { ev("aprs_restore"); }
bool aprs_tuned_away(void) { return false; }
bool aprs_channel_busy(void) { return false; }
uint32_t aprs_listen_ms(void) { return 2000; }
// The APRS receiver (#381): started and stopped by the task; its configuration's frequency (0: any channel)
static uint32_t aprs_config_freq;
static bool aprs_start_ok = true;
uint32_t aprs_config_frequency(const codeplug_aprs_config_t *c)
{
    (void)c;
    return aprs_config_freq;
}
void aprs_radio_play(bool on) { (void)on; }
bool aprs_radio_playing(void) { return false; }
bool aprs_radio_denoise_changed(void) { return false; }
bool aprs_radio_start(bool speaker)
{
    ev("aprs_radio_start(%d)", speaker);
    return aprs_start_ok;
}
void aprs_radio_stop(void) { ev("aprs_radio_stop"); }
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
bool data_failed(void) { return false; }
void data_cancel(void) { ev("data_cancel"); }
uint32_t data_listen_ms(void) { return 2000; }

/* Set up */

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

// The DMR ID in the codeplug (big-endian BCD at 0xE8, as the CPS writes it)
static void put_dmr_id(uint32_t bcd)
{
    uint8_t b[4] = {(uint8_t)(bcd >> 24), (uint8_t)(bcd >> 16), (uint8_t)(bcd >> 8), (uint8_t)bcd};

    fw_put(0xE8, b, sizeof(b));
}

static void boot(void)
{
    settings.squelch_defaults[0] = 3;
    settings.squelch_defaults[1] = 4;
    settings.squelch_defaults[2] = 6;
    settings.analog_filter_level = 1;
    settings.audio_prompt_mode = SOUND_PROMPT_BEEP;
    settings.mic_gain_fm = 9;
    settings.tx_power_level = 5; // 4 W: the Middle point
    fw_erase();
    put_dmr_id(0x03101234);
    fw_put(0xE0, "VA3XYZ\xFF\xFF", 8); // the radio name, the callsign M17, YSF and D-STAR send
    radio_init();
    radio_start();
    log_reset();
}

static void tune(const codeplug_channel_t *c)
{
    log_reset();
    radio_set_channel(c);
    passes(1);
}

static bool state_is(const char *name)
{
    return strcmp(radio_state_name(), name) == 0;
}

// Nothing in the log reached the transmitter: no PA drive, PA switch, red LED, nor a digital transmitter asked
static void expect_no_tx(const char *label)
{
    for (int i = 0; i < log_n; i++) {
        const char *l = log_lines[i];
        bool bad = (strncmp(l, "modem_pa_drive(", 15) == 0 && strcmp(l, "modem_pa_drive(0)") != 0) ||
                   strcmp(l, "gpio(37,1)") == 0 || strcmp(l, "gpio(23,1)") == 0 || strcmp(l, "leds_red(1)") == 0 ||
                   strncmp(l, "rf_set_drive", 12) == 0 || strcmp(l, "trx_transmit(0)") == 0 ||
                   strcmp(l, "trx_transmit(1)") == 0 || (strstr(l, "_transmit(1)") != NULL);
        if (bad) {
            check(false, "%s: %s", label, l);
            dump_log();
            return;
        }
    }
    check(!radio_is_transmitting(), "%s: transmitting", label);
    check(pins[PIN_PA_VHF] == 0 && pins[PIN_PA_UHF] == 0, "%s: a PA switch on", label);
}

// The drive of a level from the factory points: the RF amplitude follows the drive, so the share of the way from one
// point to the next goes by the square root of the power (Low 1 W, Middle 4 W, High 10 W)
static int expected_drive(const uint16_t points[3], int level)
{
    static const double watts[9] = {0.05, 0.5, 1, 2, 3, 4, 5, 7, 10};
    static const double rated[3] = {1, 4, 10};
    int from = (level >= 8) ? 2 : ((level >= 5) ? 1 : 0);
    double share = (from == 2) ? 0 : (sqrt(watts[level]) - sqrt(rated[from])) / (sqrt(rated[from + 1]) - sqrt(rated[from]));
    int per_mille = (int)lround(share * 1000);
    int next = (from == 2) ? points[2] : points[from + 1];
    int drive = points[from] + ((next - points[from]) * per_mille) / 1000;

    return (drive < 0) ? 0 : ((drive > 4095) ? 4095 : drive);
}

/* Scenarios */

// The power levels: the factory points at 1, 4 and 10 W, the levels between on the square root of the power, the
// user's drive at level 9; clamped to the DAC's range
static void power(void)
{
    static const uint16_t tables[][3] = {{1000, 2000, 4000}, {100, 3000, 3900}, {2500, 3500, 4095}, {0, 0, 0}};

    boot();
    for (size_t t = 0; t < sizeof(tables) / sizeof(tables[0]); t++) {
        memcpy(cal_points, tables[t], sizeof(cal_points));
        for (int level = 0; level < 9; level++) {
            int want = expected_drive(tables[t], level);
            int got = level_drive(14652000, level);

            check(got == want, "table %u level %d: drive %d, expected %d", (unsigned)t, level, got, want);
        }
    }
    memcpy(cal_points, tables[0], sizeof(cal_points));
    check(level_drive(43000000, 0) == expected_drive(tables[0], 0) && cal_frequency == 43000000,
          "the factory points not asked at the frequency transmitted");
    settings.user_power = 1234;
    check(level_drive(14652000, 9) == 1234, "level 9: drive %d, expected the user's 1234", level_drive(14652000, 9));
    check(level_drive(14652000, 10) == 1234 && level_drive(14652000, 200) == 1234, "levels over 9 not the top one");
    check(level_drive(14652000, -1) == expected_drive(tables[0], 0), "a level under 0 not the lowest");
    settings.user_power = 5000;
    check(level_drive(14652000, 9) == 4095, "user drive 5000 not clamped to 4095: %d", level_drive(14652000, 9));

    // pa_drive(): the channel's power (1 - 10) over the radio's level
    codeplug_channel_t c;
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    tune(&c);
    settings.tx_power_level = 2;
    check(pa_drive(14652000) == 1000, "pa_drive() at level 2 (1 W) is %d", pa_drive(14652000));
    c.libre_dmr_power = 9; // level 8: 10 W
    tune(&c);
    check(pa_drive(14652000) == 4000, "the channel's power 9 (10 W) gives %d", pa_drive(14652000));
    c.libre_dmr_power = 1; // level 0
    tune(&c);
    check(pa_drive(14652000) == expected_drive(tables[0], 0), "the channel's power 1 gives %d", pa_drive(14652000));
}

// FM: the transmitter keyed in order (the tone and frequency, the deviation of the TX frequency after the FD6818 is
// set up for it (#405), then the PA switch of the band, then its drive), released
// in the reverse (the drive to 0 before the switches open) and back to the receive frequency
static void fm_tx(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    c.tx_freq = 14700000;
    c.tx_tone = 885;
    c.flag4 = FLAG4_WIDE;
    air_noise = 0; // a carrier: the squelch open before the PTT
    tune(&c);
    passes(1);
    check(rs.speaker_open, "the squelch not open before the PTT");
    log_reset();
    radio_transmit(true);
    passes(1);
    char drive[32];
    snprintf(drive, sizeof(drive), "modem_pa_drive(%d)", expected_drive(cal_points, 5));
    ORDER("key-up", "gpio(35,0)", "leds_red(1)", "trx_set_tx_tone(885)", "trx_set_frequency(14700000,1)",
          "gpio(22,0)", "gpio(24,0)", "trx_transmit_prepare", "trx_fm_tx_cal(147)", "trx_set_mic_gain(9)",
          "modem_fm_transmit(1,9)", "gpio(2e,1)", "trx_transmit(1)", "gpio(37,1)", drive);
    check(!rs.speaker_open && radio_is_transmitting() && state_is("tx_voice"), "not transmitting with the squelch shut");
    check(pins[PIN_PA_UHF] == 0, "the UHF PA on for a VHF transmission");
    check(count("gpio(37,1)") == 1, "the PA switched on %d times", count("gpio(37,1)"));

    // held: nothing more; the receiver isn't read
    log_reset();
    passes(10);
    check(!has("trx_transmit(1)") && !has("gpio(35,1)"), "the transmission restarted or the speaker opened");

    log_reset();
    radio_transmit(false);
    passes(1);
    ORDER("key-down", "modem_pa_drive(0)", "gpio(37,0)", "gpio(23,0)", "leds_red(0)", "trx_set_frequency(14652000,1)",
          "trx_receive(1)", "trx_set_rx_tone(65535)");
    check(!radio_is_transmitting() && state_is("rx"), "after the release: %s", radio_state_name());
    check(pins[PIN_PA_VHF] == 0 && pins[PIN_PA_UHF] == 0, "a PA switch left on");
    check(pins[PIN_LNA_VHF] == 1, "the VHF LNA not back on");
    int last_drive = -1;
    for (int i = 0; i < log_n; i++) {
        if (strncmp(log_lines[i], "modem_pa_drive(", 15) == 0) {
            last_drive = i;
        }
    }
    check(last_drive >= 0 && strcmp(log_lines[last_drive], "modem_pa_drive(0)") == 0, "the PA drive not left at 0");
    passes(1);
    check(rs.speaker_open, "the squelch not reopened on the carrier after the transmission");

    // the band edge: UHF from 280 MHz (its PA, its power)
    static const struct {
        uint32_t f;
        int pa;
    } edges[] = {{27997500, PIN_PA_VHF}, {27999999, 0}, {28000000, PIN_PA_UHF}, {44600000, PIN_PA_UHF}};
    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); i++) {
        chan(&c, CODEPLUG_MODE_FM, 14652000);
        c.tx_freq = edges[i].f;
        air_noise = 255;
        tune(&c);
        log_reset();
        radio_transmit(true);
        passes(1);
        if (edges[i].pa == 0) {
            check(radio_tx_check() == RADIO_TX_OUT_OF_BAND, "%u: not out of band", (unsigned)edges[i].f);
            expect_no_tx("a frequency the radio can't transmit on");
        } else {
            int other = (edges[i].pa == PIN_PA_VHF) ? PIN_PA_UHF : PIN_PA_VHF;
            check(pins[edges[i].pa] == 1 && pins[other] == 0, "%u: the PA of the wrong band", (unsigned)edges[i].f);
            check(cal_frequency == edges[i].f, "%u: the power of %u", (unsigned)edges[i].f, (unsigned)cal_frequency);
        }
        radio_transmit(false);
        passes(1);
        check(!radio_is_transmitting() && pins[PIN_PA_VHF] == 0 && pins[PIN_PA_UHF] == 0, "%u: not released",
              (unsigned)edges[i].f);
    }
}

// The FM tones: ours on the speaker, the air one sent, MDC1200 between; at the end the air tone, MDC1200, the tail
// while the carrier is still on, then off, then ours. A plain transmission (DTMF) sends none of them but the tail
static void fm_tones(void)
{
    codeplug_channel_t c;

    boot();
    sound_tx_tones = (sound_tx_tones_t){.air_start = 1, .air_end = 2, .local_start = 2, .local_end = 1,
                                        .air_level = 3, .local_volume = 4, .tail = SOUND_TAIL_PHASE,
                                        .mdc1200 = SOUND_MDC1200_BOTH};
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    c.tx_tone = 885;
    tune(&c);
    log_reset();
    radio_transmit(true);
    passes(1);
    ORDER("start", "trx_transmit(0)", "gpio(37,1)", "local(2,4)", "mdc(01,80,1234)", "trx_tx_fsk(22,0)",
          "trx_tx_tone(800,0,36)", "delay(50)", "trx_tx_tone(1200,0,36)", "delay(70)", "trx_tx_tone_end");
    check(!has("trx_tx_tail(0,1)"), "the tail at the start");
    log_reset();
    radio_transmit(false);
    passes(1);
    ORDER("end", "trx_tx_tone(600,0,36)", "delay(40)", "trx_tx_tone_end", "mdc(01,00,1234)", "trx_tx_fsk(22,0)",
          "trx_tx_tail(0,1)", "delay(300)", "trx_tx_tail_end", "modem_pa_drive(0)", "gpio(37,0)", "local(1,4)");
    check(!radio_is_transmitting() && state_is("rx"), "not back to receive after the tones");

    // plain: no tones, no MDC1200, the tail still (DCS: its 134.4 Hz; the 55 Hz setting)
    c.tx_tone = 0x8023;
    tune(&c);
    sound_tx_tones.tail = SOUND_TAIL_55HZ;
    log_reset();
    radio_transmit_plain();
    passes(1);
    radio_transmit(false);
    rs.tx_without_tones = true; // the release of a plain transmission keeps it plain
    passes(1);
    check(!has("local(2,4)") && !has("local(1,4)") && count_prefix("mdc(") == 0 && count_prefix("trx_tx_tone(") == 0,
          "a plain transmission with tones");
    ORDER("plain end", "trx_tx_tail(1,0)", "delay(300)", "trx_tx_tail_end", "modem_pa_drive(0)");
    check(!radio_is_transmitting(), "a plain transmission not released");

    // no tail without a tone, with the tail off, or a tail setting out of range
    static const struct {
        uint16_t tone;
        uint8_t tail;
    } none[] = {{CODEPLUG_CSS_NONE, SOUND_TAIL_PHASE}, {885, SOUND_TAIL_OFF}, {885, SOUND_TAILS}, {885, 200}};
    for (size_t i = 0; i < sizeof(none) / sizeof(none[0]); i++) {
        c.tx_tone = none[i].tone;
        tune(&c);
        sound_tx_tones.tail = none[i].tail;
        log_reset();
        radio_transmit(true);
        passes(1);
        radio_transmit(false);
        passes(1);
        check(count_prefix("trx_tx_tail") == 0 && !has("delay(300)"), "case %u: a tail sent", (unsigned)i);
        check(!radio_is_transmitting(), "case %u: not released", (unsigned)i);
    }

    // tones off (pattern 0): nothing sent nor played
    sound_tx_tones = (sound_tx_tones_t){.air_level = 3, .local_volume = 4};
    log_reset();
    radio_transmit(true);
    passes(1);
    radio_transmit(false);
    passes(1);
    check(count_prefix("trx_tx_tone") == 0 && count_prefix("local(") == 0 && count_prefix("mdc(") == 0,
          "tones off: a tone");
}

// MDC1200: at the start, the end or both as set; the unit ID the last 4 decimal digits of the DMR ID, as BCD
static void mdc(void)
{
    codeplug_channel_t c;
    static const struct {
        uint8_t mode;
        bool start, end;
    } modes[] = {{SOUND_MDC1200_OFF, false, false}, {SOUND_MDC1200_START, true, false},
                 {SOUND_MDC1200_END, false, true}, {SOUND_MDC1200_BOTH, true, true}, {SOUND_MDC1200_MODES, false, false}};

    boot();
    chan(&c, CODEPLUG_MODE_FM, 44600000);
    c.flag4 = FLAG4_WIDE;
    tune(&c);
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        sound_tx_tones.mdc1200 = modes[i].mode;
        log_reset();
        radio_transmit(true);
        passes(1);
        check(has("mdc(01,80,1234)") == modes[i].start, "mode %u: the start ID %d", modes[i].mode,
              has("mdc(01,80,1234)"));
        log_reset();
        radio_transmit(false);
        passes(1);
        check(has("mdc(01,00,1234)") == modes[i].end, "mode %u: the end ID %d", modes[i].mode,
              has("mdc(01,00,1234)"));
        if (modes[i].end) {
            ORDER("end ID before the carrier goes", "trx_tx_fsk(22,1)", "modem_pa_drive(0)");
        }
    }
    static const struct {
        uint32_t bcd;
        const char *line;
    } ids[] = {{0x00000056, "mdc(01,80,0056)"}, {0x02300000, "mdc(01,80,0000)"}, {0x16999999, "mdc(01,80,9999)"},
               {0x00001000, "mdc(01,80,1000)"}};
    sound_tx_tones.mdc1200 = SOUND_MDC1200_START;
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        put_dmr_id(ids[i].bcd);
        log_reset();
        radio_transmit(true);
        passes(1);
        check(has("%s", ids[i].line), "DMR ID %x: %s missing", (unsigned)ids[i].bcd, ids[i].line);
        radio_transmit(false);
        passes(1);
    }
}

// The tones the UI asks while transmitting (DTMF, the CW ID): sent once each change, the mic back for none
static void tx_tones_asked(void)
{
    codeplug_channel_t c;

    boot();
    sound_tx_tones.air_level = 2;
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    tune(&c);
    log_reset();
    radio_tx_signal(697, 1209);
    passes(2);
    check(count_prefix("trx_tx_tone") == 0, "a tone sent while receiving");
    radio_transmit(true);
    passes(1);
    check(has("trx_tx_tone(697,1209,24)"), "the asked tone not sent once transmitting");
    log_reset();
    passes(3);
    check(count_prefix("trx_tx_tone") == 0, "the same tone sent again");
    radio_tx_signal(RADIO_TX_SILENT, 0);
    passes(1);
    check(has("trx_tx_tone(0,0,24)"), "RADIO_TX_SILENT not a silent tone");
    radio_tx_signal(1000, 0);
    passes(1);
    check(has("trx_tx_tone(1000,0,24)"), "a single tone not sent");
    log_reset();
    radio_tx_signal(0, 0);
    passes(1);
    check(count("trx_tx_tone_end") == 1, "the mic not given back");
    radio_tx_signal(770, 1336);
    passes(1);
    // the release ends the tone before the carrier goes
    log_reset();
    radio_transmit(false);
    passes(1);
    ORDER("release", "trx_tx_tone_end", "modem_pa_drive(0)");
    // the next transmission starts without the old tone
    log_reset();
    radio_transmit(true);
    passes(2);
    check(count_prefix("trx_tx_tone(") == 0, "a tone of the last transmission sent again");
    radio_transmit(false);
    passes(1);
}

// DMR: the engine asked, the drive set, the LED; released, the engine finishes its last frames, then the stop beep
// unless silent, a hotspot, or a repeater that didn't answer
static void dmr_tx(void)
{
    codeplug_channel_t c;
    static const struct {
        uint8_t beep_options, prompt;
        bool hotspot, failed, beep;
    } beeps[] = {{0x02, SOUND_PROMPT_BEEP, false, false, true},     {0x00, SOUND_PROMPT_BEEP, false, false, false},
                 {0x02, SOUND_PROMPT_SILENT, false, false, false},  {0x02, SOUND_PROMPT_BEEP, true, false, false},
                 {0x02, SOUND_PROMPT_BEEP, false, true, false},     {0xFD, SOUND_PROMPT_BEEP, false, false, false},
                 {0x02, SOUND_PROMPT_NO_KEY_BEEP, false, false, true}};

    boot();
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    c.libre_dmr_power = 3; // 1 W
    tune(&c);
    for (size_t i = 0; i < sizeof(beeps) / sizeof(beeps[0]); i++) {
        settings.beep_options = beeps[i].beep_options;
        settings.audio_prompt_mode = beeps[i].prompt;
        hotspot_on = beeps[i].hotspot;
        repeater_failed = beeps[i].failed;
        log_reset();
        radio_transmit(true);
        passes(1);
        ORDER("DMR key-up", "rf_set_drive(1000)", "leds_red(1)", "dmr_transmit(1)");
        check(radio_is_transmitting() && state_is("tx_voice"), "case %u: DMR not transmitting", (unsigned)i);
        check(count_prefix("trx_transmit") == 0 && pins[PIN_PA_UHF] == 0 && pins[PIN_PA_VHF] == 0,
              "case %u: the FM transmitter keyed for DMR", (unsigned)i);
        check(count_prefix("trx_fm_tx_cal") == 0, "case %u: the FM deviation set for DMR", (unsigned)i);
        dmr_tail = true;
        log_reset();
        radio_transmit(false);
        passes(1);
        check(has("dmr_transmit(0)") && state_is("tx_ending") && radio_is_transmitting(),
              "case %u: release: %s", (unsigned)i, radio_state_name());
        passes(3);
        check(radio_is_transmitting() && !has("leds_red(0)"), "case %u: ended before the engine", (unsigned)i);
        dmr_tail = false;
        passes(1);
        check(!radio_is_transmitting() && state_is("rx") && has("leds_red(0)"), "case %u: not ended", (unsigned)i);
        check(has("beep_dmr_tx_stop") == beeps[i].beep, "case %u: the stop beep %d, expected %d", (unsigned)i,
              has("beep_dmr_tx_stop"), beeps[i].beep);
    }
}

// P25, NXDN, M17, YSF: each mode's transmitter asked; released, transmitting until its last frame, then receiving
static void digital_tx(void)
{
    static const uint8_t modes[DIGS] = {CODEPLUG_MODE_P25, CODEPLUG_MODE_NXDN, CODEPLUG_MODE_M17, CODEPLUG_MODE_YSF,
                                        CODEPLUG_MODE_DSTAR};
    codeplug_channel_t c;

    boot();
    for (int d = 0; d < DIGS; d++) {
        char on[24], off[24];

        snprintf(on, sizeof(on), "%s_transmit(1)", dig_name[d]);
        snprintf(off, sizeof(off), "%s_transmit(0)", dig_name[d]);
        chan(&c, modes[d], 44600000);
        tune(&c);
        log_reset();
        radio_transmit(true);
        passes(1);
        check(has("%s", on) && radio_is_transmitting() && state_is("tx_voice"), "%s: not transmitting", dig_name[d]);
        check(count_prefix("trx_transmit") == 0 && count("dmr_transmit(1)") == 0, "%s: another transmitter keyed",
              dig_name[d]);
        for (int o = 0; o < DIGS; o++) {
            check(o == d || !dig_on[o], "%s: the %s transmitter asked", dig_name[d], dig_name[o]);
        }
        dig_tail[d] = true;
        log_reset();
        radio_transmit(false);
        passes(2);
        check(has("%s", off) && radio_is_transmitting() && state_is("tx_ending"), "%s: ended before its last frame",
              dig_name[d]);
        dig_tail[d] = false;
        passes(1);
        check(!radio_is_transmitting() && state_is("rx"), "%s: not back to receive (%s)", dig_name[d],
              radio_state_name());
    }
}

// The transmit check refuses: nothing reaches any transmitter in any mode, the receiver stays on
static void refused(void)
{
    static const uint8_t modes[] = {CODEPLUG_MODE_FM,  CODEPLUG_MODE_DMR, CODEPLUG_MODE_P25,
                                    CODEPLUG_MODE_NXDN, CODEPLUG_MODE_M17, CODEPLUG_MODE_YSF,
                                    CODEPLUG_MODE_DSTAR, CODEPLUG_MODE_USB, CODEPLUG_MODE_LSB};
    codeplug_channel_t c;

    boot();
    ssb_tx_enabled = 1; // #481: USB / LSB refused as the other modes are with SSB TX on
    for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
        for (int why = 0; why < 4; why++) {
            chan(&c, modes[m], 14652000);
            if (why == 0) {
                c.flag4 = FLAG4_RX_ONLY;
            } else if (why == 1) {
                c.tx_freq = 12000000; // the air band: receive only
            } else if (why == 2) {
                c.tx_freq = 15500000;
                settings.tx_freq_limited = 1;
            } else {
                rf_locked = false;
            }
            tune(&c);
            check(radio_tx_check() != RADIO_TX_OK, "mode %d case %d: the check passes", modes[m], why);
            log_reset();
            radio_transmit(true);
            passes(3);
            expect_no_tx("refused");
            check(state_is("rx"), "mode %d case %d: state %s", modes[m], why, radio_state_name());
            radio_transmit(false);
            passes(1);
            settings.tx_freq_limited = 0;
            rf_locked = true;
        }
    }
    // AM, and USB / LSB with SSB TX off (#481: off at every start): nothing transmitted
    ssb_tx_enabled = 0;
    static const uint8_t rx_modes[] = {CODEPLUG_MODE_AM, CODEPLUG_MODE_USB, CODEPLUG_MODE_LSB};
    for (size_t m = 0; m < sizeof(rx_modes) / sizeof(rx_modes[0]); m++) {
        chan(&c, rx_modes[m], 14652000);
        tune(&c);
        log_reset();
        radio_transmit(true);
        passes(2);
        expect_no_tx("AM, or SSB with SSB TX off");
        radio_transmit(false);
        passes(1);
    }
    // no channel
    log_reset();
    radio_set_channel(NULL);
    passes(1);
    radio_transmit(true);
    passes(2);
    expect_no_tx("no channel");
    radio_transmit(false);
    passes(1);
    // the backend for no channel is FM's, and it refuses the receive-only modes itself (#481: USB / LSB have their own)
    chan(&c, CODEPLUG_MODE_FM, 14652000);
    check(tx_backend_of(NULL, false) == tx_backend_of(&c, true), "no channel: not FM's backend");
    c.mode = CODEPLUG_MODE_AM;
    rs.channel = c;
    check(!tx_backend_of(&c, true)->can_start(), "FM's backend starts on an AM channel");
}

// The beacon: the FM carrier keyed around its frame, then the receiver back; refused when its own check says no
static void beacon(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14439000);
    tune(&c);
    log_reset();
    aprs_request = 5;
    passes(1);
    ORDER("beacon", "aprs_tune", "gpio(37,1)", "modem_pa_drive(2000)", "aprs_frame", "modem_pa_drive(0)", "gpio(37,0)",
          "leds_red(0)", "aprs_finished(5,1)", "aprs_restore");
    check(!radio_is_transmitting() && state_is("rx"), "the beacon left the radio %s", radio_state_name());
    check(count("aprs_frame") == 1, "the frame sent %d times", count("aprs_frame"));

    aprs_ok = false;
    log_reset();
    aprs_request = 6;
    passes(2);
    check(has("aprs_finished(6,%d)", RADIO_REFUSED), "a beacon its check refuses not refused");
    expect_no_tx("refused beacon");
    aprs_ok = true;
}

// A data burst: on a DMR channel the drive and the LED around the engine's burst; not on a hotspot
static void data(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    tune(&c);
    log_reset();
    data_request = 0x8001;
    passes(1);
    ORDER("burst", "rf_set_drive(2000)", "leds_red(1)", "data_start");
    check(radio_is_transmitting(), "not transmitting the burst");
    burst_ended = true;
    passes(1);
    burst_ended = false;
    ORDER("burst end", "leds_red(0)", "data_finished(32769,1)");
    check(!radio_is_transmitting() && state_is("rx"), "after the burst: %s", radio_state_name());

    hotspot_on = true;
    log_reset();
    data_request = 0x8002;
    passes(2);
    check(has("data_finished(32770,%d)", RADIO_REFUSED) && !has("data_start"), "a burst during the hotspot");
    expect_no_tx("burst during the hotspot");
    hotspot_on = false;

    chan(&c, CODEPLUG_MODE_P25, 43000000); // the engine runs, but not a DMR channel
    tune(&c);
    log_reset();
    data_request = 0x8003;
    passes(2);
    check(has("data_finished(32771,%d)", RADIO_REFUSED) && !has("data_start"), "a burst on a P25 channel");
}

/* The VOX */

#define LOUD  200 // over level 5's threshold (114)
#define QUIET 0

// n VOX samples (100 ms each, 4 passes) at the level
static void vox_samples(int n, uint16_t level)
{
    vox_adc = level;
    passes(4 * n);
}

static void vox_channel(codeplug_channel_t *c, uint8_t flag4)
{
    chan(c, CODEPLUG_MODE_FM, 14652000);
    c->flag4 = flag4;
    settings.vox_threshold = 5;
    settings.vox_tail_units = 2; // 1 s
}

// Keyed after 1 s of settling and two loud samples in a row; released after the hang (the tail units, 500 ms each)
// once quiet; the UI's PTT then starts and ends the transmission
static void vox_keying(void)
{
    codeplug_channel_t c;

    boot();
    vox_channel(&c, FLAG4_VOX);
    vox_adc = LOUD;
    tune(&c); // the first sample
    check(vox_running(), "the VOX not on for a VOX channel");
    vox_samples(10, LOUD);
    check(vox_presses == 0, "keyed within the 1 s settling");
    vox_samples(1, LOUD);
    check(vox_presses == 1, "not keyed on the second loud sample after settling");
    check(rs.ptt_down == false, "the VOX pressed the PTT itself, not through the UI");
    vox_samples(10, LOUD);
    check(vox_presses == 1 && vox_releases == 0, "pressed again or released while loud");
    vox_samples(10, QUIET);
    check(vox_releases == 0, "released before its 1 s hang");
    vox_samples(1, QUIET);
    check(vox_releases == 1, "not released after its hang");
    vox_samples(5, QUIET);
    check(vox_presses == 1 && vox_releases == 1, "posted again when quiet");

    // a quieter syllable while keyed (over 2/3 of the threshold) keeps it keyed; a hang of 1.5 s
    settings.vox_tail_units = 3;
    vox_samples(2, LOUD);
    check(vox_presses == 2, "not keyed again at once after its own release");
    vox_samples(14, QUIET);
    vox_samples(1, 80);
    vox_samples(15, QUIET);
    check(vox_releases == 1, "released while the speech went on quieter");
    vox_samples(1, QUIET);
    check(vox_releases == 2, "not released after the 1.5 s hang");

    // one loud reading in a window is enough (the ADC read each pass, the loudest of the window taken)
    vox_samples(1, QUIET);
    for (int s = 0; s < 2; s++) {
        vox_adc = LOUD;
        passes(1);
        vox_adc = QUIET;
        passes(3);
    }
    check(vox_presses == 3, "two loud readings between the samples didn't key it");
    vox_samples(20, QUIET);
    check(vox_releases == 3, "not released");

    // closed through the UI: the VOX transmits and returns to receive
    vox_loop = true;
    log_reset();
    vox_samples(2, LOUD);
    check(vox_presses == 4, "not keyed");
    passes(1);
    check(radio_is_transmitting() && state_is("tx_voice"), "the VOX's PTT didn't transmit");
    vox_samples(20, LOUD);
    check(radio_is_transmitting(), "the transmission cut while the speech goes on");
    vox_samples(16, QUIET);
    passes(1);
    check(vox_releases == 4 && !radio_is_transmitting() && state_is("rx"), "the VOX left the radio %s",
          radio_state_name());
    vox_loop = false;
}

// Not on a receive-only channel or mode, not with the level off, not without a channel
static void vox_off(void)
{
    codeplug_channel_t c;

    boot();
    static const struct {
        uint8_t mode, flag4, threshold;
    } off[] = {{CODEPLUG_MODE_FM, FLAG4_VOX | FLAG4_RX_ONLY, 5},
               {CODEPLUG_MODE_FM, FLAG4_RX_ONLY | FLAG4_VOX | FLAG4_WIDE, 13},
               {CODEPLUG_MODE_AM, FLAG4_VOX, 5},
               {CODEPLUG_MODE_FM, FLAG4_VOX, 0},
               {CODEPLUG_MODE_FM, 0, 5}};
    for (size_t i = 0; i < sizeof(off) / sizeof(off[0]); i++) {
        vox_channel(&c, off[i].flag4);
        c.mode = off[i].mode;
        settings.vox_threshold = off[i].threshold;
        vox_adc = 4095;
        tune(&c);
        vox_samples(40, 4095);
        check(!vox_running() && vox_presses == 0, "case %u: the VOX on (%d) or keyed (%d)", (unsigned)i, vox_running(),
              vox_presses);
        expect_no_tx("VOX off");
    }
    // a P25 control channel never transmits (codeplug_channel_rx_only()); the same P25 channel without it: the VOX on
    vox_channel(&c, FLAG4_VOX);
    c.mode = CODEPLUG_MODE_P25;
    tune(&c);
    passes(1);
    check(vox_running(), "VOX off on a P25 channel");
    c.flag3 = CODEPLUG_FLAG3_P25_TRUNK;
    tune(&c);
    vox_samples(40, 4095);
    check(!vox_running() && vox_presses == 0, "VOX on a P25 control channel: on (%d) or keyed (%d)", vox_running(),
          vox_presses);
    expect_no_tx("VOX on a P25 control channel");
    c.mode = CODEPLUG_MODE_NXDN; // NXDN96: received only (#510)
    c.flag3 = CODEPLUG_FLAG3_NXDN96;
    tune(&c);
    vox_samples(40, 4095);
    check(!vox_running() && vox_presses == 0, "VOX on an NXDN96 channel: on (%d) or keyed (%d)", vox_running(),
          vox_presses);
    expect_no_tx("VOX on an NXDN96 channel");
    c.flag3 = 0;
    radio_set_channel(NULL);
    passes(1);
    vox_samples(40, 4095);
    check(!vox_running() && vox_presses == 0, "VOX without a channel");

    // keyed, then the channel becomes RX-only: the VOX's PTT released at once
    vox_channel(&c, FLAG4_VOX);
    tune(&c);
    vox_samples(12, LOUD);
    check(vox_presses == 1 && vox_releases == 0, "not keyed");
    vox_channel(&c, FLAG4_VOX | FLAG4_RX_ONLY);
    tune(&c);
    check(vox_releases == 1 && !vox_running(), "the VOX's PTT not released for an RX-only channel");
    log_reset();
    vox_samples(20, LOUD);
    check(vox_presses == 1, "keyed on an RX-only channel");
    expect_no_tx("VOX on an RX-only channel");

    // the VOX level cleared in the menu while keyed: released
    vox_channel(&c, FLAG4_VOX);
    tune(&c);
    vox_samples(12, LOUD);
    check(vox_presses == 2, "not keyed again");
    settings.vox_threshold = 0;
    passes(1);
    check(vox_releases == 2 && !vox_running(), "the level cleared: still keyed");

    // transmitting by VOX, a channel asked for: tuned once the VOX lets go, then its VOX off
    vox_loop = true;
    vox_channel(&c, FLAG4_VOX);
    tune(&c);
    vox_samples(12, LOUD);
    passes(1);
    check(vox_presses == 3 && radio_is_transmitting(), "not transmitting by VOX");
    vox_channel(&c, FLAG4_VOX | FLAG4_RX_ONLY);
    radio_set_channel(&c);
    vox_samples(5, LOUD);
    check(radio_is_transmitting(), "a channel change cut the transmission");
    vox_samples(12, QUIET);
    passes(1);
    check(vox_releases == 3 && !radio_is_transmitting() && state_is("rx") && !vox_running(),
          "not back to receive on the RX-only channel");
    log_reset();
    vox_samples(20, LOUD);
    check(vox_presses == 3, "keyed on the RX-only channel");
    expect_no_tx("VOX on the RX-only channel after a transmission");
    vox_loop = false;

    // keyed (the PTT refused: out of band): no transmission
    vox_loop = true;
    vox_channel(&c, FLAG4_VOX);
    c.tx_freq = 12000000;
    tune(&c);
    log_reset();
    vox_samples(14, LOUD);
    check(vox_presses == 4, "the VOX not keyed on a channel the check refuses");
    expect_no_tx("VOX out of band");
    vox_loop = false;
}

// A key gives the transmitter back to the keys; the PIN lock, a received signal and a beep keep it off
static void vox_holds(void)
{
    codeplug_channel_t c;

    boot();
    vox_channel(&c, FLAG4_VOX);
    tune(&c);
    vox_samples(12, LOUD);
    check(vox_presses == 1, "not keyed");
    // a key, the PTT not held: the VOX's PTT released, then 1 s of settling
    radio_vox_key(false);
    passes(1);
    check(vox_releases == 1, "a key didn't release the VOX's PTT");
    vox_samples(11, LOUD);
    check(vox_presses == 1, "keyed again within the settling after a key");
    vox_samples(1, LOUD);
    check(vox_presses == 2, "not keyed again after the settling");
    // the PTT held: its own release ends the transmission, the VOX posts nothing
    radio_vox_key(true);
    passes(1);
    check(vox_releases == 1, "the VOX released a PTT held by hand");
    // the PTT held by hand: the VOX doesn't press it
    radio_transmit(true);
    vox_samples(20, LOUD);
    check(vox_presses == 2, "the VOX pressed a PTT already held");
    radio_transmit(false);
    passes(1);

    // the PIN lock: released, never keyed
    vox_samples(12, LOUD);
    check(vox_presses == 3, "not keyed after the hand PTT");
    secured = true;
    vox_samples(1, LOUD);
    check(vox_releases == 2, "the PIN lock didn't release the VOX's PTT");
    vox_samples(30, LOUD);
    check(vox_presses == 3, "keyed while secured");
    secured = false;
    vox_samples(12, LOUD);
    check(vox_presses == 4, "not keyed once unlocked");
    vox_samples(20, QUIET);
    check(vox_releases == 3, "not released");

    // a beep (the speaker into the mic): settling again, not keyed while it plays
    rs.beep_needs_amp = true;
    vox_samples(30, LOUD);
    check(vox_presses == 4, "keyed by a beep");
    rs.beep_needs_amp = false;
    vox_samples(11, LOUD);
    check(vox_presses == 4, "keyed within the settling after a beep");
    vox_samples(1, LOUD);
    check(vox_presses == 5, "not keyed after the beep");
    // while keyed a beep (DMR's start beep) doesn't release it
    rs.beep_needs_amp = true;
    vox_samples(2, LOUD);
    rs.beep_needs_amp = false;
    vox_samples(15, LOUD);
    check(vox_releases == 3, "a beep released the VOX's PTT");
    vox_samples(20, QUIET);
    check(vox_releases == 4, "not released");

    // a received signal: the VOX waits for it to end, then settles 1 s
    air_noise = 0;
    vox_samples(30, LOUD);
    check(rs.speaker_open && vox_presses == 5, "keyed while receiving");
    air_noise = 255;
    passes(1);
    check(!rs.speaker_open, "the squelch not closed");
    vox_samples(9, LOUD);
    check(vox_presses == 5, "keyed within 1 s after the received signal");
    vox_samples(4, LOUD);
    check(vox_presses == 6, "not keyed after the received signal");
}

// Audit C-25: the VOX's release refused by the UI's full queue (ui_post() does not wait). The transmit screen ends
// the transmission only on that release (app/tx_screen.c handle()): it is posted again on the next pass.
static void vox_release_refused(void)
{
    codeplug_channel_t c;

    boot();
    vox_loop = true;
    vox_channel(&c, FLAG4_VOX);
    tune(&c);
    vox_samples(12, LOUD);
    passes(1);
    check(vox_presses == 1 && radio_is_transmitting(), "not transmitting by VOX");
    ui_refuse = 1;
    vox_samples(20, QUIET); // released after its 1 s hang: refused
    passes(1);
    check(ui_refused == 1, "the VOX's release not refused");
    check(vox_releases == 1 && !radio_is_transmitting() && state_is("rx"), "the refused VOX release posted again");
    vox_loop = false;
}

// A refused VOX release, then the PTT pressed before it went through: not posted, the PTT's own release ends the
// transmission (as a key while keyed: vox_check())
static void vox_release_ptt_held(void)
{
    codeplug_channel_t c;

    boot();
    vox_loop = true;
    vox_channel(&c, FLAG4_VOX);
    tune(&c);
    vox_samples(12, LOUD);
    passes(1);
    check(vox_presses == 1 && radio_is_transmitting(), "not transmitting by VOX");
    ui_refuse = 1;
    vox_adc = QUIET;
    while (ui_refused == 0 && radio_is_transmitting() && vox_releases == 0) {
        passes(1);
    }
    check(ui_refused == 1, "the VOX's release not refused");
    radio_vox_key(true); // the PTT pressed (input.c)
    vox_samples(20, QUIET);
    check(vox_releases == 0 && radio_is_transmitting(), "the VOX's release posted with the PTT held");
    radio_vox_key(false); // its release: the transmit screen ends the transmission
    radio_transmit(false);
    vox_samples(20, QUIET);
    check(vox_releases == 0 && !radio_is_transmitting(), "the VOX's release posted after the PTT's");
    vox_loop = false;
}

// First switched on after 24.86 days (2^31 ms) of uptime: its sample clock starts then, not from 0 (radio_vox.c)
static void vox_late_start(void)
{
    codeplug_channel_t c;

    now = 0x80000000u + 100000u;
    boot();
    vox_channel(&c, FLAG4_VOX);
    vox_adc = LOUD;
    tune(&c);
    check(vox_running(), "the VOX not on for a VOX channel");
    vox_samples(12, LOUD);
    check(vox_presses == 1, "not keyed when first on after 24.86 days of uptime");
}

/* SSB transmit (#481, #484) */

static char demod_fm[24], demod_ssb[24], drive_mid[32];
static void ssb_lines(void)
{
    snprintf(demod_fm, sizeof(demod_fm), "trx_set_demod(%d)", (int)TRX_DEMOD_FM);
    snprintf(demod_ssb, sizeof(demod_ssb), "trx_set_demod(%d)", (int)TRX_DEMOD_SSB);
    snprintf(drive_mid, sizeof(drive_mid), "modem_pa_drive(%d)", expected_drive(cal_points, 5));
}

// #481: SSB transmits only with Radio options' SSB TX on (off at every start; off, nothing sent, as AM). On: the FM
// transmitter keyed with the FD6818's FM demodulator, the codec's mic at DMR's gain, no CTCSS, the baseband's FM path
// from its TX RAM, then the SSB interrupt; released, the interrupt and the mic stopped before the PA, then SSB again
static void ssb_tx(void)
{
    codeplug_channel_t c;

    boot();
    ssb_lines();
    settings.mic_gain_dmr = 7;
    for (int m = 0; m < 2; m++) {
        bool lsb = (m == 1);
        const char *name = lsb ? "LSB" : "USB";

        chan(&c, lsb ? CODEPLUG_MODE_LSB : CODEPLUG_MODE_USB, 14420000);
        c.tx_tone = 885;
        ssb_tx_enabled = 0;
        tune(&c);
        log_reset();
        radio_transmit(true);
        passes(2);
        expect_no_tx("SSB TX off");
        check(count_prefix("ssb_tx_start") == 0 && !has("mic_start") && !has("trx_tx_baseband(1)"),
              "%s, SSB TX off: the SSB transmitter started", name);
        check(state_is("rx"), "%s, SSB TX off: state %s", name, radio_state_name());
        radio_transmit(false);
        passes(1);

        ssb_tx_enabled = 1;
        log_reset();
        radio_transmit(true);
        passes(1);
        ORDER(name, demod_fm, "leds_red(1)", "trx_set_tx_tone(885)", "trx_set_frequency(14420000,0)",
              "trx_transmit(0)", "gpio(37,1)", drive_mid, "modem_mic_gain(7)", "mic_start", "trx_set_tx_tone(65535)",
              "trx_tx_baseband(1)", "gpio(2e,0)", "modem_fm_ram(1)", lsb ? "ssb_tx_start(lsb,mic)" : "ssb_tx_start(usb,mic)");
        check(radio_is_transmitting() && state_is("tx_voice") && ssb_tx_running(), "%s, SSB TX on: not transmitting",
              name);
        check(ssb_pa_pin == PIN_PA_VHF, "%s: the SSB interrupt given the PA switch %02x", name, (unsigned)ssb_pa_pin);
        check(count_prefix("ssb_tx_start") == 1, "%s: the SSB transmitter started %d times", name,
              count_prefix("ssb_tx_start"));

        log_reset();
        radio_transmit(false);
        passes(1);
        ORDER(name, "mic_stop", "ssb_tx_stop", "modem_fm_ram(0)", "trx_tx_baseband(0)", "gpio(2e,1)",
              "trx_set_tx_tone(885)", "modem_pa_drive(0)", "gpio(37,0)", "leds_red(0)", demod_ssb);
        check(!radio_is_transmitting() && state_is("rx") && !ssb_tx_running(), "%s: not back to receive (%s)", name,
              radio_state_name());
        check(pins[PIN_PA_VHF] == 0 && pins[PIN_PA_UHF] == 0 && pins[PIN_MIC_MUT] == 1,
              "%s: a PA switch left on, or the mic left to the modem", name);
    }
    // UHF: the UHF PA switch to the SSB interrupt
    chan(&c, CODEPLUG_MODE_USB, 43230000);
    tune(&c);
    radio_transmit(true);
    passes(1);
    check(ssb_tx_running() && ssb_pa_pin == PIN_PA_UHF && pins[PIN_PA_UHF] == 1,
          "UHF USB: the SSB interrupt given the PA switch %02x", (unsigned)ssb_pa_pin);
    radio_transmit(false);
    passes(1);
    ssb_tx_enabled = 0;
}

// #481: SSB received through the CPU: that receiver and the DMR engine stopped before the transmission, the FD6818's
// FM settings; released, the SSB receiver started again on the channel
static void ssb_tx_cpu(void)
{
    codeplug_channel_t c;

    boot();
    ssb_lines();
    ssb_rx_wanted = true;
    ssb_tx_enabled = 1;
    chan(&c, CODEPLUG_MODE_LSB, 14420000);
    tune(&c);
    check(has("ssb_rx_start(14420000,1)"), "the SSB receiver not started on an LSB channel");
    check(rs.dmr_running, "the DMR engine not running under the CPU's SSB receiver");
    log_reset();
    radio_transmit(true);
    passes(1);
    ORDER("from the CPU's SSB receiver", "ssb_rx_stop", "dmr_leave", "trx_set_fm(13)", demod_fm, "gpio(37,1)",
          "mic_start", "modem_fm_ram(1)", "ssb_tx_start(lsb,mic)");
    check(radio_is_transmitting() && ssb_tx_running(), "not transmitting SSB");
    check(count("ssb_rx_start(14420000,1)") == 0, "the SSB receiver started while transmitting");
    log_reset();
    radio_transmit(false);
    passes(1);
    ORDER("back to the CPU's SSB receiver", "ssb_tx_stop", "modem_pa_drive(0)", "gpio(37,0)", demod_ssb,
          "ssb_rx_start(14420000,1)");
    check(!radio_is_transmitting() && state_is("rx"), "not back to receive (%s)", radio_state_name());
    ssb_rx_wanted = false;
    ssb_tx_enabled = 0;
}

// #481: the cable's SSB test (radio_ssb_test()): an FM transmission goes on as SSB; refused when not transmitting,
// already on or without RF lock; NULL: back to FM, the transmission going on (releasing the PTT does it too)
static void ssb_test(void)
{
    codeplug_channel_t c;
    ssb_tx_test_t t = {.tone1_hz = 1000, .peak = 1000};

    boot();
    ssb_lines();
    chan(&c, CODEPLUG_MODE_FM, 14420000);
    c.tx_tone = 885;
    tune(&c);
    log_reset();
    check(!radio_ssb_test(&t), "not transmitting: the SSB test not refused");
    check(log_n == 0, "not transmitting: the transmitter touched (%s)", log_n ? log_lines[0] : "");
    check(radio_ssb_test(NULL), "back to FM with nothing on: refused");
    check(log_n == 0, "back to FM with nothing on: the transmitter touched (%s)", log_n ? log_lines[0] : "");

    radio_transmit(true);
    passes(1);
    rf_locked = false;
    log_reset();
    check(!radio_ssb_test(&t), "without RF lock: the SSB test not refused");
    check(count_prefix("ssb_tx_start") == 0 && !has("trx_tx_baseband(1)"), "without RF lock: the SSB test set up");
    rf_locked = true;

    log_reset();
    check(radio_ssb_test(&t), "transmitting FM: the SSB test refused");
    ORDER("the SSB test", "trx_set_tx_tone(65535)", "trx_tx_baseband(1)", "gpio(2e,0)", "modem_fm_ram(1)",
          "ssb_tx_start(usb,test)");
    check(ssb_pa_pin == PIN_PA_VHF, "the SSB test given the PA switch %02x", (unsigned)ssb_pa_pin);
    log_reset();
    check(!radio_ssb_test(&t), "already on: the SSB test not refused");
    check(count_prefix("ssb_tx_start") == 0, "already on: started again");

    log_reset();
    check(radio_ssb_test(NULL), "back to FM: refused");
    ORDER("back to FM", "ssb_tx_stop", "modem_fm_ram(0)", "trx_tx_baseband(0)", "gpio(2e,1)", "trx_set_tx_tone(885)",
          drive_mid);
    check(radio_is_transmitting() && state_is("tx_voice") && pins[PIN_PA_VHF] == 1, "back to FM: the FM transmission ended");
    check(!has("modem_pa_drive(0)"), "back to FM: the PA drive to 0");

    check(radio_ssb_test(&t), "the SSB test again: refused");
    log_reset();
    radio_transmit(false);
    passes(1);
    ORDER("the PTT released in the SSB test", "ssb_tx_stop", "modem_fm_ram(0)", "trx_tx_baseband(0)", "gpio(2e,1)",
          "modem_pa_drive(0)", "gpio(37,0)");
    check(!radio_is_transmitting() && !ssb_tx_running(), "the PTT released: the SSB test still on");
}

// The cable's SSB test is for an FM transmission: refused during another mode's (DMR's engine sends its own)
static void ssb_test_dmr(void)
{
    codeplug_channel_t c;
    ssb_tx_test_t t = {.tone1_hz = 1000, .peak = 1000};

    boot();
    chan(&c, CODEPLUG_MODE_DMR, 43000000);
    tune(&c);
    radio_transmit(true);
    passes(1);
    check(radio_is_transmitting() && state_is("tx_voice"), "DMR not transmitting");
    log_reset();
    check(!radio_ssb_test(&t), "a DMR transmission: the SSB test not refused");
    check(!has("trx_tx_baseband(1)") && !has("modem_fm_ram(1)"), "a DMR transmission: the FD6818 set up for SSB");
    radio_ssb_test(NULL);
    check(pins[PIN_MIC_MUT] == 0, "a DMR transmission, the SSB test off: the mic left to the modem");
    radio_transmit(false);
    passes(4);
}

// #484: from USB / LSB (received through the CPU, or after an SSB transmission) to a digital mode: the FD6818's DMR
// table written again each time, the mode's receiver started
static void ssb_to_digital(void)
{
    static const struct {
        uint8_t mode;
        const char *started;
    } modes[] = {{CODEPLUG_MODE_DMR, NULL},           {CODEPLUG_MODE_P25, "p25_start"},
                 {CODEPLUG_MODE_NXDN, "nxdn_start"},  {CODEPLUG_MODE_M17, "m17_start"},
                 {CODEPLUG_MODE_YSF, "ysf_start"},    {CODEPLUG_MODE_DSTAR, "dstar_start"}};
    codeplug_channel_t c;

    boot();
    ssb_rx_wanted = true;
    ssb_tx_enabled = 1;
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        for (int sent = 0; sent < 2; sent++) {
            chan(&c, (i % 2) ? CODEPLUG_MODE_LSB : CODEPLUG_MODE_USB, 14420000);
            tune(&c);
            if (sent) {
                radio_transmit(true);
                passes(1);
                check(ssb_tx_running(), "mode %d: SSB not transmitting", modes[i].mode);
                radio_transmit(false);
                passes(1);
            }
            chan(&c, modes[i].mode, 43000000);
            tune(&c);
            check(has("trx_set_dmr"), "mode %d after SSB%s: the DMR table not written", modes[i].mode,
                  sent ? " transmitted" : "");
            check(!modes[i].started || has("%s", modes[i].started), "mode %d after SSB%s: its receiver not started",
                  modes[i].mode, sent ? " transmitted" : "");
            check(has("ssb_rx_stop"), "mode %d after SSB: the SSB receiver not stopped",
                  modes[i].mode);
        }
    }
    ssb_rx_wanted = false;
    ssb_tx_enabled = 0;
}

// #481: with SSB TX off (off at every start) the PTT does nothing on USB / LSB: the VOX stays off, as on AM
static void vox_ssb_off(void)
{
    codeplug_channel_t c;

    boot();
    ssb_tx_enabled = 0;
    for (int m = 0; m < 2; m++) {
        int presses = vox_presses;
        vox_channel(&c, FLAG4_VOX);
        c.mode = m ? CODEPLUG_MODE_LSB : CODEPLUG_MODE_USB;
        vox_adc = 4095;
        tune(&c);
        vox_samples(40, 4095);
        check(!vox_running() && vox_presses == presses, "%s, SSB TX off: the VOX off, not keyed: on %d, keyed %d",
              m ? "LSB" : "USB", vox_running(), vox_presses - presses);
        expect_no_tx("VOX on SSB with SSB TX off");
    }
}

/* YSF GPS (#483) */

// #483: our position in a YSF transmission only with the option on, the APRS beaconing on and the channel's APRS
// configuration; set before each transmission, from the three as they are then; never asked for the other modes
static void ysf_gps(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_YSF, 44600000);
    tune(&c);
    for (int k = 0; k < 8; k++) {
        bool option = k & 1, active = k & 2, config = k & 4;
        bool want = option && active && config;

        extra_bits = option ? EXTRA_OPTION_YSF_GPS : 0;
        aprs_active = active;
        aprs_has_config = config;
        log_reset();
        radio_transmit(true);
        passes(1);
        check(count_prefix("ysf_gps(") == 1, "option %d, beaconing %d, APRS on the channel %d: GPS set %d times",
              option, active, config, count_prefix("ysf_gps("));
        ORDER("YSF GPS", want ? "ysf_gps(1)" : "ysf_gps(0)", "ysf_transmit(1)");
        check(has(want ? "ysf_gps(1)" : "ysf_gps(0)"), "option %d, beaconing %d, APRS on the channel %d: GPS %s",
              option, active, config, want ? "off, expected on" : "on, expected off");
        radio_transmit(false);
        passes(2);
    }
    // the others: on for every reason, never asked
    extra_bits = EXTRA_OPTION_YSF_GPS;
    aprs_active = true;
    aprs_has_config = true;
    static const uint8_t others[] = {CODEPLUG_MODE_FM, CODEPLUG_MODE_DMR, CODEPLUG_MODE_P25, CODEPLUG_MODE_NXDN,
                                     CODEPLUG_MODE_M17, CODEPLUG_MODE_DSTAR};
    for (size_t m = 0; m < sizeof(others) / sizeof(others[0]); m++) {
        chan(&c, others[m], 44600000);
        tune(&c);
        log_reset();
        radio_transmit(true);
        passes(1);
        check(radio_is_transmitting(), "mode %d: not transmitting", others[m]);
        check(count_prefix("ysf_gps(") == 0, "mode %d: YSF's GPS asked", others[m]);
        radio_transmit(false);
        passes(4);
    }
    extra_bits = 0;
    aprs_active = false;
    aprs_has_config = false;
}

// #394: the PTT with the APRS receiver running and the speaker on (squelch 1): the amplifier off first and silent
// (APRS_AMP_STOP_MS, 20 ms) before the recording stops and the audio switch goes high, then the transmission
static void fm_tx_aprs_amp(void)
{
    codeplug_channel_t c;

    boot();
    chan(&c, CODEPLUG_MODE_FM, 14439000);
    c.sql = 1; // the speaker always on
    air_noise = 255;
    tune(&c);
    radio_aprs_receive(RADIO_APRS_RX_CABLE, true);
    passes(2);
    check(rs.aprs_running && pins[PIN_AUDIO_AMP] == 1, "the APRS receiver %d, the speaker %d before the PTT",
          rs.aprs_running, pins[PIN_AUDIO_AMP]);
    log_reset();
    radio_transmit(true);
    passes(1);
    ORDER("PTT with the APRS receiver", "gpio(35,0)", "delay(20)", "aprs_radio_stop", "gpio(2f,1)", "delay(10)",
          "trx_set_frequency(14439000,0)", "trx_transmit(0)");
    check(count("gpio(35,1)") == 0, "the speaker's amplifier on again %d times at the PTT", count("gpio(35,1)"));
    check(radio_is_transmitting() && !rs.aprs_running, "not transmitting, or the APRS receiver kept");
    log_reset();
    radio_transmit(false);
    passes(2);
    check(rs.aprs_running, "the APRS receiver not back after the transmission");
    ORDER("back with the APRS receiver", "aprs_radio_start(1)", "gpio(2f,0)");
    radio_aprs_receive(RADIO_APRS_RX_CABLE, false);
    passes(1);
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*run)(void);
    } scenarios[] = {
        {"power", power},     {"fm_tx", fm_tx},     {"fm_tones", fm_tones},     {"mdc", mdc},
        {"signal", tx_tones_asked},   {"dmr_tx", dmr_tx},   {"digital_tx", digital_tx}, {"refused", refused},
        {"beacon", beacon},   {"data", data},       {"vox_keying", vox_keying}, {"vox_off", vox_off},
        {"vox_holds", vox_holds}, {"vox_release_refused", vox_release_refused},
        {"vox_release_ptt_held", vox_release_ptt_held}, {"vox_late_start", vox_late_start},
        {"ssb_tx", ssb_tx}, {"ssb_tx_cpu", ssb_tx_cpu}, {"ssb_test", ssb_test}, {"ssb_test_dmr", ssb_test_dmr},
        {"ssb_to_digital", ssb_to_digital}, {"fm_tx_aprs_amp", fm_tx_aprs_amp}, {"vox_ssb_off", vox_ssb_off}, {"ysf_gps", ysf_gps},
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
