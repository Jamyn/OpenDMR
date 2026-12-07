/*
 * DMR call handling above the HR_C7000 engine, on the PC: src/dmr/dmr.c (the channel set up, the TG / private call
 * filter, the call's LC to the last heard list, the talker alias, GPS, the receive beeps, the interrupt routing, the
 * transmit and data requests) and src/dmr/dmr_compat.c (the engine's view of the channel, timers, LEDs, audio amp).
 *
 * Both are built by tests/dmr_call/dmr_unit.c and dmr_compat_unit.c, which make the modem registers they write (fixed
 * addresses) variables of this file (regs.h) and RAM_CODE (an ELF section) nothing. The engine (hr_c7000.c) and the
 * services around it are fakes below. tests/dmr_call/hal.h stands in for src/hal/hal.h. argv[1]: the scenario.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hw.h"
#include "dmr_compat.h"
#include "hr_c7000.h"
#include "dmr.h"
#include "aprs_dmr.h"
#include "dmr_ids.h"
#include "dmr_soft.h"
#include "factory_cal.h"
#include "last_heard.h"
#include "leds.h"
#include "modem.h"
#include "p25_phy.h"
#include "radio.h"
#include "radio_hooks.h"
#include "sound.h"
#include "systime.h"
#include "ui.h"
#include "regs.h"

#define FLCO_GROUP   0 // ETSI TS 102 361-2 7.1.1: group voice channel user
#define FLCO_PRIVATE 3 // unit to unit voice channel user

volatile uint32_t reg_local_cc, reg_interp_clear, reg_sys_list, reg_sys_clear;
volatile uint8_t reg_gcr_dacl;
static int sys_clears;

volatile uint32_t *sys_list_ptr(void)
{
    if (reg_sys_clear) {
        sys_clears++;
    }
    reg_sys_list &= ~reg_sys_clear;
    reg_sys_clear = 0;
    return &reg_sys_list;
}

/* Checks */

static int failures;

static void __attribute__((format(printf, 3, 4))) check(bool ok, int line, const char *fmt, ...)
{
    va_list ap;

    if (ok) {
        return;
    }
    printf("FAIL "); // the check's own words first, the line last: a known fault names its checks by their words
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf(": line %d\n", line);
    failures++;
}
#define CHECK(c, ...) check((c), __LINE__, __VA_ARGS__)

/* The engine's calls, in order */

static char hlog[1024];

static void logc(const char *what)
{
    size_t n = strlen(hlog);

    snprintf(hlog + n, sizeof(hlog) - n, "%s%s", n ? "," : "", what);
}

static void log_expect(int line, const char *want)
{
    check(strcmp(hlog, want) == 0, line, "engine calls \"%s\", expected \"%s\"", hlog, want);
    hlog[0] = '\0';
}

/* The RTOS and the board */

int test_irq_depth;
static int crit_depth;
static uint32_t now_ms;
static uint32_t last_delay_us, last_delay_ms, last_task_delay;

void vPortEnterCritical(void)
{
    crit_depth++;
}
void vPortExitCritical(void)
{
    crit_depth--;
}
void vTaskDelay(const TickType_t ticks)
{
    last_task_delay = (uint32_t)ticks;
}
uint32_t systime_get_ms(void)
{
    return now_ms;
}
void delay_us(uint32_t us)
{
    last_delay_us = us;
}
void delay_ms(uint32_t ms)
{
    last_delay_ms = ms;
}

static irq_handler_t handlers[64];
void irq_register(int irq, irq_handler_t handler)
{
    if ((irq >= 0) && (irq < 64)) {
        handlers[irq] = handler;
    }
}

static bool led_green_on, led_red_on;
void leds_green(bool on)
{
    led_green_on = on;
}
void leds_red(bool on)
{
    led_red_on = on;
}

static bool cal_valid;
static uint8_t cal_osc;
static uint16_t cal_rx_adjust, cal_mod_bias;
void modem_set_frequency_calibration(bool valid, uint8_t osc_tune, uint16_t rx_adjust, uint16_t mod_bias)
{
    cal_valid = valid, cal_osc = osc_tune, cal_rx_adjust = rx_adjust, cal_mod_bias = mod_bias;
}
const factory_cal_t *factory_cal_get(void)
{
    static factory_cal_t cal;

    cal.valid = true;
    cal.osc_tune = 0x5A;
    cal.rx_adjust = 0x1234;
    return &cal;
}
uint16_t factory_cal_mod_bias(uint32_t frequency)
{
    return (uint16_t)(frequency / 10000); // 438.500 MHz: 4385
}
#define RX_DAC_GAIN 0x2A
uint8_t factory_cal_rx_dac_gain(void)
{
    return RX_DAC_GAIN;
}

/* The radio service */

static bool audio_on;
static int audio_offs;
static bool burst_on;
static uint8_t signal_raw = 0, noise = 0;
static bool scanning;
void radio_dmr_audio(bool on)
{
    audio_on = on;
    if (!on) {
        audio_offs++;
    }
}
void radio_dmr_burst(bool on)
{
    burst_on = on;
}
void radio_dmr_rx_on(void)
{
    logc("RfRx");
}
void radio_dmr_tx_on(void)
{
    logc("RfTx");
}
uint8_t radio_noise(void)
{
    return noise;
}
uint8_t radio_signal_raw(void)
{
    return signal_raw;
}
bool radio_is_scanning(void)
{
    return scanning;
}

/* Sounds, the UI */

const int16_t SOUND_RX_BEGIN[1], SOUND_RX_END[1], SOUND_RX_TALKER_BEGIN[1], SOUND_RX_TALKER_END[1];
static const int16_t *sounds[16];
static int n_sounds;
static bool playing;
static int n_posts, bad_posts;

void sound_play(const int16_t *melody)
{
    if (n_sounds < 16) {
        sounds[n_sounds] = melody;
    }
    n_sounds++;
}
bool sound_is_playing(void)
{
    return playing;
}
bool ui_post(const ui_event_t *ev)
{
    n_posts++;
    if ((ev->type != UI_EVENT_DATA) || (ev->what != UI_DATA_SIGNAL)) {
        bad_posts++;
    }
    return true;
}
void dmr_sound_init(void)
{
    logc("SoundInit");
}

static const char *sound_name(const int16_t *s)
{
    return (s == SOUND_RX_BEGIN) ? "begin" : (s == SOUND_RX_END) ? "end" : (s == SOUND_RX_TALKER_BEGIN) ? "talker-begin"
         : (s == SOUND_RX_TALKER_END) ? "talker-end" : "?";
}

// the sounds played since the last call, "begin,talker-begin" ...
static void sounds_expect(int line, const char *want)
{
    char got[128] = "";

    for (int i = 0; (i < n_sounds) && (i < 16); i++) {
        size_t n = strlen(got);
        snprintf(got + n, sizeof(got) - n, "%s%s", i ? "," : "", sound_name(sounds[i]));
    }
    check(strcmp(got, want) == 0, line, "sounds \"%s\", expected \"%s\"", got, want);
    n_sounds = 0;
}

/* The last heard list and the DMR IDs */

static int n_lh_add, n_lh_alias, n_lh_location, n_lookups;
static uint32_t lh_id, lh_tg, lh_alias_id, lh_location_id;
static uint8_t lh_ts;
static char lh_text[64], lh_alias[64];
static bool lh_text_null;
static int32_t lh_lat, lh_lon;
static uint32_t unknown_caller = 0xFFFFFFFF;

// Last heard's entries, by ID only: last_heard_set_location() changes a sender already there (true) and nothing else
static uint32_t lh_ids[16];
static int n_lh_ids;
static bool lh_known(uint32_t id)
{
    for (int i = 0; i < n_lh_ids; i++) {
        if (lh_ids[i] == id) {
            return true;
        }
    }
    return false;
}

void last_heard_add(uint32_t id, uint32_t tg_or_pc, uint8_t timeslot, const char *text)
{
    if (!lh_known(id) && (n_lh_ids < 16)) {
        lh_ids[n_lh_ids++] = id;
    }
    n_lh_add++;
    lh_id = id, lh_tg = tg_or_pc, lh_ts = timeslot;
    lh_text_null = (text == NULL);
    snprintf(lh_text, sizeof(lh_text), "%s", text ? text : "");
}
void last_heard_set_talker_alias(uint32_t id, const char *alias)
{
    n_lh_alias++;
    lh_alias_id = id;
    snprintf(lh_alias, sizeof(lh_alias), "%s", alias);
}
bool last_heard_set_location(uint32_t id, int32_t latitude_e5, int32_t longitude_e5)
{
    n_lh_location++;
    lh_location_id = id, lh_lat = latitude_e5, lh_lon = longitude_e5;
    return lh_known(id);
}
void dmr_ids_caller_text(uint32_t id, char *text, size_t size)
{
    n_lookups++;
    if (id == unknown_caller) {
        text[0] = '\0';
    } else {
        snprintf(text, size, "CALLER%lu", (unsigned long)id);
    }
}

/* The P25 physical layer */

static bool p25_active, p25_tx_active;
static int n_p25_sys, n_p25_rx_slot, n_p25_tx;
bool p25_phy_active(void)
{
    return p25_active;
}
void p25_phy_isr(void)
{
    n_p25_sys++;
}
void p25_phy_rx_slot_isr(void)
{
    n_p25_rx_slot++;
}
bool p25_phy_tx_active(void)
{
    return p25_tx_active;
}
void p25_phy_tx_isr(void)
{
    n_p25_tx++;
}

/* APRS and the software receiver */

static bool aprs_ok;
static uint8_t aprs_count;
static int n_aprs_builds;
static int32_t aprs_lat, aprs_lon;
static uint16_t aprs_speed, aprs_course;
static uint32_t aprs_dst, aprs_src;
bool aprs_dmr_build_position(int32_t latitude_e7, int32_t longitude_e7, uint16_t speed_knots, uint16_t course,
                             uint32_t destination, uint32_t source, aprs_dmr_tx_t *tx)
{
    n_aprs_builds++;
    aprs_lat = latitude_e7, aprs_lon = longitude_e7, aprs_speed = speed_knots, aprs_course = course;
    aprs_dst = destination, aprs_src = source;
    memset(tx, 0, sizeof(*tx));
    tx->count = aprs_count;
    for (int i = 0; i < aprs_count; i++) {
        tx->burst[i].type = DMR_DATA_RATE_12;
        tx->burst[i].length = 12;
        tx->burst[i].payload[0] = (uint8_t)i;
    }
    return aprs_ok;
}

static bool soft_running, soft_sync, soft_busy, soft_tx, soft_send, soft_data_busy, soft_data_failed;
static int n_soft_ptt, n_soft_sends;
static bool soft_ptt_on;
volatile bool dmr_soft_wake_failed;
bool dmr_soft_running(void)
{
    return soft_running;
}
void dmr_soft_ptt(bool on)
{
    n_soft_ptt++;
    soft_ptt_on = on;
}
bool dmr_soft_has_sync(void)
{
    return soft_sync;
}
bool dmr_soft_busy(void)
{
    return soft_busy;
}
bool dmr_soft_transmitting(void)
{
    return soft_tx;
}
bool dmr_soft_send_data(const dmr_data_tx_t *tx)
{
    (void)tx;
    n_soft_sends++;
    return soft_send;
}
bool dmr_soft_data_busy(void)
{
    return soft_data_busy;
}
bool dmr_soft_data_failed(void)
{
    return soft_data_failed;
}
void dmr_soft_data_cancel(void)
{
    logc("SoftCancel");
}

/* The engine (hr_c7000.c) */

volatile int slotState = DMR_STATE_IDLE;
volatile uint8_t DMR_frame_buffer[DMR_FRAME_BUFFER_SIZE];
volatile bool updateLastHeard;
volatile int dmrMonitorCapturedTS = -1;

static bool in_irq, engine_sync, engine_send_ok, engine_done = true, engine_failed;
static int waking = WAKING_MODE_NONE;
static int n_sys, n_slot, n_tx, n_rf, not_in_irq;
static int slot_next = -1; // the timeslot handler's next slotState (-1: unchanged)
static uint32_t rx_tg_or_pc;
static uint32_t ta_lat, ta_lon;
static int n_ta_location, n_sends;
static uint8_t sent_types[DMR_DATA_BURSTS_MAX], sent_lengths[DMR_DATA_BURSTS_MAX], sent_count;
static uint8_t sent_payloads[DMR_DATA_BURSTS_MAX][12];

void hrc7000SetInIRQHandler(bool in)
{
    in_irq = in;
}
void hrc7000SysInterruptHandler(void)
{
    n_sys++;
    not_in_irq += !in_irq;
}
void hrc7000TimeslotInterruptHandler(void)
{
    n_slot++;
    not_in_irq += !in_irq;
    if (slot_next >= 0) {
        slotState = slot_next;
    }
}
void hrc7000TxInterruptHandler(void)
{
    n_tx++;
    not_in_irq += !in_irq;
}
void hrc7000RfRxInterruptHandler(void)
{
    n_rf++;
    not_in_irq += !in_irq;
}
void HRC7000InitInterrupts(void)
{
    logc("InitInterrupts");
}
void HRC7000InitTask(void)
{
    logc("InitTask");
}
void HRC7000SetDMRModemCalibration(void)
{
    logc("ModemCal");
}
void HRC7000TerminateDigital(void)
{
    logc("Terminate");
}
void HRC7000ClearColorCodeSynchronisation(void)
{
    logc("ClearCC");
}
void HRC7000UpdateRepeaterMode(void) // the engine reads the mode dmr_compat_set_channel() left
{
    logc((currentRadioDevice->trxDMRModeRx == DMR_MODE_DMO) ? "Repeater(DMO)" : "Repeater(RMO)");
}
void HRC7000InitDigital(void)
{
    logc((test_irq_depth > 0) ? "InitDigital" : "InitDigital(interrupts on)");
}
void HRC7000ClearIsWakingState(void)
{
    logc("ClearWaking");
}
void HRC7000SetTalkerAliasLocation(uint32_t lat, uint32_t lon)
{
    n_ta_location++;
    ta_lat = lat, ta_lon = lon;
}
bool HRC7000HasGotSync(void)
{
    return engine_sync;
}
int HRC7000GetIsWakingState(void)
{
    return waking;
}
uint32_t HRC7000GetReceivedTgOrPcId(void)
{
    return rx_tg_or_pc;
}
bool HRC7000SendDataBursts(const uint8_t *types, const uint8_t *lengths, const uint8_t (*payloads)[12], uint8_t count)
{
    n_sends++;
    sent_count = count;
    memcpy(sent_types, types, count);
    memcpy(sent_lengths, lengths, count);
    memcpy(sent_payloads, payloads, (size_t)count * 12);
    return engine_send_ok;
}
bool HRC7000DataBurstsDone(void)
{
    return engine_done;
}
bool HRC7000DataBurstsFailed(void)
{
    return engine_failed;
}
void HRC7000AbortDataBursts(void)
{
    logc("Abort");
}

/* The settings and the codeplug: contacts 1 .. 63, RX group lists 1 .. 8 */

settings_t settings;
#define RADIO_ID 2345678u

static codeplug_contact_t contacts[64];
static codeplug_rx_group_t groups[9];

uint32_t codeplug_get_dmr_id(void)
{
    return RADIO_ID;
}
bool codeplug_get_contact(int index, codeplug_contact_t *contact)
{
    if ((index < 1) || (index >= 64) || (contacts[index].call_type == 0xFF)) {
        return false;
    }
    *contact = contacts[index];
    return true;
}
int codeplug_contact_find(uint32_t id, int call_type, int timeslot)
{
    (void)timeslot;
    for (int i = 1; i < 64; i++) {
        if ((contacts[i].call_type == call_type) && (contacts[i].id == id)) {
            return i;
        }
    }
    return 0;
}
bool codeplug_get_rx_group(int number, codeplug_rx_group_t *group)
{
    if ((number < 1) || (number > 8) || (groups[number].contact_count == 0)) {
        return false;
    }
    *group = groups[number];
    return true;
}

static void contact(int index, uint32_t id, uint8_t call_type)
{
    contacts[index].id = id;
    contacts[index].call_type = call_type;
    contacts[index].index = index;
}

static void setup(void)
{
    for (int i = 0; i < 64; i++) {
        contacts[i].call_type = 0xFF; // free
    }
    settings.location_lat = SETTINGS_UNITIALISED_LOCATION_LAT;
    settings.beep_options = 0x04 | 0x08 | 0x10; // carrier, talker, talker begin
    settings.audio_prompt_mode = SOUND_PROMPT_BEEP;
}

/* Channels and LCs */

#define SIMPLEX  43850000u // 438.500 MHz in 10 Hz
#define RPT_RX   43850000u
#define RPT_TX   44350000u
#define CALLER   3021234u
#define CALLER2  3109999u
#define TG       91u

static codeplug_channel_t chan(uint32_t rx, uint32_t tx, uint8_t mode, uint8_t colour, int timeslot)
{
    codeplug_channel_t c;

    memset(&c, 0, sizeof(c));
    c.rx_freq = rx;
    c.tx_freq = tx;
    c.mode = mode;
    c.tx_colour = colour;
    if (timeslot == 2) {
        c.flag2 |= 0x40;
    }
    return c;
}

// A voice LC (ETSI TS 102 361-2 7.1.1.1): FLCO, FID, service options, destination (3 octets), source (3 octets)
static void voice_lc(uint8_t lc[9], uint8_t flco, uint32_t destination, uint32_t source)
{
    lc[0] = flco;
    lc[1] = 0;
    lc[2] = 0;
    lc[3] = (uint8_t)(destination >> 16), lc[4] = (uint8_t)(destination >> 8), lc[5] = (uint8_t)destination;
    lc[6] = (uint8_t)(source >> 16), lc[7] = (uint8_t)(source >> 8), lc[8] = (uint8_t)source;
}

static void heard(uint8_t flco, uint32_t destination, uint32_t source, uint8_t timeslot)
{
    uint8_t lc[9];

    voice_lc(lc, flco, destination, source);
    dmr_lc_heard(lc, timeslot);
}

/* The scenarios */

// The channel the engine sees: mode, DMO / RMO, colour code (and the modem's register), timeslot, the DMR ID sent
static void scenario_channel(void)
{
    codeplug_channel_t c = chan(SIMPLEX, SIMPLEX, CODEPLUG_MODE_DMR, 3, 1);

    dmr_compat_set_channel(&c);
    CHECK(trxGetMode() == RADIO_MODE_DIGITAL, "DMR channel: mode %d", trxGetMode());
    CHECK(currentRadioDevice->trxDMRModeRx == DMR_MODE_DMO && currentRadioDevice->trxDMRModeTx == DMR_MODE_DMO,
          "simplex: direct mode expected");
    CHECK(trxGetDMRColourCode() == 3 && reg_local_cc == 3, "colour code %u, modem %lu, expected 3",
          trxGetDMRColourCode(), (unsigned long)reg_local_cc);
    CHECK(trxGetDMRTimeSlot() == 0, "TS1 expected, got index %d", trxGetDMRTimeSlot());
    CHECK(trxGetFrequency() == SIMPLEX, "frequency %lu", (unsigned long)trxGetFrequency());
    CHECK(!trxGetBandwidthIs25kHz() && !currentRadioDevice->currentBandWidthIs25kHz, "DMR is 12.5 kHz");
    CHECK(trxDMRID == RADIO_ID, "no own ID: the radio's expected, got %lu", (unsigned long)trxDMRID);

    // the caller's copy changed afterwards: the engine's channel stays
    c.rx_freq = 0;
    CHECK(currentChannelData->rx_freq == SIMPLEX, "the channel is a copy");

    c = chan(RPT_RX, RPT_TX, CODEPLUG_MODE_DMR, 15, 2);
    dmr_compat_set_channel(&c);
    CHECK(currentRadioDevice->trxDMRModeRx == DMR_MODE_RMO && currentRadioDevice->trxDMRModeTx == DMR_MODE_RMO,
          "Rx != Tx: repeater mode expected");
    CHECK(trxGetDMRColourCode() == 15 && reg_local_cc == 15, "colour code 15 expected");
    CHECK(trxGetDMRTimeSlot() == 1, "TS2 expected");
    CHECK(codeplugChannelGetFlag(currentChannelData, CHANNEL_FLAG_FORCE_DMO) == 0, "not forced DMO");

    c.libre_dmr_flag1 |= 0x04; // force DMO on a repeater pair
    dmr_compat_set_channel(&c);
    CHECK(currentRadioDevice->trxDMRModeRx == DMR_MODE_DMO, "forced DMO: direct mode expected");
    CHECK(codeplugChannelGetFlag(currentChannelData, CHANNEL_FLAG_FORCE_DMO) == 1, "forced DMO flag");

    // a VFO used in P25 keeps its NAC 0x293 in the byte: colour code 3 (codeplug.h codeplug_colour_code())
    c = chan(SIMPLEX, SIMPLEX, CODEPLUG_MODE_DMR, 0x93, 1);
    dmr_compat_set_channel(&c);
    CHECK(trxGetDMRColourCode() == 3 && reg_local_cc == 3, "tx_colour 0x93: colour code 3 expected, got %u",
          trxGetDMRColourCode());
    trxSetDMRColourCode(0x1C);
    CHECK(trxGetDMRColourCode() == 12 && reg_local_cc == 12, "trxSetDMRColourCode() keeps 4 bits");

    c = chan(SIMPLEX, SIMPLEX, CODEPLUG_MODE_P25, 0, 1);
    dmr_compat_set_channel(&c);
    CHECK(trxGetMode() == RADIO_MODE_DIGITAL, "P25: the modem set up for 4FSK (digital)");
    c = chan(SIMPLEX, SIMPLEX, CODEPLUG_MODE_FM, 0, 1);
    dmr_compat_set_channel(&c);
    CHECK(trxGetMode() == RADIO_MODE_ANALOG, "FM: analog");
    c = chan(SIMPLEX, SIMPLEX, CODEPLUG_MODE_AM, 0, 1);
    dmr_compat_set_channel(&c);
    CHECK(trxGetMode() == RADIO_MODE_ANALOG, "AM: analog");

    // the channel's own DMR ID (#194), else the radio's
    c = chan(SIMPLEX, SIMPLEX, CODEPLUG_MODE_DMR, 1, 1);
    c.libre_dmr_flag1 = CODEPLUG_FLAG1_OPTIONAL_DMR_ID;
    c.rx_signaling = 0x2F, c.arts_interval = 0x4D, c.encrypt = 0x32; // 3100978
    dmr_compat_set_channel(&c);
    CHECK(trxDMRID == 0x2F4D32, "own ID 3100978 expected, got %lu", (unsigned long)trxDMRID);
    c.rx_signaling = c.arts_interval = c.encrypt = 0; // flag set but no ID
    dmr_compat_set_channel(&c);
    CHECK(trxDMRID == RADIO_ID, "own ID 0: the radio's expected, got %lu", (unsigned long)trxDMRID);
}

// The RX group list of the channel: its contacts' IDs, a missing contact skipped, 32 at most, and the filter by it
static void scenario_rx_group(void)
{
    codeplug_channel_t c = chan(SIMPLEX, SIMPLEX, CODEPLUG_MODE_DMR, 1, 1);

    contact(1, TG, CODEPLUG_CALL_GROUP);
    contact(2, 3100, CODEPLUG_CALL_GROUP);
    contact(3, CALLER, CODEPLUG_CALL_PRIVATE);
    contact(5, 9, CODEPLUG_CALL_GROUP);
    groups[4].contacts[0] = 1, groups[4].contacts[1] = 2, groups[4].contacts[2] = 7, groups[4].contacts[3] = 5;
    groups[4].contact_count = 4; // contact 7 doesn't exist
    c.rx_group_list = 4;
    dmr_compat_set_channel(&c);
    CHECK(currentRxGroupData.NOT_IN_CODEPLUG_numTGsInGroup == 3, "3 TGs expected, got %d",
          currentRxGroupData.NOT_IN_CODEPLUG_numTGsInGroup);
    CHECK(currentRxGroupData.NOT_IN_CODEPLUG_contactsTG[0] == TG &&
          currentRxGroupData.NOT_IN_CODEPLUG_contactsTG[1] == 3100 &&
          currentRxGroupData.NOT_IN_CODEPLUG_contactsTG[2] == 9, "the RX group's TGs 91, 3100, 9");

    settings.dmr_destination_filter = DMR_DESTINATION_FILTER_RXG;
    dmr_set_tx_id(777); // the TG selected, not in the group
    CHECK(dmr_tg_filter(TG, CALLER) && dmr_tg_filter(3100, CALLER) && dmr_tg_filter(9, CALLER),
          "RX group filter: the listed TGs heard");
    CHECK(!dmr_tg_filter(92, CALLER) && !dmr_tg_filter(310, CALLER), "RX group filter: other TGs not heard");
    CHECK(dmr_tg_filter(777, CALLER), "RX group filter: the selected TG heard too");
    CHECK(dmr_tg_filter(ALL_CALL_VALUE, CALLER), "all call always heard");

    c.rx_group_list = 0; // none: the last channel's list not kept
    dmr_compat_set_channel(&c);
    CHECK(currentRxGroupData.NOT_IN_CODEPLUG_numTGsInGroup == 0, "no RX group list: no TGs");
    CHECK(!dmr_tg_filter(TG, CALLER) && dmr_tg_filter(777, CALLER), "no list: only the selected TG");

    c.rx_group_list = 6; // not in the codeplug
    dmr_compat_set_channel(&c);
    CHECK(currentRxGroupData.NOT_IN_CODEPLUG_numTGsInGroup == 0, "a missing RX group list: no TGs");

    for (int i = 0; i < 40; i++) {
        contact(10 + i, 5000u + (uint32_t)i, CODEPLUG_CALL_GROUP);
    }
    for (int i = 0; i < CODEPLUG_RX_GROUP_CONTACTS; i++) {
        groups[8].contacts[i] = (uint16_t)(10 + i);
    }
    groups[8].contact_count = 40; // more than a list holds (a damaged codeplug)
    c.rx_group_list = 8;
    dmr_compat_set_channel(&c);
    CHECK(currentRxGroupData.NOT_IN_CODEPLUG_numTGsInGroup == 32, "32 TGs at most, got %d",
          currentRxGroupData.NOT_IN_CODEPLUG_numTGsInGroup);
    CHECK(dmr_tg_filter(5031, CALLER) && !dmr_tg_filter(5032, CALLER), "the 32nd TG heard, no 33rd");
}

// The destination filter settings: none (everything), TG, digital contacts, private calls
static void scenario_filter(void)
{
    uint32_t pc_to_me = (PC_CALL_FLAG << 24) | RADIO_ID;
    uint32_t pc_to_other = (PC_CALL_FLAG << 24) | 1234567u;

    contact(3, CALLER, CODEPLUG_CALL_PRIVATE);
    contact(4, CALLER2, CODEPLUG_CALL_GROUP); // a TG with that number: not a digital contact
    dmr_set_own_id(RADIO_ID);
    dmr_set_tx_id(TG);
    CHECK(trxDMRID == RADIO_ID && trxTalkGroupOrPcId == TG, "dmr_set_own_id() / dmr_set_tx_id()");

    settings.dmr_destination_filter = DMR_DESTINATION_FILTER_NONE;
    CHECK(dmr_tg_filter(TG, CALLER) && dmr_tg_filter(3100, CALLER) && dmr_tg_filter(ALL_CALL_VALUE, CALLER),
          "no filter: every TG heard");

    settings.dmr_destination_filter = DMR_DESTINATION_FILTER_TG;
    CHECK(dmr_tg_filter(TG, CALLER), "TG filter: the selected TG heard");
    CHECK(!dmr_tg_filter(3100, CALLER), "TG filter: another TG not heard");
    CHECK(dmr_tg_filter(ALL_CALL_VALUE, CALLER), "TG filter: all call heard");

    settings.dmr_destination_filter = DMR_DESTINATION_FILTER_DC;
    CHECK(dmr_tg_filter(3100, CALLER), "contact filter: a caller in the contacts heard");
    CHECK(!dmr_tg_filter(3100, CALLER2), "contact filter: a caller only a TG's number not heard");
    CHECK(!dmr_tg_filter(3100, 1111111), "contact filter: an unknown caller not heard");
    CHECK(dmr_tg_filter(ALL_CALL_VALUE, 1111111), "contact filter: all call heard");

    settings.dmr_destination_filter = 9; // not a setting
    CHECK(dmr_tg_filter(3100, 1111111), "an unknown filter setting filters nothing");

    // private calls
    settings.private_calls = ALLOW_PRIVATE_CALLS_OFF;
    settings.dmr_destination_filter = DMR_DESTINATION_FILTER_NONE;
    CHECK(!dmr_tg_filter(pc_to_me, CALLER), "private calls off: a private call to this radio not heard");
    settings.private_calls = ALLOW_PRIVATE_CALLS_ON;
    CHECK(dmr_tg_filter(pc_to_me, CALLER), "private calls on, no filter: a private call to this radio heard");
    CHECK(dmr_tg_filter(pc_to_other, CALLER), "private calls on, no filter: any private call heard");
    settings.dmr_destination_filter = DMR_DESTINATION_FILTER_TG;
    CHECK(dmr_tg_filter(pc_to_me, CALLER), "private calls on, TG filter: a private call to this radio heard");
    CHECK(!dmr_tg_filter(pc_to_other, CALLER), "TG filter: a private call to another radio not heard");

    settings.private_calls = ALLOW_PRIVATE_CALLS_OFF;
    dmr_set_tx_id((PC_CALL_FLAG << 24) | CALLER); // in a private call: its answer heard
    CHECK(dmr_tg_filter(pc_to_me, CALLER), "private calls off, in a private call: the answer heard");

    settingsUsbMode = USB_MODE_HOTSPOT; // the hotspot passes the network's private calls on
    dmr_set_tx_id(TG);
    settings.dmr_destination_filter = DMR_DESTINATION_FILTER_NONE;
    CHECK(dmr_tg_filter(pc_to_other, CALLER), "hotspot mode: private calls not refused by the setting");
    settingsUsbMode = USB_MODE_CPS;
}

// dmr_enter() / dmr_channel() / dmr_leave(): the engine's order, the receive gain, interrupts off around its restart
static void scenario_enter_leave(void)
{
    codeplug_channel_t rpt = chan(RPT_RX, RPT_TX, CODEPLUG_MODE_DMR, 2, 2);
    codeplug_channel_t simplex = chan(SIMPLEX, SIMPLEX, CODEPLUG_MODE_DMR, 1, 1);
    static const int irqs[] = {61 - 32, 62 - 32, 63 - 32, 64 - 32, 65 - 32};

    dmr_init();
    log_expect(__LINE__, "InitInterrupts,SoundInit");
    for (int i = 0; i < 5; i++) {
        CHECK(handlers[irqs[i]] != NULL, "vector %d has no handler", irqs[i] + 32);
    }
    dmr_start();
    log_expect(__LINE__, "InitTask");

    uiDataGlobal.displayQSOState = QSO_DISPLAY_CALLER_DATA;
    dmr_enter(&rpt);
    log_expect(__LINE__, "ModemCal,ClearCC,Repeater(RMO),InitDigital");
    CHECK(reg_gcr_dacl == RX_DAC_GAIN, "receive DAC gain %u, expected the factory's", reg_gcr_dacl);
    CHECK(uiDataGlobal.displayQSOState == QSO_DISPLAY_DEFAULT_SCREEN, "the call shown ends on a channel change");
    CHECK(trxGetMode() == RADIO_MODE_DIGITAL && trxGetDMRColourCode() == 2 && trxGetDMRTimeSlot() == 1,
          "the repeater channel set up");
    CHECK(test_irq_depth == 0, "interrupts back on");

    dmr_retune();
    log_expect(__LINE__, "Terminate");
    dmr_channel(&simplex);
    log_expect(__LINE__, "ClearCC,Repeater(DMO),InitDigital");
    CHECK(trxGetDMRColourCode() == 1, "the simplex channel's colour code");

    uiDataGlobal.displayQSOState = QSO_DISPLAY_CALLER_DATA;
    dmr_leave();
    log_expect(__LINE__, "Terminate,Repeater(DMO)");
    CHECK(trxGetMode() == RADIO_MODE_ANALOG, "after dmr_leave(): analog");
    CHECK(uiDataGlobal.displayQSOState == QSO_DISPLAY_DEFAULT_SCREEN, "the call shown ends on leaving DMR");

    dmr_modem_calibration();
    log_expect(__LINE__, "ModemCal");
    dmr_engine_resume();
    log_expect(__LINE__, "InitDigital");
    CHECK(test_irq_depth == 0, "interrupts back on");
}

// The PTT: the engine (with the talker alias location if set) or the software receiver; transmitting, sync, busy
static void scenario_transmit(void)
{
    dmr_transmit(true);
    log_expect(__LINE__, "ClearWaking");
    CHECK(trxTransmissionEnabled && n_ta_location == 0, "PTT: the engine transmits, no location set");
    CHECK(dmr_engine_transmitting() && dmr_is_transmitting(), "transmitting");
    dmr_transmit(false);
    log_expect(__LINE__, "ClearWaking");
    CHECK(!trxTransmissionEnabled && !dmr_is_transmitting(), "PTT released: not transmitting");
    trxIsTransmitting = true; // the engine still ending its transmission
    CHECK(dmr_is_transmitting(), "still ending: transmitting");
    trxIsTransmitting = false;

    settings.location_lat = (45u << 23) | 50000u; // 45.5 N
    settings.location_lon = 0x80000000u | (75u << 23) | 75000u; // 75.75 W
    dmr_transmit(true);
    CHECK(n_ta_location == 1 && ta_lat == settings.location_lat && ta_lon == settings.location_lon,
          "PTT with a location: the engine sends it");
    dmr_transmit(false);
    CHECK(n_ta_location == 1, "no location on release");
    hlog[0] = '\0';

    soft_running = true;
    dmr_transmit(true);
    CHECK(n_soft_ptt == 1 && soft_ptt_on && !trxTransmissionEnabled, "software receiver: the PTT goes to it");
    CHECK(!dmr_is_transmitting(), "not yet transmitting");
    soft_tx = true;
    CHECK(dmr_is_transmitting(), "the software receiver transmitting");
    dmr_transmit(false);
    CHECK(n_soft_ptt == 2 && !soft_ptt_on, "software receiver: the release goes to it");
    soft_tx = false;

    // sync, busy: the software receiver's while it runs, else the engine's
    engine_sync = true, soft_sync = false;
    CHECK(!dmr_has_sync(), "software receiver: its sync");
    soft_running = false;
    CHECK(dmr_has_sync(), "the engine's sync");
    slotState = DMR_STATE_IDLE;
    CHECK(!dmr_channel_busy(), "engine idle: not busy");
    slotState = DMR_STATE_RX_1;
    CHECK(dmr_channel_busy(), "engine following a call: busy");
    soft_running = true;
    CHECK(!dmr_channel_busy(), "software receiver: its busy");
    soft_busy = true;
    CHECK(dmr_channel_busy(), "software receiver busy");
    soft_running = false;
    slotState = DMR_STATE_IDLE;

    CHECK(!dmr_repeater_failed(), "repeater not failed");
    waking = WAKING_MODE_FAILED;
    CHECK(dmr_repeater_failed(), "engine: the repeater didn't wake");
    waking = WAKING_MODE_AWAKEN;
    dmr_soft_wake_failed = true;
    CHECK(dmr_repeater_failed(), "software: the repeater didn't wake");
}

// Data: the engine takes 12 bursts at most, the software receiver's way first; APRS positions through it
static void scenario_data(void)
{
    static dmr_data_tx_t tx;

    tx.count = 3;
    for (int i = 0; i < 3; i++) {
        tx.burst[i].type = (uint8_t)(i ? DMR_DATA_RATE_12 : DMR_DATA_HEADER);
        tx.burst[i].length = (uint8_t)(i ? 12 : 10);
        for (int j = 0; j < 12; j++) {
            tx.burst[i].payload[j] = (uint8_t)((i * 16) + j);
        }
    }
    engine_send_ok = true;
    CHECK(dmr_data_send(&tx), "the engine takes 3 bursts");
    CHECK(n_soft_sends == 1 && n_sends == 1 && sent_count == 3, "the engine got them");
    CHECK(sent_types[0] == DMR_DATA_HEADER && sent_types[2] == DMR_DATA_RATE_12 && sent_lengths[0] == 10 &&
          sent_lengths[1] == 12, "burst types and lengths");
    CHECK(memcmp(sent_payloads[0], tx.burst[0].payload, 10) == 0 && memcmp(sent_payloads[2], tx.burst[2].payload, 12) == 0,
          "burst payloads");
    engine_send_ok = false;
    CHECK(!dmr_data_send(&tx), "the engine refused");

    tx.count = DMR_DATA_BURSTS_MAX + 1;
    CHECK(!dmr_data_send(&tx) && n_sends == 2, "13 bursts: too long for the engine");
    tx.count = DMR_DATA_BURSTS_MAX;
    engine_send_ok = true;
    CHECK(dmr_data_send(&tx) && n_sends == 3, "12 bursts: the engine takes them");
    soft_running = true;
    CHECK(!dmr_data_send(&tx) && n_sends == 3, "software receiver still sending: refused");
    soft_send = true;
    CHECK(dmr_data_send(&tx) && n_sends == 3, "software receiver sends it");
    soft_running = false, soft_send = false;

    engine_done = true;
    CHECK(!dmr_data_busy() && !dmr_aprs_busy(), "nothing queued");
    engine_done = false;
    CHECK(dmr_data_busy() && dmr_aprs_busy(), "the engine sending");
    engine_done = true, soft_data_busy = true;
    CHECK(dmr_data_busy(), "the software sending");
    CHECK(!dmr_data_failed() && !dmr_aprs_failed(), "not failed");
    engine_failed = true;
    CHECK(dmr_data_failed() && dmr_aprs_failed(), "the engine's failed");
    engine_failed = false, soft_data_failed = true;
    CHECK(dmr_data_failed(), "the software's failed");
    hlog[0] = '\0';
    dmr_data_cancel();
    log_expect(__LINE__, "SoftCancel,Abort");
    dmr_aprs_cancel();
    log_expect(__LINE__, "SoftCancel,Abort");

    aprs_ok = true, aprs_count = 5;
    CHECK(dmr_aprs_send_position(455000000, -757500000, 12, 270, 310999, CALLER), "APRS position sent");
    CHECK(aprs_lat == 455000000 && aprs_lon == -757500000 && aprs_speed == 12 && aprs_course == 270 &&
          aprs_dst == 310999 && aprs_src == CALLER, "the position's fields");
    CHECK(sent_count == 5 && sent_payloads[4][0] == 4, "its bursts to the engine");
    aprs_ok = false;
    CHECK(!dmr_aprs_send_position(0, 0, 0, 0, 1, CALLER) && n_sends == 4, "not built: nothing sent");
    aprs_ok = true, aprs_count = 34; // a long report: more than the engine takes
    CHECK(!dmr_aprs_send_position(0, 0, 0, 0, 1, CALLER) && n_sends == 4, "34 bursts: refused");
}

// A call's LC: to the last heard list once, the call shown, the caller looked up once, the call's end
static void scenario_call(void)
{
    dmr_call_t c;

    CHECK(!dmr_call(&c), "no call yet");
    heard(FLCO_GROUP, TG, CALLER, 1);
    CHECK(n_lh_add == 1 && lh_id == CALLER && lh_tg == TG && lh_ts == 1, "group call: last heard %lu > %lu TS%u",
          (unsigned long)lh_id, (unsigned long)lh_tg, lh_ts + 1);
    CHECK(strcmp(lh_text, "CALLER3021234") == 0, "caller text \"%s\"", lh_text);
    CHECK(dmr_call(&c) && c.source == CALLER && c.tg_or_pc == TG && c.timeslot == 1 && !c.has_location,
          "the call shown");
    CHECK(uiDataGlobal.displayQSOState == QSO_DISPLAY_CALLER_DATA, "the engine told a caller is shown");
    CHECK(n_posts >= 1 && bad_posts == 0, "the UI told");

    heard(FLCO_GROUP, TG, CALLER, 1); // every embedded LC of the call
    CHECK(n_lh_add == 1, "the same LC again: not added again");
    heard(FLCO_GROUP, TG, CALLER, 0);
    CHECK(n_lh_add == 2 && lh_ts == 0, "the other timeslot: added");
    heard(FLCO_PRIVATE, RADIO_ID, CALLER, 0);
    CHECK(n_lh_add == 3 && lh_tg == ((LAST_HEARD_PC_FLAG << 24) | RADIO_ID), "private call: PC flag, to %lx",
          (unsigned long)lh_tg);
    CHECK(n_lookups == 1, "the caller looked up once, %d", n_lookups);

    heard(FLCO_GROUP, TG, 0, 0);
    heard(FLCO_GROUP, 0, CALLER2, 0);
    CHECK(n_lh_add == 3, "no source or no destination: not a call");
    heard(0x30, TG, CALLER2, 0); // another FLCO
    CHECK(n_lh_add == 3, "an unknown FLCO: ignored");

    unknown_caller = CALLER2;
    heard(FLCO_GROUP, 3100, CALLER2, 1);
    CHECK(n_lh_add == 4 && lh_id == CALLER2 && lh_text_null, "an unknown caller: no text");

    int posts = n_posts;
    dmr_call_over();
    CHECK(!dmr_call(&c) && uiDataGlobal.displayQSOState == QSO_DISPLAY_DEFAULT_SCREEN && n_posts == posts + 1,
          "call over: none shown, the UI told");
    dmr_call_over();
    CHECK(n_posts == posts + 1, "call over again: nothing to tell");
    heard(FLCO_GROUP, 3100, CALLER2, 1);
    CHECK(n_lh_add == 5 && dmr_call(&c), "the same LC after the end: a new call");

    // the engine's QSO state shown by the UI without a call of ours: dmr_call_over() ends it too
    dmr_call_over();
    uiDataGlobal.displayQSOState = QSO_DISPLAY_CALLER_DATA;
    dmr_call_over();
    CHECK(uiDataGlobal.displayQSOState == QSO_DISPLAY_DEFAULT_SCREEN, "call over: the engine's caller screen ends");
}

// The engine's task: its LC taken after a tick (not while transmitting), the monitor's timeslot, the QSO timeout
static void scenario_after_tick(void)
{
    codeplug_channel_t c = chan(SIMPLEX, SIMPLEX, CODEPLUG_MODE_DMR, 1, 2);
    uint8_t lc[9];
    dmr_call_t shown;

    dmr_compat_set_channel(&c);
    voice_lc(lc, FLCO_GROUP, TG, CALLER);
    memcpy((void *)DMR_frame_buffer, lc, 9);
    rx_tg_or_pc = TG;
    updateLastHeard = true;
    trxTransmissionEnabled = true;
    dmr_after_tick();
    CHECK(n_lh_add == 0 && updateLastHeard, "transmitting: the LC left for later");
    trxTransmissionEnabled = false;
    dmr_after_tick();
    CHECK(n_lh_add == 1 && !updateLastHeard && lh_ts == 1 && lh_id == CALLER, "the LC taken on the channel's TS2");

    rx_tg_or_pc = 0;
    updateLastHeard = true;
    voice_lc(lc, FLCO_GROUP, 3100, CALLER2);
    memcpy((void *)DMR_frame_buffer, lc, 9);
    dmr_after_tick();
    CHECK(n_lh_add == 1 && !updateLastHeard, "no destination received: nothing taken");

    rx_tg_or_pc = 3100;
    dmrMonitorCapturedTS = 0;
    updateLastHeard = true;
    dmr_after_tick();
    CHECK(n_lh_add == 2 && lh_ts == 0 && lh_id == CALLER2, "the monitor's timeslot (TS1) used");

    int posts = n_posts;
    dmr_after_tick();
    CHECK(n_posts == posts, "nothing changed: the UI not told");
    uiDataGlobal.displayQSOState = QSO_DISPLAY_DEFAULT_SCREEN; // the engine's QSO timeout
    dmr_after_tick();
    CHECK(!dmr_call(&shown) && n_posts == posts + 1, "the engine ended the call: none shown, the UI told");
}

/* Talker alias (ETSI TS 102 361-2 7.2.18): the header's octet 2 is the format (2 bits), the length in characters
   (5 bits) and the first data bit; then 6 octets, and 7 in each of the 3 blocks */

static void ta_lcs(uint8_t lcs[4][9], int format, const char *text, int utf16_char)
{
    uint8_t s[28];
    int len = (int)strlen(text) + (utf16_char ? 1 : 0);

    memset(s, 0, sizeof(s));
    s[0] = (uint8_t)((format << 6) | (len << 1));
    if (format == 0) {
        int bit = 7; // the header octet's last bit
        for (const char *p = text; *p; p++) {
            for (int b = 6; b >= 0; b--, bit++) {
                if ((*p >> b) & 1) {
                    s[bit / 8] |= (uint8_t)(0x80 >> (bit % 8));
                }
            }
        }
    } else if (format == 3) {
        int i = 0;
        for (const char *p = text; *p; p++, i++) {
            s[1 + (2 * i)] = 0, s[2 + (2 * i)] = (uint8_t)*p;
        }
        if (utf16_char) {
            s[1 + (2 * i)] = (uint8_t)(utf16_char >> 8), s[2 + (2 * i)] = (uint8_t)utf16_char;
        }
    } else {
        memcpy(s + 1, text, strlen(text) < 27 ? strlen(text) : 27);
    }
    for (int b = 0; b < 4; b++) {
        lcs[b][0] = (uint8_t)(4 + b);
        lcs[b][1] = 0;
        memcpy(&lcs[b][2], s + (7 * b), 7);
    }
}

static void scenario_talker_alias(void)
{
    uint8_t lcs[4][9];

    ta_lcs(lcs, 0, "VA3BPF", 0);
    dmr_lc_heard(lcs[0], 0);
    CHECK(n_lh_alias == 0, "a talker alias before the caller: ignored");

    heard(FLCO_GROUP, TG, CALLER, 0);
    dmr_lc_heard(lcs[0], 0);
    CHECK(n_lh_alias == 1 && lh_alias_id == CALLER && strcmp(lh_alias, "VA3BPF") == 0,
          "7 bit alias \"%s\", expected VA3BPF", lh_alias);
    dmr_lc_heard(lcs[0], 0);
    CHECK(n_lh_alias == 1, "the same header again: no change");

    // ISO 8 bit, shown as the blocks come
    heard(FLCO_GROUP, TG, CALLER2, 0); // another caller: the alias starts again
    ta_lcs(lcs, 1, "VE3ABC Jun", 0);
    dmr_lc_heard(lcs[0], 0);
    CHECK(n_lh_alias == 2 && lh_alias_id == CALLER2 && strcmp(lh_alias, "VE3ABC") == 0,
          "8 bit header \"%s\", expected VE3ABC", lh_alias);
    dmr_lc_heard(lcs[1], 0);
    CHECK(n_lh_alias == 3 && strcmp(lh_alias, "VE3ABC Jun") == 0, "8 bit with block 1 \"%s\"", lh_alias);
    dmr_lc_heard(lcs[1], 0);
    CHECK(n_lh_alias == 3, "block 1 again: no change");

    // the same caller changes its alias (another header): the new one replaces it, though shorter
    ta_lcs(lcs, 1, "W1AW", 0);
    dmr_lc_heard(lcs[0], 0);
    CHECK(n_lh_alias == 4 && strcmp(lh_alias, "W1AW") == 0, "a new header: \"%s\", expected W1AW", lh_alias);

    // Brandmeister's "DMR ID:" after the callsign is not shown
    heard(FLCO_GROUP, TG, CALLER, 0);
    ta_lcs(lcs, 1, "VE3ABC DMR ID:3021234", 0);
    for (int b = 0; b < 4; b++) {
        dmr_lc_heard(lcs[b], 0);
    }
    CHECK(strncmp(lh_alias, "VE3ABC", 6) == 0 && strstr(lh_alias, "DMR") == NULL && strlen(lh_alias) <= 7,
          "Brandmeister alias shown as \"%s\", expected VE3ABC", lh_alias);

    // UTF-16: Latin letters, another character as '?'
    heard(FLCO_GROUP, TG, CALLER2, 0);
    ta_lcs(lcs, 3, "Ab", 0x4E2D);
    dmr_lc_heard(lcs[0], 0);
    CHECK(lh_alias_id == CALLER2 && strcmp(lh_alias, "Ab?") == 0, "UTF-16 alias \"%s\", expected Ab?", lh_alias);

    // 7 bit across all blocks: 31 characters at most
    heard(FLCO_GROUP, TG, CALLER, 0);
    ta_lcs(lcs, 0, "ABCDEFGHIJKLMNOPQRSTUVWXYZ01234", 0);
    for (int b = 3; b >= 0; b--) {
        dmr_lc_heard(lcs[b], 0);
    }
    CHECK(strcmp(lh_alias, "ABCDEFGHIJKLMNOPQRSTUVWXYZ01234") == 0, "31 character 7 bit alias \"%s\"", lh_alias);

    // an empty header shows nothing
    int n = n_lh_alias;
    heard(FLCO_GROUP, TG, CALLER2, 0);
    memset(lcs[0] + 2, 0, 7);
    dmr_lc_heard(lcs[0], 0);
    CHECK(n_lh_alias == n, "an empty header: nothing shown");
}

// The ETSI GPS Info LC (TS 102 361-2 7.1.1.3): latitude 24 bits * 180 / 2^24, longitude 25 bits * 360 / 2^25
static void gps_lc(uint8_t lc[9], int32_t raw_lat, int32_t raw_lon)
{
    uint32_t lon = (uint32_t)raw_lon & 0x1FFFFFF, lat = (uint32_t)raw_lat & 0xFFFFFF;

    memset(lc, 0, 9);
    lc[0] = 8;
    lc[2] = (uint8_t)(lon >> 24), lc[3] = (uint8_t)(lon >> 16), lc[4] = (uint8_t)(lon >> 8), lc[5] = (uint8_t)lon;
    lc[6] = (uint8_t)(lat >> 16), lc[7] = (uint8_t)(lat >> 8), lc[8] = (uint8_t)lat;
}

static bool close_to(int32_t got, int32_t want)
{
    return (got >= want - 2) && (got <= want + 2); // the LC's resolution: about 1e-5 degree
}

static void scenario_gps(void)
{
    uint8_t lc[9], made[9];
    dmr_call_t c;

    gps_lc(lc, 4240907, -7060411); // 45.5 N 75.75 W
    dmr_lc_heard(lc, 0);
    CHECK(n_lh_location == 0, "a position before a call: ignored");

    heard(FLCO_GROUP, TG, CALLER, 0);
    dmr_lc_heard(lc, 0);
    CHECK(n_lh_location == 1 && lh_location_id == CALLER && close_to(lh_lat, 4550000) && close_to(lh_lon, -7575000),
          "45.5 N 75.75 W heard as %ld %ld", (long)lh_lat, (long)lh_lon);
    CHECK(dmr_call(&c) && c.has_location && c.latitude_e5 == lh_lat && c.longitude_e5 == lh_lon,
          "the call has the location");

    gps_lc(lc, -3156446, 14093700); // 33.865 S 151.209 E
    dmr_lc_heard(lc, 1);
    CHECK(n_lh_location == 2 && close_to(lh_lat, -3386500) && close_to(lh_lon, 15120900), "33.865 S 151.209 E heard as %ld %ld",
          (long)lh_lat, (long)lh_lon);

    gps_lc(lc, 0, 0);
    dmr_lc_heard(lc, 1);
    CHECK(n_lh_location == 2, "0 / 0: no position");
    gps_lc(lc, 1000, 1000);
    lc[1] = 0x10; // a maker's own LC with opcode 8
    dmr_lc_heard(lc, 1);
    CHECK(n_lh_location == 2, "another FID: not a GPS Info LC");

    // the transmitter's LC from the settings' fixed point (sign, 8 bits of degrees, 1/100000 below)
    CHECK(latLongFixed32ToDouble((45u << 23) | 50000u) == 45.5, "fixed point 45.5");
    CHECK(latLongFixed32ToDouble(0x80000000u | (75u << 23) | 75000u) == -75.75, "fixed point -75.75");
    dmr_gps_info_lc_make(made, (45u << 23) | 50000u, 0x80000000u | (75u << 23) | 75000u);
    gps_lc(lc, 4240907, -7060411);
    CHECK(memcmp(made, lc, 9) == 0, "dmr_gps_info_lc_make(45.5, -75.75): %02x %02x %02x %02x %02x %02x %02x",
          made[2], made[3], made[4], made[5], made[6], made[7], made[8]);

    heard(FLCO_GROUP, TG, CALLER2, 0);
    CHECK(dmr_call(&c) && !c.has_location, "another caller: no location yet");
}

// A position an LRRP report carried (dmr.c dmr_location_heard(), #397), taken as a text message is: a group one only
// when the receive filters take its talk group, a private one only to our own ID. A sender already in Last heard: only
// its position changes (no new entry: its call, talk group and place kept); a new one is added once, as a data call to
// that destination on that timeslot, then its position. The caller panel: for the call shown only
static void scenario_location(void)
{
    dmr_call_t c;
    int posts;

    dmr_set_own_id(RADIO_ID);
    dmr_set_tx_id(TG);
    settings.dmr_destination_filter = DMR_DESTINATION_FILTER_TG;

    dmr_location_heard(CALLER, 3100, true, 1, 3834520, -48100);
    CHECK(n_lh_add == 0 && n_lh_location == 0, "a talk group the filters don't take: nothing");
    dmr_location_heard(CALLER, 1234567, false, 1, 3834520, -48100);
    CHECK(n_lh_add == 0 && n_lh_location == 0, "a private one to another radio: nothing");

    dmr_location_heard(CALLER, TG, true, 1, 3834520, -48100);
    CHECK(n_lh_add == 1 && lh_id == CALLER && lh_tg == (((uint32_t)FLCO_GROUP << 24) | TG) && lh_ts == 1 &&
              !lh_text_null && strcmp(lh_text, "CALLER3021234") == 0,
          "a new sender: added as a data call to its talk group, id %lu tg %08lx ts %u \"%s\"", (unsigned long)lh_id,
          (unsigned long)lh_tg, lh_ts, lh_text);
    CHECK(n_lh_location == 2 && lh_location_id == CALLER && lh_lat == 3834520 && lh_lon == -48100,
          "a new sender: its position after it (%d calls) %ld %ld", n_lh_location, (long)lh_lat, (long)lh_lon);
    dmr_location_heard(CALLER, TG, true, 0, -3460370, -5838160);
    CHECK(n_lh_add == 1 && n_lh_location == 3 && lh_lat == -3460370 && lh_lon == -5838160,
          "a sender in Last heard: its position changed in place, not added again (%d adds)", n_lh_add);

    dmr_location_heard(CALLER2, RADIO_ID, false, 0, 100, 200);
    CHECK(n_lh_add == 2 && lh_id == CALLER2 && lh_tg == (((uint32_t)FLCO_PRIVATE << 24) | RADIO_ID) && lh_ts == 0,
          "a private one to us: added as a private data call, tg %08lx", (unsigned long)lh_tg);

    // the caller panel
    heard(FLCO_GROUP, TG, CALLER, 0);
    CHECK(dmr_call(&c) && !c.has_location, "a call: no position yet");
    posts = n_posts;
    dmr_location_heard(CALLER2, TG, true, 0, 4550000, -7575000);
    CHECK(dmr_call(&c) && !c.has_location && n_posts == posts,
          "another sender's position: the call shown not changed, the UI not told");
    dmr_location_heard(CALLER, TG, true, 0, 4550000, -7575000);
    CHECK(dmr_call(&c) && c.has_location && c.latitude_e5 == 4550000 && c.longitude_e5 == -7575000 &&
              n_posts == posts + 1, "the shown caller's position: on the panel, the UI told");
    dmr_call_over();
    posts = n_posts;
    dmr_location_heard(CALLER, TG, true, 0, 100, 100);
    CHECK(n_posts == posts && lh_lat == 100, "the call over: Last heard only, the UI not told");
}

// An over of the software receiver: the engine's task ticks every few ms, many times in an over
static void over(void)
{
    dmr_soft_call_beeps(true);
    dmr_soft_tick();
    dmr_soft_tick();
    dmr_soft_call_beeps(false);
    dmr_soft_tick();
    dmr_soft_tick();
}

// The receive beeps: carrier and talker begin / end, the carrier end beep later and cancelled by a new call
static void scenario_beeps(void)
{
    dmr_soft_call_beeps(true);
    dmr_soft_tick();
    sounds_expect(__LINE__, "begin");
    playing = true;
    dmr_soft_tick();
    sounds_expect(__LINE__, ""); // the talker beep after the carrier one
    playing = false;
    dmr_soft_tick();
    sounds_expect(__LINE__, "talker-begin");
    dmr_soft_call_beeps(true); // the call goes on
    dmr_soft_tick();
    sounds_expect(__LINE__, "");

    now_ms = 1000;
    dmr_soft_call_beeps(false);
    CHECK(crit_depth == 0, "critical sections balanced");
    dmr_soft_tick();
    sounds_expect(__LINE__, "talker-end");
    dmr_soft_tick();
    sounds_expect(__LINE__, "");
    now_ms += 149;
    dmr_compat_run_callbacks();
    sounds_expect(__LINE__, "");
    now_ms += 1;
    dmr_compat_run_callbacks();
    sounds_expect(__LINE__, "end");
    dmr_compat_run_callbacks();
    sounds_expect(__LINE__, "");

    // the next over begins before the carrier end beep: neither beep
    over();
    sounds_expect(__LINE__, "begin,talker-begin,talker-end");
    now_ms += 50;
    dmr_soft_call_beeps(true);
    dmr_soft_tick();
    dmr_soft_tick();
    now_ms += 500;
    dmr_compat_run_callbacks();
    sounds_expect(__LINE__, "talker-begin");
    dmr_soft_call_beeps(false);
    dmr_soft_tick();
    dmr_soft_tick();
    sounds_expect(__LINE__, "talker-end");
    now_ms += 150;
    dmr_compat_run_callbacks();
    sounds_expect(__LINE__, "end");

    dmr_soft_call_beeps(false); // no call: nothing
    dmr_soft_tick();
    sounds_expect(__LINE__, "");

    settings.beep_options = 0x04 | 0x08; // no talker begin beep
    over();
    now_ms += 150;
    dmr_compat_run_callbacks();
    sounds_expect(__LINE__, "begin,talker-end,end");

    settings.beep_options = 0x04 | 0x08 | 0x10;
    settings.audio_prompt_mode = SOUND_PROMPT_SILENT;
    over();
    now_ms += 150;
    dmr_compat_run_callbacks();
    sounds_expect(__LINE__, "");
    settings.audio_prompt_mode = SOUND_PROMPT_BEEP;

    scanning = true;
    over();
    now_ms += 150;
    dmr_compat_run_callbacks();
    sounds_expect(__LINE__, "");
    scanning = false;

    settingsUsbMode = USB_MODE_HOTSPOT;
    over();
    now_ms += 150;
    dmr_compat_run_callbacks();
    sounds_expect(__LINE__, "");
    settingsUsbMode = USB_MODE_CPS;

    // the engine's own receive states, run after its ticks
    uiDataGlobal.rxBeepState = RX_BEEP_CARRIER_HAS_STARTED | RX_BEEP_CARRIER_HAS_STARTED_EXEC;
    dmr_after_tick();
    sounds_expect(__LINE__, "begin");
}

// An over that ends while the carrier begin beep still plays: its end ends both (dmr_soft_call_beeps()), the talker
// end beep after the talker begin one, then the carrier end beep
static void scenario_beeps_short_over(void)
{
    now_ms = 1000;
    dmr_soft_call_beeps(true);
    dmr_soft_tick();
    playing = true; // SOUND_RX_BEGIN: 60 ms
    dmr_soft_tick();
    dmr_soft_call_beeps(false);
    playing = false;
    for (int i = 0; i < 4; i++) {
        dmr_soft_tick();
    }
    now_ms += 150;
    dmr_compat_run_callbacks();
    sounds_expect(__LINE__, "begin,talker-begin,talker-end,end");
}

// The interrupts: to the engine (in its IRQ state) in DMR, to the P25 layer while it runs, the timeslot handler once
static void scenario_isr(void)
{
    codeplug_channel_t c = chan(SIMPLEX, SIMPLEX, CODEPLUG_MODE_DMR, 1, 1);
    codeplug_channel_t fm = chan(SIMPLEX, SIMPLEX, CODEPLUG_MODE_FM, 0, 1);
    irq_handler_t sys, slot_tx, slot_rx, burst, rf;

    dmr_init();
    sys = handlers[61 - 32], slot_tx = handlers[62 - 32], slot_rx = handlers[63 - 32];
    burst = handlers[64 - 32], rf = handlers[65 - 32];
    if (!sys || !slot_tx || !slot_rx || !burst || !rf) {
        CHECK(false, "handlers not registered");
        return;
    }
    dmr_compat_set_channel(&c);

    reg_sys_list = 0x05;
    sys();
    CHECK(n_sys == 1 && not_in_irq == 0 && !in_irq, "system interrupt: the engine's, in its IRQ state");
    CHECK(reg_sys_list == 0 && sys_clears >= 1, "system interrupts cleared");
    p25_active = true;
    reg_sys_list = 0x01;
    sys();
    CHECK(n_sys == 1 && n_p25_sys == 1 && reg_sys_list == 0, "P25 running: its interrupt");
    p25_active = false;
    dmr_compat_set_channel(&fm);
    reg_sys_list = 0x02;
    sys();
    CHECK(n_sys == 1 && reg_sys_list == 0, "FM: not the engine's, cleared");
    dmr_compat_set_channel(&c);

    // receiving: the receive timeslot interrupt runs the handler
    slotState = DMR_STATE_RX_1;
    reg_interp_clear = 0;
    slot_tx();
    CHECK(n_slot == 0 && (reg_interp_clear & 0x03) == 0x03, "receiving: not from the transmit timeslot");
    slot_rx();
    CHECK(n_slot == 1 && (reg_interp_clear & 0x03) == 0x03, "receiving: from the receive timeslot");

    // transmitting: once a timeslot though both come
    slotState = DMR_STATE_TX_1;
    slot_tx();
    slot_rx();
    CHECK(n_slot == 2, "transmitting: once a timeslot, got %d", n_slot - 1);
    slot_tx();
    slot_rx();
    CHECK(n_slot == 3, "the next timeslot: once again");

    // the end of a repeater transmission goes on to receive in the transmit interrupt: not again in this timeslot
    slotState = DMR_STATE_TX_END_3_RMO;
    slot_next = DMR_STATE_RX_1;
    slot_tx();
    slot_rx();
    CHECK(n_slot == 4, "to receive after a transmission: once in that timeslot, got %d", n_slot - 3);
    slot_next = -1;
    slot_rx();
    CHECK(n_slot == 5, "the next timeslot: the receive interrupt");

    slotState = DMR_STATE_REPEATER_WAKE_3; // waking the repeater: its timeslots received
    slot_rx();
    CHECK(n_slot == 6, "repeater wake 3: from the receive timeslot");
    slotState = DMR_STATE_REPEATER_WAKE_1;
    slot_rx();
    CHECK(n_slot == 6, "repeater wake 1: not from the receive timeslot");
    slotState = DMR_STATE_IDLE;

    p25_active = true;
    slot_rx();
    CHECK(n_slot == 6 && n_p25_rx_slot == 1, "P25 receive: its timeslot");
    slot_tx();
    CHECK(n_p25_tx == 0, "P25 receive only: no transmit block");
    p25_tx_active = true;
    slot_tx();
    CHECK(n_p25_tx == 1 && n_slot == 6, "P25 transmit: its next block");
    p25_tx_active = false;

    reg_interp_clear = 0;
    burst();
    rf();
    CHECK(n_tx == 0 && n_rf == 0 && (reg_interp_clear & 0x0C) == 0x0C, "P25: the burst interrupts cleared only");
    p25_active = false;
    burst();
    rf();
    CHECK(n_tx == 1 && n_rf == 1 && not_in_irq == 0, "DMR: the burst interrupts to the engine");
    dmr_compat_set_channel(&fm);
    slotState = DMR_STATE_TX_1;
    burst();
    rf();
    slot_tx();
    slot_rx();
    CHECK(n_tx == 1 && n_rf == 1 && n_slot == 6, "FM: none to the engine");
}

// The rest of the engine's view: timers, callbacks, the transmitter, LEDs, the audio amp, settings
static void cb_a(void)
{
    logc("A");
}
static void cb_b(void)
{
    logc("B");
}
static void cb_c(void)
{
    logc("C");
}
static void cb_d(void)
{
    logc("D");
}
static void cb_e(void)
{
    logc("E");
}

static void scenario_compat(void)
{
    ticksTimer_t t;
    codeplug_channel_t c = chan(SIMPLEX, SIMPLEX, CODEPLUG_MODE_DMR, 1, 1);

    now_ms = 1000;
    CHECK(ticksGetMillis() == 1000, "ticksGetMillis()");
    ticksTimerStart(&t, 100);
    CHECK(ticksTimerIsEnabled(&t), "started");
    now_ms = 1099;
    CHECK(!ticksTimerHasExpired(&t), "99 of 100 ms: not expired");
    now_ms = 1100;
    CHECK(ticksTimerHasExpired(&t), "100 ms: expired");
    ticksTimerReset(&t);
    CHECK(!ticksTimerIsEnabled(&t) && ticksTimerHasExpired(&t), "reset: disabled, expired");
    now_ms = 0xFFFFFFC0u;
    ticksTimerStart(&t, 100);
    now_ms = 0x20;
    CHECK(!ticksTimerHasExpired(&t), "across the wrap: 96 ms, not expired");
    now_ms = 0x24;
    CHECK(ticksTimerHasExpired(&t), "across the wrap: 100 ms, expired");

    // one shot callbacks: 4 at once, kept once each
    now_ms = 2000;
    CHECK(addTimerCallback(cb_a, 100, MENU_ANY, false), "A added");
    CHECK(addTimerCallback(cb_a, 500, MENU_ANY, false), "A again: already there");
    CHECK(addTimerCallback(cb_b, 200, MENU_ANY, false) && addTimerCallback(cb_c, 300, MENU_ANY, false) &&
          addTimerCallback(cb_d, 400, MENU_ANY, false), "B, C, D added");
    CHECK(!addTimerCallback(cb_e, 10, MENU_ANY, false), "a fifth: no room");
    CHECK(!cancelTimerCallback(cb_e, MENU_ANY), "E wasn't waiting");
    CHECK(cancelTimerCallback(cb_c, MENU_ANY), "C cancelled");
    CHECK(addTimerCallback(cb_e, 10, MENU_ANY, false), "E in C's place");
    CHECK(addTimerCallback(cb_b, 50, MENU_ANY, true), "B moved earlier");
    hlog[0] = '\0';
    now_ms = 2050;
    dmr_compat_run_callbacks();
    log_expect(__LINE__, "B,E");
    now_ms = 2099;
    dmr_compat_run_callbacks();
    log_expect(__LINE__, "");
    now_ms = 2100;
    dmr_compat_run_callbacks();
    log_expect(__LINE__, "A"); // its first time kept
    now_ms = 3000;
    dmr_compat_run_callbacks();
    dmr_compat_run_callbacks();
    log_expect(__LINE__, "D");

    // delays
    Delay_us(15);
    Delay_ms(7);
    dhtime_delay(20);
    CHECK(last_delay_us == 15 && last_delay_ms == 7 && last_task_delay == pdMS_TO_TICKS(20), "delays passed on");
    uint32_t s = dmr_critical_enter();
    CHECK(test_irq_depth == 1, "critical: interrupts off");
    dmr_critical_exit(s);
    CHECK(test_irq_depth == 0, "critical: back on");

    // the transmitter
    signal_raw = 80, noise = 30;
    CHECK(trxGetSNRMargindBm(RADIO_DEVICE_PRIMARY) == 50, "SNR: signal - noise");
    trxActivateDMRTx();
    log_expect(__LINE__, "RfTx");
    CHECK(trxIsTransmitting && trxIsTransmittingDMR, "Tx on");
    trxFastDMRTx(true);
    CHECK(burst_on, "Tx burst on");
    trxFastDMRTx(false);
    CHECK(!burst_on, "Tx burst off");
    trxActivateRx(true);
    log_expect(__LINE__, "RfRx");
    CHECK(!trxIsTransmitting && !trxIsTransmittingDMR, "back to Rx");

    dmr_compat_set_channel(&c);
    dmr_compat_frequency_calibration();
    CHECK(cal_valid && cal_osc == 0x5A && cal_rx_adjust == 0x1234 && cal_mod_bias == 4385,
          "frequency calibration from the factory's and the channel's Tx frequency");
    trxSetModeAndBandwidth(RADIO_MODE_ANALOG, true);
    trxSetRxCSS(RADIO_DEVICE_PRIMARY, 670);
    CHECK(trxGetMode() == RADIO_MODE_DIGITAL, "monitor mode calls change nothing");

    settings.bitfield_options = BIT_DMR_CRC_IGNORED;
    CHECK(settingsIsOptionBitSet(BIT_DMR_CRC_IGNORED) && !settingsIsOptionBitSet(1), "option bits");
    contact(3, CALLER, CODEPLUG_CALL_PRIVATE);
    contact(4, CALLER2, CODEPLUG_CALL_GROUP);
    CHECK(codeplugContactsContainsPC(CALLER) && !codeplugContactsContainsPC(CALLER2), "private contacts only");
    CHECK(codeplugGetRepeaterWakeAttempts() == 4, "4 wake attempts");

    LedWrite(LED_GREEN_R, 1);
    CHECK(led_green_on && !led_red_on && LedRead(LED_GREEN_R) == 1 && LedRead(LED_RED_R) == 0, "green LED");
    LedWrite(LED_RED_R, 1);
    LedWrite(LED_GREEN_R, 0);
    CHECK(!led_green_on && led_red_on && LedRead(LED_RED_R) == 1 && LedRead(LED_GREEN_R) == 0, "red LED");

    // the audio amp: off only when no user is left
    enableAudioAmp(AUDIO_AMP_MODE_RF);
    CHECK(audio_on && getAudioAmpStatus() == AUDIO_AMP_MODE_RF, "amp on for RF");
    enableAudioAmp(1);
    disableAudioAmp(AUDIO_AMP_MODE_RF);
    CHECK(audio_on && audio_offs == 0 && getAudioAmpStatus() == 1, "another user: amp stays on");
    disableAudioAmp(1);
    CHECK(!audio_on && audio_offs == 1 && getAudioAmpStatus() == 0, "no user: amp off");

    CHECK(getVolumeControl() == 0 && !voicePromptsIsPlaying(), "volume, voice prompts");
    playing = true;
    CHECK(soundMelodyIsPlaying(), "a sound playing");
    playing = false;
    CHECK(!soundMelodyIsPlaying(), "no sound playing");
    interruptsInitC7000Interface();
    interruptsEnableC7000Interrupts();
    interruptsDisableC7000Interrupts();
    lastHeardClearLastID();
    CHECK(hlog[0] == '\0', "the interrupt mask calls do nothing");
}

static const struct {
    const char *name;
    void (*run)(void);
} scenarios[] = {
    {"channel", scenario_channel},
    {"rx_group", scenario_rx_group},
    {"filter", scenario_filter},
    {"enter_leave", scenario_enter_leave},
    {"transmit", scenario_transmit},
    {"data", scenario_data},
    {"call", scenario_call},
    {"after_tick", scenario_after_tick},
    {"talker_alias", scenario_talker_alias},
    {"gps", scenario_gps},
    {"location", scenario_location},
    {"beeps", scenario_beeps},
    {"beeps_short_over", scenario_beeps_short_over},
    {"isr", scenario_isr},
    {"compat", scenario_compat},
};

int main(int argc, char **argv)
{
    if (argc < 2) { // [--no-dump]: nothing else is printed anyway (testlib/known_fault.py)
        printf("usage: dmr_call <scenario>\n");
        return 2;
    }
    for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        if (strcmp(argv[1], scenarios[i].name) == 0) {
            setup();
            scenarios[i].run();
            printf("END %d\n", failures);
            return failures ? 1 : 0;
        }
    }
    printf("unknown scenario %s\n", argv[1]);
    return 2;
}
