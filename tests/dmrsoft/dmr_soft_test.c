/*
 * src/services/dmr_soft.c on the PC: DMR calls and data received from a signal made here (dmr_signal.c: ETSI TS 102
 * 361-1 10.2 shaping, the bursts from dmr_l2.c, whose encoders tests/dmr/lc_test.c checks against Annex B), and the
 * software transmitter's FIFO decoded and received again. The receiver runs through the afrx ops it registers
 * (afrx_start()), with the modem, the RTOS clock, the vocoder's codec and the radio's hooks faked below.
 *
 * Expected, from the source's stated behavior and the standard: a voice LC header starts a call (its source,
 * destination and timeslot reported, the beeps on), its voice frames played in order, a terminator with LC ends it;
 * a whole embedded LC starts one too (late entry); the colour code, timeslot and CRC options reject what they say; no
 * voice for 150 ms (the superframe lost) ends the call; the transmitter sends a voice LC header, superframes A - F
 * (A the MS voice sync, B - E the LC embedded, F the null fragment) and a terminator, each burst in its own timeslot.
 *   dmr_soft_test <scenario>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "systime.h"
#include "modem.h"
#include "vocoder.h"
#include "p25_phy.h"
#include "p25_radio.h"
#include "dmr_compat.h"
#include "hr_c7000.h"
#include "dmr.h"
#include "afrx.h"
#include "radio_hooks.h"
#include "voice_play.h"
#include "dmr_demod.h"
#include "dmr_l2.h"
#include "dmr_soft.h"
#include "ambe.h"
#include "dmr_data.h"
#include "dmr_sms.h"
#include "lrrp.h"
#include "sms.h"
#include "dmr_signal.h"

// dmr_soft.c's counters and switches for tools over the cable (not in its header)
extern int16_t dmr_soft_tap[];
extern volatile uint32_t dmr_soft_tap_n, dmr_soft_tap_hold;
extern uint8_t dmr_soft_burst_log[][41];
extern volatile uint32_t dmr_soft_burst_log_n, dmr_soft_burst_log_hold;
extern volatile uint32_t dmr_soft_tone_check, dmr_soft_tone_stats[3][3];
extern volatile uint32_t dmr_soft_tx_gate, dmr_soft_tx_realigned, dmr_soft_log_all_voice;
extern volatile int32_t dmr_soft_rmo_pa_us;

#define SCALE   3000
#define MY_ID   2345678
#define MY_TG   91

static int failures;

#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            printf("FAIL "); /* the check's own words: a known fault names them (one scenario a run) */             \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)


/* ======== the fakes ======== */

// the clock: 1 tick a ms (FreeRTOSConfig.h); vTaskDelay() lets the faked hardware move on
static uint32_t now_ms = 1000;
static void hw_tick(void);

TickType_t xTaskGetTickCount(void)
{
    return now_ms;
}

void vTaskDelay(const TickType_t ticks)
{
    now_ms += ticks ? ticks : 1;
    hw_tick();
}

uint32_t systime_get_us(void)
{
    return now_ms * 1000u;
}

// the running task's priority: the receivers' task (afrx.c: 3), above the UI's (ui.c: 2)
#define AFRX_PRIORITY 3
#define UI_PRIORITY   2
static UBaseType_t task_priority = AFRX_PRIORITY;
static UBaseType_t encode_priority_max; // the highest a frame was encoded at
static UBaseType_t key_priority;        // at afrx_fifo_key()

UBaseType_t uxTaskPriorityGet(const TaskHandle_t task)
{
    (void)task;
    return task_priority;
}

void vTaskPrioritySet(TaskHandle_t task, UBaseType_t priority)
{
    (void)task;
    task_priority = priority;
}

// the settings, the channel
settings_t settings;
volatile int settingsUsbMode = USB_MODE_CPS;
static uint32_t option_bits;
static radio_device_t device = {RADIO_MODE_DIGITAL, DMR_MODE_DMO, DMR_MODE_DMO, false};
radio_device_t *currentRadioDevice = &device;
uint32_t trxTalkGroupOrPcId = MY_TG;
uint32_t trxDMRID = MY_ID;
static uint8_t channel_cc = 1;
static int channel_ts = 0; // 0: TS1
static int wake_attempts = 2;
static uint8_t ta_flag = TA_TX_OFF;

bool settingsIsOptionBitSet(uint32_t bit)
{
    return (option_bits & bit) != 0;
}

uint8_t trxGetDMRColourCode(void)
{
    return channel_cc;
}

int trxGetDMRTimeSlot(void)
{
    return channel_ts;
}

int codeplugGetRepeaterWakeAttempts(void)
{
    return wake_attempts;
}

uint8_t getCurrentTATxFlag(void)
{
    return ta_flag;
}

// a fixed GPS Info LC (FLCO 8): dmr_compat.c's encoding is not dmr_soft.c's
void dmr_gps_info_lc_make(uint8_t lc[9], uint32_t latitude, uint32_t longitude)
{
    (void)latitude;
    (void)longitude;
    static const uint8_t gps[9] = {8, 0, 0x01, 0x23, 0x45, 0x67, 0x12, 0x34, 0x56};
    memcpy(lc, gps, 9);
}

// dmr.c: the calls shown
typedef struct {
    uint8_t lc[9];
    int ts;
    uint32_t ms;
} heard_t;
static heard_t heard[400];
static int n_heard, call_overs, beeps_on, beeps_off;
static uint32_t call_over_ms;
static bool filter_accept = true;
static uint32_t filter_tg, filter_src;
static int engine_resumes, engine_tx_on, engine_tx_off, engine_busy_polls;

bool dmr_tg_filter(uint32_t tg_or_pc, uint32_t source)
{
    filter_tg = tg_or_pc;
    filter_src = source;
    return filter_accept;
}

void dmr_lc_heard(const uint8_t lc[9], uint8_t timeslot)
{
    if (n_heard < 400) {
        memcpy(heard[n_heard].lc, lc, 9);
        heard[n_heard].ts = timeslot;
        heard[n_heard].ms = now_ms;
        n_heard++;
    }
}

void dmr_call_over(void)
{
    call_over_ms = now_ms;
    call_overs++;
}

void dmr_soft_call_beeps(bool begin)
{
    if (begin) {
        beeps_on++;
    } else {
        beeps_off++;
    }
}

void dmr_engine_resume(void)
{
    engine_resumes++;
}

void dmr_engine_transmit(bool on)
{
    if (on) {
        engine_tx_on++;
    } else {
        engine_tx_off++;
    }
}

bool dmr_engine_transmitting(void)
{
    return (engine_busy_polls > 0) && engine_busy_polls--;
}

// the engine's data bursts (hr_c7000.c)
static int hrc_sent, hrc_count, hrc_done_after, hrc_aborts;
static bool hrc_ok = true, hrc_failed;
static uint8_t hrc_types[DMR_DATA_BURSTS_MAX];

bool HRC7000SendDataBursts(const uint8_t *types, const uint8_t *lengths, const uint8_t (*payloads)[12], uint8_t count)
{
    (void)lengths;
    (void)payloads;
    hrc_sent++;
    hrc_count = count;
    memcpy(hrc_types, types, count);
    return hrc_ok;
}

bool HRC7000DataBurstsDone(void) // done once asked hrc_done_after times more (-1: never)
{
    if (hrc_done_after > 0) {
        hrc_done_after--;
        return false;
    }
    return hrc_done_after == 0;
}

bool HRC7000DataBurstsFailed(void)
{
    return hrc_failed;
}

void HRC7000AbortDataBursts(void)
{
    hrc_aborts++;
}

// the playback (voice_play.c)
static int plays_prepared, plays_ended, frames_put;
static bool play_full;
static int16_t play_buf[VOICE_PLAY_SAMPLES];

void voice_play_prepare(void)
{
    plays_prepared++;
}

int16_t *voice_play_frame(void)
{
    return play_full ? NULL : play_buf;
}

void voice_play_put(void)
{
    frames_put++;
}

void voice_play_end(void)
{
    plays_ended++;
}

// the vocoder: the frames decoded recorded; those encoded numbered (valid AMBE+2 frames, ambe_frame.c's FEC)
#define MAXF 2000
static uint8_t decoded[MAXF][9];
static uint32_t decoded_ms[MAXF];
static int n_decoded, vocoder_resets, n_encoded;
static int underrun_at = -1; // the FIFO's underrun counter moved when this frame is encoded

static void make_frame(uint32_t k, uint8_t out[9])
{
    uint8_t d[49];
    for (int i = 0; i < 49; i++) {
        d[i] = (uint8_t)((i < 16) ? ((k >> i) & 1) : (((k * 2654435761u) >> (i % 32)) & 1));
    }
    ambe_encode_frame(d, out);
}

void vocoderReset(void)
{
    vocoder_resets++;
}

void vocoderDecodeFrame(const uint8_t *in9, int16_t *pcm)
{
    (void)pcm;
    if (n_decoded < MAXF) {
        memcpy(decoded[n_decoded], in9, 9);
        decoded_ms[n_decoded] = now_ms;
        n_decoded++;
    }
}

void vocoderEncodeFrame(const int16_t *pcm, uint8_t *out9)
{
    (void)pcm;
    if (task_priority > encode_priority_max) {
        encode_priority_max = task_priority;
    }
    if (n_encoded == underrun_at) {
        p25_phy_tx_underrun++;
    }
    make_frame(0x8000u + (uint32_t)n_encoded++, out9);
}

// the mic: 10 ms at a time, every other call none yet
static int mic_calls;

bool sound_mic_take(int16_t out[WAV_BUFFER_SIZE / 2])
{
    memset(out, 0, sizeof(int16_t) * (WAV_BUFFER_SIZE / 2));
    return (mic_calls++ & 1) != 0;
}

// the text messages (sms.c)
typedef struct {
    int ts;
    dmr_data_rx_t p;
    uint8_t data[512];
} sms_rx_t;
static sms_rx_t sms[8];
static int n_sms;

void sms_dmr_packet(int ts, const dmr_data_rx_t *p)
{
    if (n_sms < 8) {
        sms[n_sms].ts = ts;
        sms[n_sms].p = *p;
        memcpy(sms[n_sms].data, p->data, (size_t)p->length);
        n_sms++;
    }
}

// a position (LRRP, #397) to Last heard (dmr.c dmr_location_heard())
typedef struct {
    uint32_t src, dst;
    bool group;
    uint8_t ts;
    int32_t lat, lon;
} location_rx_t;
static location_rx_t locations[8];
static int n_locations;

void dmr_location_heard(uint32_t source, uint32_t destination, bool group, uint8_t timeslot, int32_t latitude_e5,
                        int32_t longitude_e5)
{
    if (n_locations < 8) {
        locations[n_locations] = (location_rx_t){source, destination, group, timeslot, latitude_e5, longitude_e5};
        n_locations++;
    }
}

// the radio's hooks, the modem, the delay log
static int gate_on, gate_off, pa_later_on, ev_logs;
static uint32_t gate_at_arg, gate_at_calls, mod_scale_calls;

void radio_phy_tx_gate(bool on)
{
    if (on) {
        gate_on++;
    } else {
        gate_off++;
    }
}

void radio_phy_tx_gate_at(uint32_t pa_at)
{
    gate_at_arg = pa_at;
    gate_at_calls++;
}

void radio_phy_tx_pa_later(bool on)
{
    pa_later_on += on;
}

void modem_set_mod_scale(uint32_t scale)
{
    (void)scale;
    mod_scale_calls++;
}

void p25_ev_log(uint16_t event, uint16_t arg)
{
    (void)event;
    (void)arg;
    ev_logs++;
}

// the physical layer's transmit FIFO: what goes in kept (emptied with the FIFO)
#define FIFO_MAX 65536
static uint8_t fifo[FIFO_MAX];
static int fifo_n;
volatile uint32_t p25_phy_tx_underrun, p25_phy_tx_reset_us, p25_phy_tx_isr_n = UINT32_MAX;
static int begin_rc, tx_begins, tx_begins_at, tx_ends, tx_pads, tx_resets;
static uint32_t begin_at, room_tight_ms, level_busy_ms, isr_from_ms;
static bool phy_on;

void p25_phy_tx_reset(void)
{
    fifo_n = 0;
    tx_resets++;
}

void p25_phy_tx_put(const uint8_t *dibits, int n)
{
    for (int i = 0; (i < n) && (fifo_n < FIFO_MAX); i++) {
        fifo[fifo_n++] = dibits[i];
    }
}

uint32_t p25_phy_tx_room(void)
{
    return (now_ms < room_tight_ms) ? 100 : 4000; // tight: under a timeslot pair until then
}

uint32_t p25_phy_tx_level(void)
{
    return (now_ms < level_busy_ms) ? 1000 : 0;
}

void p25_phy_tx_pad(void)
{
    tx_pads++;
}

static int phy_begin(uint32_t at)
{
    if (begin_rc == 0) {
        phy_on = true;
        p25_phy_tx_reset_us = at ? at + 20 : systime_get_us();
        p25_phy_tx_isr_n = UINT32_MAX;
        isr_from_ms = now_ms + 4;
    }
    return begin_rc;
}

int p25_phy_tx_begin(bool low_power)
{
    (void)low_power;
    tx_begins++;
    return phy_begin(0);
}

int p25_phy_tx_begin_at(bool low_power, uint32_t at)
{
    (void)low_power;
    tx_begins_at++;
    begin_at = at;
    return phy_begin(at);
}

void p25_phy_tx_end(void)
{
    tx_ends++;
    phy_on = false;
}

static void hw_tick(void)
{
    if (phy_on && (now_ms >= isr_from_ms)) { // the transmit interrupts: every 30 ms from 4 ms after the start
        p25_phy_tx_isr_n = (now_ms - isr_from_ms) / 30;
    }
}

// afrx.c: the receiver's ops kept, its PTT, its clock
static const afrx_ops_t *ops;
static bool rx_running, ptt;
static int ptt_frames;            // the PTT released once this many frames are encoded (0: by time)
static uint32_t ptt_until_ms;
static bool key_ok = true;
static uint32_t rx_start_us, key_at_arg;
static int afrx_data_calls, keys, keys_at, prepares, finishes, finished_keyed;
volatile uint32_t afrx_clock[2];

bool afrx_start(const afrx_ops_t *o)
{
    ops = o;
    rx_running = true;
    rx_start_us = systime_get_us();
    o->rx_init();
    return true;
}

void afrx_stop(void)
{
    rx_running = false;
}

bool afrx_running(const afrx_ops_t *o)
{
    return rx_running && (o == ops);
}

void afrx_ptt(bool on)
{
    ptt = on;
}

bool afrx_ptt_held(void)
{
    return ptt && (ptt_frames ? (n_encoded < ptt_frames) : (now_ms < ptt_until_ms));
}

bool afrx_transmitting(void)
{
    return ptt;
}

void afrx_data(void)
{
    afrx_data_calls++;
}

bool afrx_sample_us(uint32_t at, uint32_t *us)
{
    *us = rx_start_us + (uint32_t)(((uint64_t)at * 125u) / 16u);
    return true;
}

void afrx_fifo_prepare(uint32_t mod_scale)
{
    (void)mod_scale;
    prepares++;
    fifo_n = 0;
}

bool afrx_fifo_key(bool low_power)
{
    (void)low_power;
    keys++;
    key_priority = task_priority;
    return key_ok;
}

bool afrx_fifo_key_at(bool low_power, uint32_t at)
{
    (void)low_power;
    keys_at++;
    key_at_arg = at;
    if (key_ok) {
        p25_phy_tx_reset_us = at + 15;
    }
    return key_ok;
}

uint32_t afrx_fifo_finish(bool keyed)
{
    finishes++;
    finished_keyed += keyed;
    return 0;
}

/* ======== the signal ======== */

#define MAXL  200
#define MAXA  (SIG_MAX_SYMS * 5 / 3 + 4000)
static uint8_t lane[2][MAXL][33]; // each timeslot's bursts
static int lane_n[2];
static uint8_t expect[2][MAXF][9]; // each timeslot's voice frames sent
static int n_expect[2];
static uint32_t next_frame = 1;
static sig_syms syms;
static int16_t audio[MAXA];
static int audio_n, audio_pos;
static uint32_t seed = 7;
static uint32_t feed_base_ms;

static void lane_put(int ts, const uint8_t b[33])
{
    if (lane_n[ts] < MAXL) {
        memcpy(lane[ts][lane_n[ts]++], b, 33);
    }
}

static void lc_of(uint8_t lc[9], uint8_t flco, uint32_t dst, uint32_t src)
{
    dmr_lc_make(lc, flco, 0, dst, src);
}

// a voice LC header or a terminator; corrupt: two bytes of the Full LC wrong (beyond RS (12,9)'s one), FEC intact
static void lc_burst(int ts, uint8_t dt, uint8_t cc, const uint8_t lc[9], int sync, bool corrupt)
{
    uint8_t full[12], b[33];
    dmr_full_lc_make(lc, (dt == DMR_DT_VOICE_LC_HEADER) ? DMR_MASK_VOICE_LC_HEADER : DMR_MASK_TERMINATOR_LC, full);
    if (corrupt) {
        full[2] ^= 0x5A;
        full[6] ^= 0x0F;
    }
    dmr_burst_data(b, full, cc, dt, sync);
    lane_put(ts, b);
}

static void data_info_burst(int ts, uint8_t dt, uint8_t cc, const uint8_t info[12], int sync)
{
    uint8_t b[33];
    dmr_burst_data(b, info, cc, dt, sync);
    lane_put(ts, b);
}

static void idle_bursts(int ts, int n, uint8_t cc, int sync)
{
    uint8_t info[12] = {0};
    for (int i = 0; i < n; i++) {
        data_info_burst(ts, DMR_DT_IDLE, cc, info, sync);
    }
}

// nsf voice superframes (A with the voice sync of kind, B - E the LC embedded, F null); pi: the EMB's PI bit; no_sync_a:
// the A of this superframe sent with its sync replaced (-1 none); the frames from superframe expect_from on expected
static void voice(int ts, uint8_t cc, const uint8_t lc[9], int nsf, int sync, int pi, int no_sync_a, int expect_burst)
{
    static const uint8_t lcss[5] = {DMR_LCSS_FIRST, DMR_LCSS_CONT, DMR_LCSS_CONT, DMR_LCSS_LAST, DMR_LCSS_SINGLE};
    static const uint8_t null_frag[4] = {0, 0, 0, 0};
    uint8_t frags[4][4], b[33], ambe[3][9];
    dmr_emb_lc_make(lc, frags);
    int burst_no = 0;
    for (int sf = 0; sf < nsf; sf++) {
        for (int pos = 0; pos < 6; pos++, burst_no++) {
            for (int f = 0; f < 3; f++) {
                make_frame(next_frame++, ambe[f]);
                if ((burst_no >= expect_burst) && (n_expect[ts] < MAXF)) {
                    memcpy(expect[ts][n_expect[ts]++], ambe[f], 9);
                }
            }
            if (pos == 0) {
                dmr_burst_voice_sync(b, (const uint8_t(*)[9])ambe, sync);
                if (sf == no_sync_a) { // the middle 48 bits (108 - 155) an EMB-like pattern, no sync near it
                    for (int i = 13; i <= 19; i++) {
                        b[i] = (uint8_t)((i == 13) ? ((b[13] & 0xF0) | 0x06) : (i == 19) ? ((b[19] & 0x0F) | 0x90) : 0x66);
                    }
                }
            } else {
                dmr_burst_voice_emb(b, (const uint8_t(*)[9])ambe, cc, (uint8_t)pi, lcss[pos - 1],
                                    (pos < 5) ? frags[pos - 1] : null_frag);
            }
            lane_put(ts, b);
        }
    }
}

static void signal_reset(void)
{
    lane_n[0] = lane_n[1] = 0;
    n_expect[0] = n_expect[1] = 0;
    sig_reset(&syms);
}

static void render(void)
{
    audio_n = sig_render(&syms, 0.0, SCALE, 0, 150, &seed, audio, MAXA);
    audio_pos = 0;
    feed_base_ms = now_ms;
}

// a repeater's downlink: both timeslots, CACH TC naming each, idle bursts (our colour code) where a lane has none
static void render_bs(int tail_slots)
{
    uint8_t idle[33], info[12] = {0};
    dmr_burst_data(idle, info, channel_cc, DMR_DT_IDLE, DMR_SYNC_BS_DATA);
    int n = (lane_n[0] > lane_n[1]) ? lane_n[0] : lane_n[1];
    sig_gap(&syms, 200);
    for (int j = 0; j < 2 * n; j++) {
        int ts = j & 1;
        sig_bs_slot(&syms, sig_cach(1, ts, 0), ((j >> 1) < lane_n[ts]) ? lane[ts][j >> 1] : idle);
    }
    sig_gap(&syms, SIG_SLOT_SYMS * tail_slots);
    render();
}

// one transmitter (MS, direct mode): lane ts's bursts in that timeslot, the other empty
static void render_ms(int ts, int tail_slots)
{
    sig_gap(&syms, 200);
    for (int j = 0; j < lane_n[ts]; j++) {
        if (ts) {
            sig_gap(&syms, SIG_SLOT_SYMS);
        }
        sig_ms_slot(&syms, lane[ts][j]);
        if (!ts) {
            sig_gap(&syms, SIG_SLOT_SYMS);
        }
    }
    sig_gap(&syms, SIG_SLOT_SYMS * tail_slots);
    render();
}


// the recording's samples fed to the receiver as afrx.c does: 128 at a time, the clock with them, poll() after each
static void feed_to(int upto)
{
    if (upto > audio_n) {
        upto = audio_n;
    }
    while (audio_pos < upto) {
        int n = (upto - audio_pos < 128) ? (upto - audio_pos) : 128;
        ops->samples(&audio[audio_pos], n);
        audio_pos += n;
        now_ms = feed_base_ms + (uint32_t)audio_pos / 8;
        ops->poll();
    }
}

static void feed_all(void)
{
    feed_to(audio_n);
}

// time passing without samples (the recording stopped), poll() every 4 ms
static void idle_ms(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 4) {
        now_ms += 4;
        ops->poll();
    }
}

/* ======== checks ======== */

static void check_frames(int ts, int from, const char *what)
{
    int want = n_expect[ts] - from;
    CHECK(n_decoded == want, "%s: %d voice frames played, expected %d", what, n_decoded, want);
    int n = (n_decoded < want) ? n_decoded : want;
    for (int i = 0; i < n; i++) {
        if (memcmp(decoded[i], expect[ts][from + i], 9)) {
            CHECK(0, "%s: voice frame %d played is not the one sent", what, i);
            break;
        }
    }
}

static void check_heard(int idx, uint8_t flco, uint32_t dst, uint32_t src, int ts, const char *what)
{
    CHECK(n_heard > idx, "%s: %d LCs reported, expected more than %d", what, n_heard, idx);
    if (n_heard <= idx) {
        return;
    }
    dmr_lc_t p;
    dmr_lc_parse(heard[idx].lc, &p);
    CHECK(p.flco == flco, "%s: FLCO %u reported, expected %u", what, p.flco, flco);
    CHECK(p.dst == dst, "%s: destination %u reported, expected %u", what, (unsigned)p.dst, (unsigned)dst);
    CHECK(p.src == src, "%s: source %u reported, expected %u", what, (unsigned)p.src, (unsigned)src);
    CHECK(heard[idx].ts == ts, "%s: timeslot %d reported, expected %d", what, heard[idx].ts, ts);
}

// the whole call shown, played and ended once
static void check_one_call(int ts, uint32_t dst, uint32_t src, const char *what)
{
    check_heard(0, DMR_FLCO_GROUP, dst, src, ts, what);
    CHECK(dmr_soft_stats.calls == 1, "%s: calls %u, expected 1", what, (unsigned)dmr_soft_stats.calls);
    CHECK(beeps_on == 1, "%s: call beeps on %d times, expected 1", what, beeps_on);
    CHECK(plays_prepared == 1, "%s: playback prepared %d times, expected 1", what, plays_prepared);
    CHECK(call_overs == 1, "%s: call over %d times, expected 1", what, call_overs);
    CHECK(beeps_off == 1, "%s: call end beeps %d times, expected 1", what, beeps_off);
    CHECK(plays_ended == 1, "%s: playback ended %d times, expected 1", what, plays_ended);
    for (int i = 0; i < n_heard; i++) {
        CHECK(heard[i].ts == ts, "%s: an LC reported on timeslot %d", what, heard[i].ts);
    }
}

// ended by the terminator, 60 ms after the last voice burst (bursts come every 16 ms here), not by the 150 ms timeout
static void check_ended_by_terminator(const char *what)
{
    uint32_t after = n_decoded ? (call_over_ms - decoded_ms[n_decoded - 1]) : 0;
    CHECK(n_decoded && (after <= 60 + 32), "%s: call over %u ms after the last voice, expected the terminator's 60",
          what, (unsigned)after);
}

static void check_no_call(const char *what)
{
    CHECK(dmr_soft_stats.calls == 0, "%s: calls %u, expected 0", what, (unsigned)dmr_soft_stats.calls);
    CHECK(n_heard == 0, "%s: %d LCs reported, expected none", what, n_heard);
    CHECK(n_decoded == 0, "%s: %d voice frames played, expected none", what, n_decoded);
    CHECK(beeps_on == 0, "%s: call beeps on", what);
}

// what the fakes recorded, the receiver's counters
static void clear_events(void)
{
    n_heard = call_overs = beeps_on = beeps_off = plays_prepared = plays_ended = frames_put = n_decoded = n_sms = 0;
    memset((void *)&dmr_soft_stats, 0, sizeof(dmr_soft_stats));
}

static void start_rx(void)
{
    signal_reset();
    dmr_soft_start();
}

/* ======== receive ======== */

// a group call through a repeater on TS2 (the CACH's TC), TS1 idle: header, 3 superframes, terminator
static void rx_repeater_call(void)
{
    uint8_t lc[9];
    lc_of(lc, DMR_FLCO_GROUP, 3100, 3101234);
    start_rx();
    idle_bursts(1, 2, channel_cc, DMR_SYNC_BS_DATA);
    lc_burst(1, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    voice(1, channel_cc, lc, 3, DMR_SYNC_BS_VOICE, 0, -1, 0);
    lc_burst(1, DMR_DT_TERMINATOR_LC, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    idle_bursts(1, 3, channel_cc, DMR_SYNC_BS_DATA);
    render_bs(4);
    feed_all();
    check_one_call(1, 3100, 3101234, "repeater call");
    check_frames(1, 0, "repeater call");
    check_ended_by_terminator("repeater call");
    CHECK(filter_tg == 3100 && filter_src == 3101234, "repeater call: filter asked for %u from %u", (unsigned)filter_tg,
          (unsigned)filter_src);
    CHECK(dmr_soft_stats.headers == 1 && dmr_soft_stats.terminators == 1, "repeater call: headers %u terminators %u",
          (unsigned)dmr_soft_stats.headers, (unsigned)dmr_soft_stats.terminators);
    CHECK(dmr_soft_stats.emb_lcs == 3, "repeater call: embedded LCs %u, expected 3", (unsigned)dmr_soft_stats.emb_lcs);
    CHECK(dmr_soft_stats.voice_bursts == 18, "repeater call: voice bursts %u, expected 18",
          (unsigned)dmr_soft_stats.voice_bursts);
    CHECK(frames_put == 54, "repeater call: %d frames into the playback, expected 54", frames_put);
    CHECK(dmr_soft_stats.syncs >= 1 && dmr_soft_stats.bursts > 40, "repeater call: syncs %u bursts %u",
          (unsigned)dmr_soft_stats.syncs, (unsigned)dmr_soft_stats.bursts);
    CHECK(!dmr_soft_busy(), "repeater call: still busy after the terminator");
    CHECK(dmr_soft_has_sync(), "repeater call: no sync while the downlink goes on");
    // the burst log (tools over the cable): every burst, the header with its bits, kind and timeslot
    CHECK(dmr_soft_burst_log_n == dmr_soft_stats.bursts, "repeater call: %u bursts logged of %u",
          (unsigned)dmr_soft_burst_log_n, (unsigned)dmr_soft_stats.bursts);
}

// one transmitter in direct mode: MS sync, taken as the channel's timeslot (TS2 here)
static void rx_direct_ms(void)
{
    uint8_t lc[9];
    channel_ts = 1;
    lc_of(lc, DMR_FLCO_GROUP, MY_TG, 1112223);
    start_rx();
    lc_burst(1, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, DMR_SYNC_MS_DATA, false);
    voice(1, channel_cc, lc, 2, DMR_SYNC_MS_VOICE, 0, -1, 0);
    lc_burst(1, DMR_DT_TERMINATOR_LC, channel_cc, lc, DMR_SYNC_MS_DATA, false);
    render_ms(1, 4);
    feed_all();
    check_one_call(1, MY_TG, 1112223, "direct MS");
    check_frames(1, 0, "direct MS");
    check_ended_by_terminator("direct MS");
}

// TDMA direct mode: the timeslot from the sync (TS1 / TS2 patterns), whatever the channel's
static void rx_tdma_direct(void)
{
    for (int ts = 0; ts < 2; ts++) {
        uint8_t lc[9];
        channel_ts = 1 - ts;
        lc_of(lc, DMR_FLCO_GROUP, 77, 4000 + ts);
        clear_events();
        start_rx();
        int dsync = ts ? DMR_SYNC_TS2_DATA : DMR_SYNC_TS1_DATA, vsync = ts ? DMR_SYNC_TS2_VOICE : DMR_SYNC_TS1_VOICE;
        lc_burst(ts, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, dsync, false);
        voice(ts, channel_cc, lc, 2, vsync, 0, -1, 0);
        lc_burst(ts, DMR_DT_TERMINATOR_LC, channel_cc, lc, dsync, false);
        render_ms(ts, 4);
        feed_all();
        check_heard(0, DMR_FLCO_GROUP, 77, 4000 + (uint32_t)ts, ts, ts ? "TDMA TS2" : "TDMA TS1");
        check_frames(ts, 0, ts ? "TDMA TS2" : "TDMA TS1");
        dmr_soft_stop();
    }
}

// no header: the embedded LC (whole at burst E) starts the call, its voice from E on
static void rx_late_entry(void)
{
    uint8_t lc[9];
    lc_of(lc, DMR_FLCO_GROUP, 9, 2620001);
    start_rx();
    voice(0, channel_cc, lc, 3, DMR_SYNC_BS_VOICE, 0, -1, 4);
    lc_burst(0, DMR_DT_TERMINATOR_LC, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    render_bs(4);
    feed_all();
    check_one_call(0, 9, 2620001, "late entry");
    check_frames(0, 0, "late entry");
    check_ended_by_terminator("late entry");
    CHECK(dmr_soft_stats.headers == 0, "late entry: headers %u", (unsigned)dmr_soft_stats.headers);
}

// a voice burst A whose sync is not found (sent without it), its symbols clean: still played as A
static void rx_missed_sync(void)
{
    uint8_t lc[9];
    lc_of(lc, DMR_FLCO_GROUP, 9, 2620002);
    start_rx();
    lc_burst(0, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    voice(0, channel_cc, lc, 3, DMR_SYNC_BS_VOICE, 0, 1, 0);
    lc_burst(0, DMR_DT_TERMINATOR_LC, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    render_bs(4);
    feed_all();
    check_one_call(0, 9, 2620002, "missed sync");
    check_frames(0, 0, "missed sync");
}

// the colour code: another one's call refused with the filter on (header and embedded LC), taken with it off
static void rx_colour_code(void)
{
    uint8_t lc[9];
    lc_of(lc, DMR_FLCO_GROUP, 9, 3000003);
    settings.dmr_cc_ts_filter = DMR_CC_FILTER_PATTERN;
    start_rx();
    lc_burst(0, DMR_DT_VOICE_LC_HEADER, 5, lc, DMR_SYNC_BS_DATA, false);
    voice(0, 5, lc, 2, DMR_SYNC_BS_VOICE, 0, -1, 0);
    lc_burst(0, DMR_DT_TERMINATOR_LC, 5, lc, DMR_SYNC_BS_DATA, false);
    render_bs(4);
    feed_all();
    check_no_call("colour code filtered");
    CHECK(dmr_soft_stats.other_cc >= 2, "colour code filtered: other_cc %u, expected the header's and an EMB's",
          (unsigned)dmr_soft_stats.other_cc);
    dmr_soft_stop();
    clear_events();
    settings.dmr_cc_ts_filter = 0;
    start_rx();
    lc_burst(0, DMR_DT_VOICE_LC_HEADER, 5, lc, DMR_SYNC_BS_DATA, false);
    voice(0, 5, lc, 2, DMR_SYNC_BS_VOICE, 0, -1, 0);
    lc_burst(0, DMR_DT_TERMINATOR_LC, 5, lc, DMR_SYNC_BS_DATA, false);
    render_bs(4);
    feed_all();
    check_one_call(0, 9, 3000003, "colour code not filtered");
    check_frames(0, 0, "colour code not filtered");
}

// the timeslot filter: the other timeslot's call left out; off, heard
static void rx_timeslot_filter(void)
{
    uint8_t lc[9];
    lc_of(lc, DMR_FLCO_GROUP, 9, 3000004);
    settings.dmr_cc_ts_filter = DMR_TS_FILTER_PATTERN;
    channel_ts = 0;
    start_rx();
    lc_burst(1, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    voice(1, channel_cc, lc, 2, DMR_SYNC_BS_VOICE, 0, -1, 0);
    lc_burst(1, DMR_DT_TERMINATOR_LC, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    render_bs(4);
    feed_all();
    check_no_call("timeslot filtered");
    dmr_soft_stop();
    clear_events();
    settings.dmr_cc_ts_filter = 0;
    render(); // the same signal again
    dmr_soft_start();
    feed_all();
    check_one_call(1, 9, 3000004, "timeslot not filtered");
}

// a header whose LC fails its RS (12,9) check (two bytes wrong): refused; the "DMR crc" option off takes it, except
// in hotspot mode
static void rx_bad_crc(void)
{
    uint8_t lc[9];
    lc_of(lc, DMR_FLCO_GROUP, 9, 3000005);
    for (int pass = 0; pass < 3; pass++) {
        option_bits = (pass >= 1) ? BIT_DMR_CRC_IGNORED : 0;
        settingsUsbMode = (pass == 2) ? USB_MODE_HOTSPOT : USB_MODE_CPS;
        clear_events();
        start_rx();
        idle_bursts(0, 1, channel_cc, DMR_SYNC_BS_DATA);
        lc_burst(0, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, DMR_SYNC_BS_DATA, true);
        idle_bursts(0, 4, channel_cc, DMR_SYNC_BS_DATA);
        render_bs(2);
        feed_all();
        if (pass == 1) {
            CHECK(dmr_soft_stats.headers == 1, "bad CRC ignored: headers %u, expected 1",
                  (unsigned)dmr_soft_stats.headers);
            CHECK(dmr_soft_stats.calls == 1, "bad CRC ignored: calls %u, expected 1", (unsigned)dmr_soft_stats.calls);
        } else {
            CHECK(dmr_soft_stats.headers == 0, "bad CRC (pass %d): headers %u, expected 0", pass,
                  (unsigned)dmr_soft_stats.headers);
            CHECK(dmr_soft_stats.calls == 0, "bad CRC (pass %d): calls %u, expected 0", pass,
                  (unsigned)dmr_soft_stats.calls);
        }
        dmr_soft_stop();
    }
}

// the DMR filters (dmr_tg_filter()) refuse the call: not shown; refusing a call followed ends it
static void rx_filtered(void)
{
    uint8_t lc[9];
    lc_of(lc, DMR_FLCO_UNIT, MY_ID, 3000006); // a private call to us: asked with PC_CALL_FLAG
    filter_accept = false;
    start_rx();
    lc_burst(0, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    voice(0, channel_cc, lc, 2, DMR_SYNC_BS_VOICE, 0, -1, 0);
    int split = 0;
    render_bs(2);
    feed_all();
    check_no_call("filtered");
    CHECK(dmr_soft_stats.filtered == 3, "filtered: %u calls filtered, expected 3 (header, 2 embedded LCs)",
          (unsigned)dmr_soft_stats.filtered);
    CHECK(filter_tg == (((uint32_t)PC_CALL_FLAG << 24) | MY_ID), "filtered: asked for %08X, expected the PC flag",
          (unsigned)filter_tg);
    dmr_soft_stop();
    // accepted at the header, refused at the next embedded LC: the call ended there
    clear_events();
    filter_accept = true;
    start_rx();
    lc_burst(0, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    voice(0, channel_cc, lc, 3, DMR_SYNC_BS_VOICE, 0, -1, 0);
    render_bs(2);
    split = (int)((200 + 2 * 3 * SIG_SLOT_SYMS) * 5 / 3); // after the header and the first bursts
    feed_to(split);
    CHECK(dmr_soft_busy(), "filtered later: no call after the header");
    filter_accept = false;
    feed_all();
    CHECK(call_overs == 1, "filtered later: call over %d times, expected 1", call_overs);
    CHECK(!dmr_soft_busy(), "filtered later: call still on");
}

// a talker alias (FLCO 4) embedded in the call: reported for the call played
static void rx_talker_alias(void)
{
    uint8_t lc[9], ta[9] = {4, 0, 0x38, 'V', 'A', '3', 'X', 'Y', 'Z'};
    lc_of(lc, DMR_FLCO_GROUP, 9, 3000007);
    start_rx();
    lc_burst(0, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    voice(0, channel_cc, lc, 1, DMR_SYNC_BS_VOICE, 0, -1, 0);
    voice(0, channel_cc, ta, 1, DMR_SYNC_BS_VOICE, 0, -1, 0);
    lc_burst(0, DMR_DT_TERMINATOR_LC, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    render_bs(4);
    feed_all();
    int found = 0;
    for (int i = 0; i < n_heard; i++) {
        found += !memcmp(heard[i].lc, ta, 9);
    }
    CHECK(found == 1, "talker alias: reported %d times, expected 1", found);
    check_one_call(0, 9, 3000007, "talker alias");
}

// calls on both timeslots, the second over before the first: both counted, the first played, the other not
static void rx_two_calls(void)
{
    uint8_t a[9], b[9];
    lc_of(a, DMR_FLCO_GROUP, 1, 100001);
    lc_of(b, DMR_FLCO_GROUP, 2, 100002);
    start_rx();
    lc_burst(0, DMR_DT_VOICE_LC_HEADER, channel_cc, a, DMR_SYNC_BS_DATA, false);
    voice(0, channel_cc, a, 2, DMR_SYNC_BS_VOICE, 0, -1, 0);
    lc_burst(0, DMR_DT_TERMINATOR_LC, channel_cc, a, DMR_SYNC_BS_DATA, false);
    idle_bursts(1, 1, channel_cc, DMR_SYNC_BS_DATA);
    lc_burst(1, DMR_DT_VOICE_LC_HEADER, channel_cc, b, DMR_SYNC_BS_DATA, false);
    voice(1, channel_cc, b, 1, DMR_SYNC_BS_VOICE, 0, -1, 0);
    lc_burst(1, DMR_DT_TERMINATOR_LC, channel_cc, b, DMR_SYNC_BS_DATA, false);
    render_bs(4);
    int mid = (int)((200 + 2 * 4 * SIG_SLOT_SYMS) * 5 / 3);
    feed_to(mid);
    CHECK(dmr_soft_busy(), "two calls: not busy during the calls");
    feed_all();
    CHECK(dmr_soft_stats.calls == 2, "two calls: calls %u, expected 2", (unsigned)dmr_soft_stats.calls);
    check_frames(0, 0, "two calls");
    for (int i = 0; i < n_heard; i++) {
        CHECK(heard[i].ts == 0, "two calls: an LC of timeslot %d shown, only the one played expected", heard[i].ts);
    }
    CHECK(call_overs == 1, "two calls: call over %d times, expected 1", call_overs);
}

// calls on both timeslots (the TS filter off), the second going on after the first: its voice played from its next
// burst once the first is over, its caller shown from its next embedded LC, as the engine moves to the other timeslot
// (hr_c7000.c "dance between both TS") (audit C-22)
static void rx_slot_takeover(void)
{
    uint8_t a[9], b[9];
    lc_of(a, DMR_FLCO_GROUP, 1, 100001);
    lc_of(b, DMR_FLCO_GROUP, 2, 100002);
    start_rx();
    lc_burst(0, DMR_DT_VOICE_LC_HEADER, channel_cc, a, DMR_SYNC_BS_DATA, false);
    voice(0, channel_cc, a, 2, DMR_SYNC_BS_VOICE, 0, -1, 0);
    lc_burst(0, DMR_DT_TERMINATOR_LC, channel_cc, a, DMR_SYNC_BS_DATA, false); // TS1's 14th burst
    idle_bursts(1, 1, channel_cc, DMR_SYNC_BS_DATA);
    lc_burst(1, DMR_DT_VOICE_LC_HEADER, channel_cc, b, DMR_SYNC_BS_DATA, false);
    voice(1, channel_cc, b, 4, DMR_SYNC_BS_VOICE, 0, -1, 11); // its 12th voice burst the first after TS1's terminator
    lc_burst(1, DMR_DT_TERMINATOR_LC, channel_cc, b, DMR_SYNC_BS_DATA, false);
    render_bs(4);
    feed_all();
    CHECK(dmr_soft_stats.calls == 2, "takeover: calls %u, expected 2", (unsigned)dmr_soft_stats.calls);
    bool first = n_decoded >= n_expect[0];
    for (int i = 0; first && (i < n_expect[0]); i++) {
        first = !memcmp(decoded[i], expect[0][i], 9);
    }
    CHECK(first, "takeover: the first call played");
    bool second = n_decoded == n_expect[0] + n_expect[1];
    for (int i = 0; second && (i < n_expect[1]); i++) {
        second = !memcmp(decoded[n_expect[0] + i], expect[1][i], 9);
    }
    CHECK(second, "takeover: the second call's voice played once the first is over");
    bool shown = false;
    for (int i = 0; i < n_heard; i++) {
        dmr_lc_t p;
        dmr_lc_parse(heard[i].lc, &p);
        shown |= (heard[i].ts == 1) && (p.dst == 2) && (p.src == 100002);
    }
    CHECK(shown, "takeover: the second call's caller shown");
    CHECK((plays_prepared == 2) && (beeps_on == 2) && (plays_ended == 2) && (beeps_off == 2) && (call_overs == 2),
          "takeover: each call's playback and beeps begun and ended");
    CHECK(!dmr_soft_busy(), "takeover: still busy after the terminators");
}

// the call's voice stops without a terminator: the superframe lost, the call over 150 ms after the last voice; the
// recording stopping instead (no bursts at all), 400 ms
static void rx_timeout(void)
{
    uint8_t lc[9];
    lc_of(lc, DMR_FLCO_GROUP, 9, 3000008);
    start_rx();
    lc_burst(0, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, DMR_SYNC_MS_DATA, false);
    voice(0, channel_cc, lc, 2, DMR_SYNC_MS_VOICE, 0, -1, 0);
    lane_n[0] -= 3; // stops after burst C of the second superframe
    n_expect[0] -= 9;
    render_ms(0, 40);
    uint32_t over_ms = 0;
    while ((audio_pos < audio_n) && !call_overs) {
        feed_to(audio_pos + 128);
        over_ms = now_ms;
    }
    // the first burst missing still played (one bad EMB is let through, dmr_soft.c: two in a row end the voice)
    int sent_frames = n_expect[0];
    if (n_decoded == sent_frames + 3) {
        n_decoded -= 3;
    }
    check_frames(0, 0, "timeout");
    n_decoded = (n_decoded == sent_frames) ? n_decoded + 3 : n_decoded;
    CHECK(call_overs == 1, "timeout: call over %d times, expected 1", call_overs);
    uint32_t last = n_decoded ? decoded_ms[n_decoded - 1] : 0;
    CHECK((over_ms - last >= 150) && (over_ms - last <= 150 + 80), "timeout: over %u ms after the last voice, expected "
          "150 (and the 60 ms until a burst is missed)", (unsigned)(over_ms - last));
    CHECK(dmr_soft_stats.emb_bad >= 2, "timeout: bad EMBs %u, expected 2", (unsigned)dmr_soft_stats.emb_bad);
    dmr_soft_stop();
    // the samples stop mid superframe
    clear_events();
    start_rx();
    lc_burst(0, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, DMR_SYNC_MS_DATA, false);
    voice(0, channel_cc, lc, 2, DMR_SYNC_MS_VOICE, 0, -1, 0);
    render_ms(0, 4);
    feed_to((int)((200 + 2 * 9 * SIG_SLOT_SYMS) * 5 / 3));
    CHECK(dmr_soft_busy(), "stopped samples: no call");
    last = decoded_ms[n_decoded - 1];
    while (!call_overs && (now_ms - last < 1000)) {
        idle_ms(4);
    }
    CHECK((now_ms - last >= 400) && (now_ms - last <= 410), "stopped samples: over %u ms after the last voice, "
          "expected 400", (unsigned)(now_ms - last));
}

// PI (privacy) set in the voice's EMB: the HR_C7000 engine drops such bursts and their embedded LC (hr_c7000.c:509-514,
// 843-845) and the receiver shows calls as the engine does: the encrypted voice is not played
static void rx_privacy(void)
{
    uint8_t lc[9];
    lc_of(lc, DMR_FLCO_GROUP, 9, 3000009);
    start_rx();
    voice(0, channel_cc, lc, 3, DMR_SYNC_BS_VOICE, 1, -1, 0);
    lc_burst(0, DMR_DT_TERMINATOR_LC, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    render_bs(4);
    feed_all();
    CHECK(n_decoded == 0, "privacy: %d encrypted voice frames played, expected none", n_decoded);
}

// The same with its voice LC header first, the header's service options saying privacy (ETSI TS 102 361-2 7.2.1):
// the first superframe's burst A (no EMB) not played either
static void rx_privacy_header(void)
{
    uint8_t lc[9];
    dmr_lc_make(lc, DMR_FLCO_GROUP, 0x40, 9, 3000009);
    start_rx();
    lc_burst(0, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    voice(0, channel_cc, lc, 3, DMR_SYNC_BS_VOICE, 1, -1, 0);
    lc_burst(0, DMR_DT_TERMINATOR_LC, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    render_bs(4);
    feed_all();
    CHECK(dmr_soft_stats.headers == 1, "privacy with a header, the header taken: %u, expected 1", (unsigned)dmr_soft_stats.headers);
    CHECK(n_decoded == 0, "privacy, header: %d encrypted voice frames played, expected none", n_decoded);
}

// the playback full (frames dropped), the tone test's counters, the recording tap, every voice burst into the log
static void rx_counters(void)
{
    uint8_t lc[9];
    static const uint8_t tone[9] = {0xCE, 0xA8, 0xFE, 0x83, 0xAC, 0xC4, 0x58, 0x20, 0x0A};
    lc_of(lc, DMR_FLCO_GROUP, 9, 3000010);
    dmr_soft_tone_check = 1;
    dmr_soft_log_all_voice = 1;
    dmr_soft_tap_hold = 1000; // the tap: 999 samples more, then kept
    start_rx();
    lc_burst(0, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    voice(0, channel_cc, lc, 2, DMR_SYNC_BS_VOICE, 0, -1, 0);
    // burst B of the first superframe: its 3 frames the tone test's
    uint8_t ambe[3][9], frag[4];
    uint8_t *b = lane[0][2];
    dmr_embedded(b, frag);
    memcpy(ambe[0], tone, 9);
    memcpy(ambe[1], tone, 9);
    memcpy(ambe[2], tone, 9);
    dmr_burst_voice_emb(b, (const uint8_t(*)[9])ambe, channel_cc, 0, DMR_LCSS_FIRST, frag);
    lc_burst(0, DMR_DT_TERMINATOR_LC, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    render_bs(4);
    int half = (int)((200 + 2 * 7 * SIG_SLOT_SYMS) * 5 / 3);
    feed_to(half);
    play_full = true; // the playback behind from here: the frames dropped
    feed_all();
    for (int f = 0; f < 3; f++) {
        CHECK(dmr_soft_tone_stats[f][0] > 0, "counters: tone test frames at %d: none judged", f);
        CHECK(dmr_soft_tone_stats[f][2] == 1, "counters: frame %d: %u judged the tone, expected 1 (burst B)", f,
              (unsigned)dmr_soft_tone_stats[f][2]);
        CHECK(dmr_soft_tone_stats[f][1] == 0, "counters: frame %d: %u judged bad, expected 0", f,
              (unsigned)dmr_soft_tone_stats[f][1]);
    }
    CHECK(dmr_soft_stats.pcm_drops > 0, "counters: no frames dropped with the playback full");
    CHECK(frames_put + (int)dmr_soft_stats.pcm_drops == 36, "counters: played %d + dropped %u, expected 36",
          frames_put, (unsigned)dmr_soft_stats.pcm_drops);
    CHECK(dmr_soft_tap_n == 999 && dmr_soft_tap_hold == 1, "counters: tap took %u samples (hold %u), expected 999",
          (unsigned)dmr_soft_tap_n, (unsigned)dmr_soft_tap_hold);
    CHECK(!memcmp(dmr_soft_tap, audio, 999 * sizeof(int16_t)), "counters: the tap is not the samples fed");
    // the burst log held: no more entries
    uint32_t logged = dmr_soft_burst_log_n;
    dmr_soft_burst_log_hold = 1;
    render();
    feed_to(2000);
    CHECK(dmr_soft_burst_log_n == logged, "counters: %u bursts logged while held", (unsigned)(dmr_soft_burst_log_n - logged));
}

/* ======== data received ======== */

// an unconfirmed packet (preambles, U_HEAD, Rate 1/2 blocks: dmr_data.c's encoder) received whole: to sms.c
static int data_lane(int ts, const dmr_data_tx_t *tx, uint8_t cc, int sync)
{
    for (int i = 0; i < tx->count; i++) {
        uint8_t info[12];
        const dmr_data_burst_t *d = &tx->burst[i];
        if (d->type == DMR_DT_CSBK) {
            dmr_crc_ccitt_make(d->payload, DMR_MASK_CSBK, info);
        } else if (d->type == DMR_DT_DATA_HEADER) {
            dmr_crc_ccitt_make(d->payload, DMR_MASK_DATA_HEADER, info);
        } else {
            memcpy(info, d->payload, 12);
        }
        data_info_burst(ts, d->type, cc, info, sync);
    }
    return tx->count;
}

static void rx_data(void)
{
    static dmr_data_tx_t tx;
    uint8_t msg[100];
    for (int i = 0; i < (int)sizeof(msg); i++) {
        msg[i] = (uint8_t)(i * 7 + 1);
    }
    // unconfirmed, then a defined short data packet, then one with a block changed (its FEC right, its CRC-32 wrong)
    start_rx();
    CHECK(dmr_data_unconfirmed(&tx, 2, false, DMR_SAP_IP, 2220001, 3330001, msg, 100), "data: not encoded");
    data_lane(1, &tx, channel_cc, DMR_SYNC_BS_DATA);
    idle_bursts(1, 2, channel_cc, DMR_SYNC_BS_DATA);
    CHECK(dmr_data_defined(&tx, 1, true, 0x02, 9, 3330002, msg, 30), "data: defined not encoded");
    data_lane(1, &tx, channel_cc, DMR_SYNC_BS_DATA);
    idle_bursts(1, 2, channel_cc, DMR_SYNC_BS_DATA);
    CHECK(dmr_data_unconfirmed(&tx, 0, false, DMR_SAP_IP, 2220001, 3330003, msg, 40), "data: not encoded");
    tx.burst[2].payload[3] ^= 0x10;
    data_lane(1, &tx, channel_cc, DMR_SYNC_BS_DATA);
    idle_bursts(1, 2, channel_cc, DMR_SYNC_BS_DATA);
    render_bs(2);
    feed_all();
    CHECK(n_sms == 2, "data: %d packets to the messages, expected 2", n_sms);
    if (n_sms >= 1) {
        CHECK(sms[0].ts == 1 && sms[0].p.src == 3330001 && sms[0].p.dst == 2220001 && !sms[0].p.group &&
                  sms[0].p.sap == DMR_SAP_IP && sms[0].p.dpf == DMR_DPF_UNCONFIRMED,
              "data: packet 1 ts %d src %u dst %u group %d sap %u dpf %u", sms[0].ts, (unsigned)sms[0].p.src,
              (unsigned)sms[0].p.dst, sms[0].p.group, sms[0].p.sap, sms[0].p.dpf);
        CHECK(sms[0].p.length == 100 && !memcmp(sms[0].data, msg, 100), "data: packet 1 length %d or its octets wrong",
              sms[0].p.length);
    }
    if (n_sms >= 2) {
        CHECK(sms[1].p.src == 3330002 && sms[1].p.dst == 9 && sms[1].p.group && sms[1].p.dpf == DMR_DPF_DEFINED,
              "data: packet 2 src %u dst %u group %d dpf %u", (unsigned)sms[1].p.src, (unsigned)sms[1].p.dst,
              sms[1].p.group, sms[1].p.dpf);
        CHECK(sms[1].p.length == 30 && !memcmp(sms[1].data, msg, 30), "data: packet 2 length %d or its octets wrong",
              sms[1].p.length);
    }
    CHECK(dmr_soft_stats.data_packets == 2 && dmr_soft_stats.data_crc_bad == 1, "data: packets %u, CRC-32 wrong %u",
          (unsigned)dmr_soft_stats.data_packets, (unsigned)dmr_soft_stats.data_crc_bad);
    CHECK(dmr_soft_stats.data_headers == 3, "data: headers %u, expected 3", (unsigned)dmr_soft_stats.data_headers);
    CHECK(dmr_soft_stats.csbks == 3, "data: CSBKs %u, expected 3 (the preambles)", (unsigned)dmr_soft_stats.csbks);
    CHECK(dmr_soft_data_log_n == 3, "data: %u packets logged, expected 3", (unsigned)dmr_soft_data_log_n);
    const dmr_soft_data_rx_t *e = &dmr_soft_data_log[2];
    CHECK(!e->crc_ok && e->src == 3330003 && e->ts == 1, "data: log 3 crc_ok %u src %u ts %u", e->crc_ok,
          (unsigned)e->src, e->ts);
    e = &dmr_soft_data_log[0];
    CHECK(e->crc_ok && e->length == 100 && e->sap == DMR_SAP_IP && !memcmp(e->data, msg, 64),
          "data: log 1 crc_ok %u length %u sap %u", e->crc_ok, e->length, e->sap);
}

// An LRRP document (#397) in an IPv4 / UDP datagram from src to port, as a data packet on timeslot 1
static void lrrp_packet(const uint8_t *doc, int n, uint16_t port, bool group, uint32_t dst, uint32_t src)
{
    static dmr_data_tx_t tx;
    uint8_t ip[128];
    int length = dmr_ip_udp(ip, (int)sizeof(ip), DMR_IP_RADIO(src), group ? DMR_IP_GROUP(dst) : DMR_IP_RADIO(dst),
                            64, port, doc, n);

    CHECK(dmr_data_unconfirmed(&tx, 1, group, DMR_SAP_IP, dst, src, ip, length), "lrrp: packet not encoded");
    data_lane(1, &tx, channel_cc, DMR_SYNC_BS_DATA);
    idle_bursts(1, 2, channel_cc, DMR_SYNC_BS_DATA);
}

// LRRP (#397): a report's position to Last heard (dmr_location_heard()), never to the text messages; a response
// without a position to neither. Other datagrams to the text messages, which keep only their own ports (sms.c: the
// text and TMS ports): an LRRP request, the report's document to the text port
static void rx_lrrp(void)
{
    // dmr_soft/c/lrrp_test.c: a triggered report, 38.3452 N 0.4810 W; an immediate response, no fix; a request
    static const uint8_t report[] = {0x0D, 0x1A, 0x22, 0x04, 0x00, 0x00, 0x00, 0x01, 0x34, 0x1f, 0xab, 0x08, 0xa5,
                                     0x1e, 0x66, 0x36, 0x89, 0x0f, 0xaf, 0xff, 0xa8, 0x6f, 0xc6, 0x56, 0x87, 0x6C,
                                     0x05, 0x40};
    static const uint8_t no_fix[] = {0x07, 0x05, 0x22, 0x01, 0x2a, 0x37, 0x10};
    static const uint8_t request[] = {0x04, 0x06, 0x22, 0x04, 0x00, 0x00, 0x00, 0x01};

    start_rx();
    lrrp_packet(report, (int)sizeof(report), LRRP_PORT, true, 9, 3330001);
    lrrp_packet(no_fix, (int)sizeof(no_fix), LRRP_PORT, false, 2220001, 3330002);
    lrrp_packet(request, (int)sizeof(request), LRRP_PORT, false, 2220001, 3330003);
    lrrp_packet(report, (int)sizeof(report), DMR_SMS_PORT_TEXT, false, 2220001, 3330004);
    render_bs(2);
    feed_all();
    CHECK(dmr_soft_stats.data_packets == 4, "lrrp: %u packets, expected 4", (unsigned)dmr_soft_stats.data_packets);
    CHECK(n_locations == 1, "lrrp: %d positions, expected the report's", n_locations);
    if (n_locations >= 1) {
        const location_rx_t *l = &locations[0];
        CHECK(l->src == 3330001 && l->dst == 9 && l->group && l->ts == 1 && abs(l->lat - 3834520) <= 1 &&
                  abs(l->lon + 48100) <= 1,
              "lrrp: the report from %u to %u group %d ts %u at %ld %ld", (unsigned)l->src, (unsigned)l->dst, l->group,
              l->ts, (long)l->lat, (long)l->lon);
    }
    CHECK(n_sms == 2 && sms[0].p.src == 3330003 && sms[1].p.src == 3330004,
          "lrrp: %d packets to the text messages, expected the request and the text port's", n_sms);
}

// what is not taken: Rate 3/4 and Rate 1 blocks, a confirmed packet's header, a header with its CRC wrong, a block
// without a header, a packet whose blocks stop coming, a burst whose FEC fails
static void rx_data_refused(void)
{
    static dmr_data_tx_t tx;
    uint8_t msg[40] = {1, 2, 3}, info[12];
    start_rx();
    memset(info, 0x5A, sizeof(info));
    data_info_burst(0, DMR_DT_RATE_34, channel_cc, info, DMR_SYNC_BS_DATA);
    data_info_burst(0, DMR_DT_RATE_1, channel_cc, info, DMR_SYNC_BS_DATA);
    data_info_burst(0, DMR_DT_RATE_12, channel_cc, info, DMR_SYNC_BS_DATA); // no header before it
    uint8_t head[10] = {0x03, 0x40, 0, 0, 9, 0, 0, 1, 0x82, 0}; // DPF confirmed
    dmr_crc_ccitt_make(head, DMR_MASK_DATA_HEADER, info);
    data_info_burst(0, DMR_DT_DATA_HEADER, channel_cc, info, DMR_SYNC_BS_DATA);
    dmr_crc_ccitt_make(head, DMR_MASK_CSBK, info); // a header with the CSBK's mask: its CRC wrong
    data_info_burst(0, DMR_DT_DATA_HEADER, channel_cc, info, DMR_SYNC_BS_DATA);
    // a packet's header and first block, then 300 ms of idle, then the next packet
    CHECK(dmr_data_unconfirmed(&tx, 0, false, DMR_SAP_IP, 1, 2, msg, 40), "data refused: not encoded");
    data_info_burst(0, DMR_DT_DATA_HEADER, channel_cc, tx.burst[0].payload, DMR_SYNC_BS_DATA); // its CRC missing
    data_lane(0, &(dmr_data_tx_t){.count = 2, .burst = {tx.burst[0], tx.burst[1]}}, channel_cc, DMR_SYNC_BS_DATA);
    idle_bursts(0, 5, channel_cc, DMR_SYNC_BS_DATA);
    data_lane(0, &tx, channel_cc, DMR_SYNC_BS_DATA);
    // a data burst whose BPTC cannot be corrected
    uint8_t b[33];
    dmr_burst_data(b, info, channel_cc, DMR_DT_RATE_12, DMR_SYNC_BS_DATA);
    for (int i = 0; i < 12; i++) {
        b[i] ^= 0xFF;
    }
    lane_put(0, b);
    idle_bursts(0, 2, channel_cc, DMR_SYNC_BS_DATA);
    render_bs(2);
    feed_all();
    CHECK(dmr_soft_stats.data_other == 3, "data refused: other kinds %u, expected 3 (Rate 3/4, Rate 1, confirmed)",
          (unsigned)dmr_soft_stats.data_other);
    CHECK(dmr_soft_stats.data_fec_bad >= 3, "data refused: FEC / header CRC wrong %u, expected 3",
          (unsigned)dmr_soft_stats.data_fec_bad);
    CHECK(dmr_soft_stats.data_lost == 1, "data refused: lost %u, expected 1", (unsigned)dmr_soft_stats.data_lost);
    CHECK(n_sms == 1 && dmr_soft_stats.data_packets == 1, "data refused: %d packets taken, expected 1 (the last)",
          n_sms);
}

/* ======== transmit ======== */

typedef struct {
    uint8_t b[33];
    int block; // its FIFO block
} txb_t;
static txb_t txb[200];
static int n_txb, zero_blocks;

// the FIFO as 144-symbol blocks: a burst (6 guard symbols, 132, 6) or an empty one
static void parse_fifo(void)
{
    n_txb = zero_blocks = 0;
    CHECK(fifo_n % 144 == 0, "the FIFO has %d symbols, not whole blocks", fifo_n);
    for (int k = 0; k + 144 <= fifo_n; k += 144) {
        const uint8_t *d = &fifo[k];
        int any = 0;
        for (int i = 0; i < 144; i++) {
            any |= d[i];
        }
        if (!any) {
            zero_blocks++;
            continue;
        }
        int guard = 0;
        for (int i = 0; i < 6; i++) {
            guard |= d[i] | d[138 + i];
        }
        CHECK(!guard, "block %d: symbols in the guard time", k / 144);
        txb_t *t = &txb[n_txb++];
        memset(t->b, 0, 33);
        for (int i = 0; i < 132; i++) {
            t->b[i >> 2] |= (uint8_t)((d[6 + i] & 3) << (6 - 2 * (i & 3)));
        }
        t->block = k / 144;
    }
}

static int sync_of(const uint8_t b[33])
{
    return dmr_sync_kind(dmr_burst_middle(b), 0);
}

// a data burst: its colour code and data type, the 12 info bytes
static bool data_of(const uint8_t b[33], uint8_t *cc, uint8_t *dt, uint8_t info[12])
{
    return dmr_slot_type(b, cc, dt) && dmr_bptc196(b, info);
}

// the voice call in txb[]: header, superframes, terminator; the LC; returns the voice bursts
static int check_tx_call(uint8_t flco, uint32_t dst, uint32_t src, const char *what, int *gps_sfs)
{
    static const uint8_t lcss_want[5] = {DMR_LCSS_FIRST, DMR_LCSS_CONT, DMR_LCSS_CONT, DMR_LCSS_LAST,
                                         DMR_LCSS_SINGLE};
    uint8_t cc, dt, info[12];
    CHECK(n_txb >= 8, "%s: %d bursts sent", what, n_txb);
    if (n_txb < 8) {
        return 0;
    }
    CHECK(sync_of(txb[0].b) == DMR_SYNC_MS_DATA, "%s: the header's sync %d, expected MS data", what, sync_of(txb[0].b));
    CHECK(data_of(txb[0].b, &cc, &dt, info) && cc == channel_cc && dt == DMR_DT_VOICE_LC_HEADER,
          "%s: the header's colour code %u, data type %u", what, cc, dt);
    CHECK(dmr_full_lc_check(info, DMR_MASK_VOICE_LC_HEADER), "%s: the header's LC fails its check", what);
    dmr_lc_t p;
    dmr_lc_parse(info, &p);
    CHECK(p.flco == flco && p.dst == dst && p.src == src, "%s: header LC flco %u dst %u src %u, expected %u %u %u",
          what, p.flco, (unsigned)p.dst, (unsigned)p.src, flco, (unsigned)dst, (unsigned)src);
    const uint8_t *t = txb[n_txb - 1].b;
    CHECK(sync_of(t) == DMR_SYNC_MS_DATA && data_of(t, &cc, &dt, info) && dt == DMR_DT_TERMINATOR_LC &&
              dmr_full_lc_check(info, DMR_MASK_TERMINATOR_LC),
          "%s: the last burst is not a terminator with LC", what);
    dmr_lc_parse(info, &p);
    CHECK(p.dst == dst && p.src == src, "%s: terminator LC dst %u src %u", what, (unsigned)p.dst, (unsigned)p.src);
    int voice_bursts = n_txb - 2;
    CHECK(voice_bursts % 6 == 0, "%s: %d voice bursts, not whole superframes", what, voice_bursts);
    dmr_emb_lc elc;
    dmr_emb_lc_reset(&elc);
    int lcs = 0, gps = 0;
    for (int i = 0; i < voice_bursts; i++) {
        const uint8_t *b = txb[1 + i].b;
        int pos = i % 6;
        if (pos == 0) {
            CHECK(sync_of(b) == DMR_SYNC_MS_VOICE, "%s: voice burst %d (A) sync %d, expected MS voice", what, i,
                  sync_of(b));
            continue;
        }
        uint8_t ecc, pi, lcss, frag[4], lc[9];
        CHECK(dmr_emb(b, &ecc, &pi, &lcss) && ecc == channel_cc && pi == 0 && lcss == lcss_want[pos - 1],
              "%s: voice burst %d's EMB cc %u pi %u lcss %u, expected lcss %u", what, i, ecc, pi, lcss,
              lcss_want[pos - 1]);
        dmr_embedded(b, frag);
        if (pos == 5) {
            CHECK(!frag[0] && !frag[1] && !frag[2] && !frag[3], "%s: burst F %d without the null fragment", what, i);
        } else if (dmr_emb_lc_add(&elc, lcss, frag, lc)) {
            dmr_lc_parse(lc, &p);
            if (p.flco == 8) {
                gps++;
            } else {
                lcs++;
                CHECK(p.flco == flco && p.dst == dst && p.src == src, "%s: embedded LC flco %u dst %u src %u", what,
                      p.flco, (unsigned)p.dst, (unsigned)p.src);
            }
        }
    }
    CHECK(lcs + gps == voice_bursts / 6, "%s: %d embedded LCs whole, expected one a superframe (%d)", what, lcs + gps,
          voice_bursts / 6);
    if (gps_sfs) {
        *gps_sfs = gps;
    }
    // each burst in its own timeslot: ours, then the other empty
    for (int i = 0; i < n_txb; i++) {
        CHECK(txb[i].block == 2 * i, "%s: burst %d in block %d, expected %d", what, i, txb[i].block, 2 * i);
    }
    return voice_bursts;
}

static void tx_start(void)
{
    signal_reset();
    dmr_soft_start();
    dmr_soft_ptt(true);
    n_encoded = 0;
}

// the frames of the voice bursts sent: the mic's in order, then the silence frame to the superframe's end
static void check_tx_frames(int voice_bursts, const char *what)
{
    static const uint8_t silence[9] = {0xB9, 0xE8, 0x81, 0x52, 0x61, 0x73, 0x00, 0x2A, 0x6B}; // AMBE+2 silence
    int k = 0;
    for (int i = 0; i < voice_bursts; i++) {
        uint8_t ambe[3][9], want[9];
        dmr_voice_frames(txb[1 + i].b, ambe);
        for (int f = 0; f < 3; f++, k++) {
            if (k < n_encoded) {
                make_frame(0x8000u + (uint32_t)k, want);
            } else {
                memcpy(want, silence, 9);
            }
            if (memcmp(ambe[f], want, 9)) {
                CHECK(0, "%s: frame %d sent is not %s", what, k, (k < n_encoded) ? "the one encoded" : "silence");
                return;
            }
        }
    }
    CHECK(k >= n_encoded && k - n_encoded < 18, "%s: %d frames sent for %d encoded", what, k, n_encoded);
}

// direct mode: a group call of 40 frames (the PTT released mid superframe), then the FIFO received again
static void tx_direct(void)
{
    tx_start();
    ptt_frames = 40;
    ops->transmit();
    parse_fifo();
    int vb = check_tx_call(DMR_FLCO_GROUP, MY_TG, MY_ID, "direct", NULL);
    CHECK(vb == 18, "direct: %d voice bursts, expected 18 (40 frames, 3 superframes)", vb);
    check_tx_frames(vb, "direct");
    CHECK(keys == 1 && keys_at == 0, "direct: keyed %d times (at a time %d), expected once at once", keys, keys_at);
    CHECK(finishes == 1 && finished_keyed == 1, "direct: finished %d (keyed %d)", finishes, finished_keyed);
    CHECK(gate_on == 1 && gate_off == 1, "direct: the PA gate on %d off %d, expected once each", gate_on, gate_off);
    CHECK(dmr_soft_tx_stats[0] == 1 && dmr_soft_tx_stats[1] == (uint32_t)n_txb && dmr_soft_tx_stats[2] == 40,
          "direct: tx stats %u %u %u", (unsigned)dmr_soft_tx_stats[0], (unsigned)dmr_soft_tx_stats[1],
          (unsigned)dmr_soft_tx_stats[2]);
    CHECK(dmr_soft_tx_realigned == 0, "direct: realigned %u without underruns", (unsigned)dmr_soft_tx_realigned);
    // the same FIFO received (dibit 00 in the empty blocks and the guard: a +1 carrier, as the modem sends)
    channel_ts = 1;
    ops->rx_init();
    sig_reset(&syms);
    sig_gap(&syms, 200);
    sig_dibits(&syms, fifo, fifo_n);
    sig_gap(&syms, SIG_SLOT_SYMS * 4);
    render();
    feed_all();
    check_heard(0, DMR_FLCO_GROUP, MY_TG, MY_ID, 1, "direct loopback");
    CHECK(dmr_soft_stats.calls == 1 && call_overs == 1, "direct loopback: calls %u, call over %d",
          (unsigned)dmr_soft_stats.calls, call_overs);
    CHECK(n_decoded == 3 * vb, "direct loopback: %d frames played, expected %d", n_decoded, 3 * vb);
    check_ended_by_terminator("direct loopback");
    for (int i = 0; i < n_decoded && i < 3 * vb; i++) {
        uint8_t ambe[3][9];
        dmr_voice_frames(txb[1 + i / 3].b, ambe);
        if (memcmp(decoded[i], ambe[i % 3], 9)) {
            CHECK(0, "direct loopback: frame %d played is not the one sent", i);
            break;
        }
    }
}

// the encoder takes nearly all of the CPU: not above the UI's priority, or the PTT's release waits (#575). The keying
// and the rest of the transmission at the task's own
static void tx_encoder_priority(void)
{
    tx_start();
    ptt_frames = 40;
    encode_priority_max = 0;
    ops->transmit();
    CHECK(n_encoded == 40, "encoder priority: %d frames encoded, expected 40", n_encoded);
    CHECK(encode_priority_max <= UI_PRIORITY, "encoder priority: encoded at %u, above the UI's %u",
          (unsigned)encode_priority_max, (unsigned)UI_PRIORITY);
    CHECK(key_priority == AFRX_PRIORITY, "encoder priority: keyed at %u, expected %u", (unsigned)key_priority,
          (unsigned)AFRX_PRIORITY);
    CHECK(task_priority == AFRX_PRIORITY, "encoder priority: %u after the transmission, expected %u",
          (unsigned)task_priority, (unsigned)AFRX_PRIORITY);
}

// a private call (FLCO 3), with the GPS Info LC in every other superframe (TA Tx APRS, a position known), the FIFO
// slow to empty at first, an underrun in the middle: one empty block more, the bursts in their timeslot again
static void tx_private_gps(void)
{
    trxTalkGroupOrPcId = ((uint32_t)PC_CALL_FLAG << 24) | 7654321;
    ta_flag = TA_TX_APRS;
    settings.location_lat = 0x12345678;
    tx_start();
    ptt_frames = 3 * 6 * 4;
    underrun_at = 30;
    room_tight_ms = now_ms + 20;
    ops->transmit();
    parse_fifo();
    // the realigning block: the bursts after it one block later (FIFO order), on the air in their timeslot again
    CHECK(dmr_soft_tx_realigned == 1, "private: realigned %u, expected 1", (unsigned)dmr_soft_tx_realigned);
    int moved = -1;
    for (int i = 0; i < n_txb; i++) {
        if (txb[i].block != 2 * i) {
            moved = i;
            break;
        }
    }
    CHECK(moved > 0, "private: no burst after an extra block");
    for (int i = (moved > 0) ? moved : n_txb; i < n_txb; i++) {
        txb[i].block--; // as on the air (the underrun's zeros in place of the extra block)
    }
    int gps = 0;
    int vb = check_tx_call(DMR_FLCO_UNIT, 7654321, MY_ID, "private", &gps);
    CHECK(vb == 24, "private: %d voice bursts, expected 24", vb);
    CHECK(gps == 2, "private: %d GPS Info LCs, expected 2 (superframes 1 and 3)", gps);
    check_tx_frames(vb, "private");
}

// the transmitter cannot be keyed: no terminator, the FIFO finished unkeyed
static void tx_key_fails(void)
{
    key_ok = false;
    tx_start();
    ptt_frames = 30;
    ops->transmit();
    parse_fifo();
    CHECK(keys == 1, "key fails: keyed %d times, expected 1", keys);
    CHECK(finishes == 1 && finished_keyed == 0, "key fails: finished %d (keyed %d)", finishes, finished_keyed);
    for (int i = 0; i < n_txb; i++) {
        uint8_t cc, dt, info[12];
        CHECK(!(data_of(txb[i].b, &cc, &dt, info) && dt == DMR_DT_TERMINATOR_LC), "key fails: a terminator sent");
    }
}

// the engine transmits (dmr_soft_tx 0): resumed, keyed for the PTT, waited for until done
static void tx_engine(void)
{
    dmr_soft_tx = 0;
    tx_start();
    ptt_frames = 0;
    ptt_until_ms = now_ms + 200;
    engine_busy_polls = 5;
    ops->transmit();
    CHECK(engine_resumes == 1 && engine_tx_on == 1 && engine_tx_off == 1, "engine: resumed %d on %d off %d",
          engine_resumes, engine_tx_on, engine_tx_off);
    CHECK(engine_busy_polls == 0, "engine: not waited for its end");
    CHECK(now_ms >= ptt_until_ms, "engine: returned before the PTT was released");
    CHECK(tx_resets == 0 && prepares == 0, "engine: the software FIFO used");
    CHECK(ops->tx_ready(), "engine: not ready");
}

// a repeater's downlink followed (BS bursts with our colour code), then the time line it gives
static uint32_t downlink(int slots)
{
    start_rx();
    idle_bursts(0, slots, channel_cc, DMR_SYNC_BS_DATA);
    idle_bursts(1, slots, channel_cc, DMR_SYNC_BS_DATA);
    render_bs(0);
    feed_all();
    // our timeslot's (TS1) bursts' symbol 0 on the air at 200 + 12 + 288 j symbols, as received (10 samples of the
    // receive filter): its time modulo 60 ms
    double s = 10 + (200 + 12) * 5.0 / 3.0;
    return rx_start_us + (uint32_t)(s * 125.0);
}

// repeater mode: transmitting on the repeater's time line (our burst's symbol 0 dmr_soft_rmo_lead_us before the
// repeater's of our timeslot, as received, a whole number of 60 ms later, at least 40 ms ahead)
static void tx_repeater(void)
{
    device.trxDMRModeTx = DMR_MODE_RMO;
    uint32_t ts1_us = downlink(10);
    CHECK(ops->tx_ready(), "repeater: not ready with the downlink followed");
    dmr_soft_ptt(true);
    n_encoded = 0;
    ptt_frames = 20;
    uint32_t t_plan = systime_get_us();
    ops->transmit();
    CHECK(keys_at == 1 && keys == 0, "repeater: keyed at a time %d, at once %d; expected the first", keys_at, keys);
    int32_t d = (int32_t)(key_at_arg + (uint32_t)dmr_soft_rmo_lead_us - ts1_us);
    int32_t m = ((d % 60000) + 60000) % 60000;
    CHECK((m < 70) || (m > 60000 - 70), "repeater: reset at %u: %d us off the repeater's TS1 bursts (mod 60 ms) less "
          "the lead", (unsigned)key_at_arg, (m > 30000) ? m - 60000 : m);
    int32_t ahead = (int32_t)(key_at_arg - t_plan);
    CHECK(ahead >= 40000 && ahead < 100000, "repeater: reset %d us ahead, expected 40 - 100 ms", ahead);
    CHECK(dmr_soft_rmo_stats[1] == 1, "repeater: transmissions on the time line %u", (unsigned)dmr_soft_rmo_stats[1]);
    CHECK(gate_at_calls == 1 && gate_at_arg == p25_phy_tx_reset_us + (uint32_t)dmr_soft_rmo_pa_us,
          "repeater: the PA gate at %u, expected the reset + %d", (unsigned)gate_at_arg, (int)dmr_soft_rmo_pa_us);
    CHECK(dmr_soft_rmo_stats[3] == p25_phy_tx_reset_us - key_at_arg, "repeater: lateness %u",
          (unsigned)dmr_soft_rmo_stats[3]);
    parse_fifo();
    int vb = check_tx_call(DMR_FLCO_GROUP, MY_TG, MY_ID, "repeater", NULL);
    CHECK(vb == 12, "repeater: %d voice bursts, expected 12", vb);
    // our timeslot TS2: 30 ms later on the line
    channel_ts = 1;
    ts1_us = downlink(10);
    dmr_soft_ptt(true);
    n_encoded = 0;
    ops->transmit();
    d = (int32_t)(key_at_arg + (uint32_t)dmr_soft_rmo_lead_us - ts1_us - 30000);
    m = ((d % 60000) + 60000) % 60000;
    CHECK((m < 70) || (m > 60000 - 70), "repeater TS2: reset %d us off the repeater's TS2 bursts less the lead",
          (m > 30000) ? m - 60000 : m);
    // keyed fails: nothing sent after the header
    key_ok = false;
    downlink(10);
    dmr_soft_ptt(true);
    n_encoded = 0;
    ops->transmit();
    parse_fifo();
    CHECK(n_txb == 1 && n_encoded == 0, "repeater unkeyed: %d bursts, %d frames encoded; expected the header only",
          n_txb, n_encoded);
}

// repeater mode, no downlink: the wake-up (CSBK BS_Dwn_Act from us), again every 600 ms, failed after the codeplug's
// attempts; the PTT pressed again starts over
static void tx_wake(void)
{
    device.trxDMRModeTx = DMR_MODE_RMO;
    wake_attempts = 2;
    start_rx();
    dmr_soft_ptt(true);
    CHECK(ops->tx_ready(), "wake: not ready for the first wake-up");
    ops->transmit();
    CHECK(dmr_soft_rmo_stats[0] == 1 && tx_begins == 1 && tx_ends == 1, "wake: wake-ups %u, begins %d, ends %d",
          (unsigned)dmr_soft_rmo_stats[0], tx_begins, tx_ends);
    parse_fifo();
    CHECK(n_txb == 1, "wake: %d bursts sent, expected 1", n_txb);
    uint8_t cc, dt, info[12];
    CHECK(n_txb >= 1 && data_of(txb[0].b, &cc, &dt, info) && dt == DMR_DT_CSBK && cc == channel_cc &&
              sync_of(txb[0].b) == DMR_SYNC_MS_DATA && dmr_crc_ccitt_check(info, DMR_MASK_CSBK),
          "wake: not a CSBK with our colour code and its CRC");
    // ETSI TS 102 361-2: BS_Dwn_Act, CSBKO 0x38 with the last block bit, FID 0, the BS address all ones, ours
    static const uint8_t want[10] = {0xB8, 0, 0, 0, 0xFF, 0xFF, 0xFF, (MY_ID >> 16) & 0xFF, (MY_ID >> 8) & 0xFF,
                                     MY_ID & 0xFF};
    CHECK(!memcmp(info, want, 10), "wake: CSBK %02X %02X .. %02X %02X %02X", info[0], info[1], info[7], info[8], info[9]);
    CHECK(gate_off >= 1, "wake: the PA gate not off after it");
    CHECK(!ops->tx_ready(), "wake: ready again at once");
    now_ms += 600;
    CHECK(ops->tx_ready(), "wake: not ready 600 ms later");
    ops->transmit();
    now_ms += 600;
    ops->transmit();
    CHECK(dmr_soft_rmo_stats[0] == 3, "wake: wake-ups %u, expected 3", (unsigned)dmr_soft_rmo_stats[0]);
    now_ms += 600;
    ops->transmit(); // more than the attempts: failed
    CHECK(dmr_soft_wake_failed && dmr_soft_rmo_stats[2] == 1, "wake: failed %d (%u)", dmr_soft_wake_failed,
          (unsigned)dmr_soft_rmo_stats[2]);
    now_ms += 600;
    CHECK(!ops->tx_ready(), "wake: ready once failed");
    dmr_soft_ptt(true); // pressed again
    CHECK(!dmr_soft_wake_failed && ops->tx_ready(), "wake: the PTT pressed again did not start over");
    // the physical layer busy: no burst out
    begin_rc = -1;
    int ends = tx_ends;
    ops->transmit();
    CHECK(tx_ends == ends, "wake: ended a transmission that never began");
}

/* ======== data sent ======== */

static dmr_data_tx_t dtx;

static void make_data(int len)
{
    static uint8_t msg[300];
    for (int i = 0; i < len; i++) {
        msg[i] = (uint8_t)(0xA0 ^ i);
    }
    dmr_data_unconfirmed(&dtx, 2, false, DMR_SAP_IP, 5550001, MY_ID, msg, len);
}

// direct mode: the bursts (more than the 12 put before keying), keyed at once, received again whole
static void tx_data(void)
{
    make_data(150);
    CHECK(dtx.count > 12, "data: %d bursts, expected more than 12", dtx.count);
    CHECK(!dmr_soft_send_data(&dtx), "data: taken with the receiver stopped");
    start_rx();
    CHECK(dmr_soft_send_data(&dtx), "data: refused");
    CHECK(afrx_data_calls == 1 && dmr_soft_data_busy(), "data: not asked of the task (%d)", afrx_data_calls);
    CHECK(!dmr_soft_send_data(&dtx), "data: a second taken while the first is pending");
    level_busy_ms = now_ms + 50;
    ops->data();
    CHECK(!dmr_soft_data_busy() && !dmr_soft_data_failed(), "data: busy %d failed %d after sending",
          dmr_soft_data_busy(), dmr_soft_data_failed());
    CHECK(tx_begins == 1 && tx_ends == 1 && tx_pads == 1, "data: begins %d ends %d pads %d", tx_begins, tx_ends,
          tx_pads);
    parse_fifo();
    CHECK(n_txb == dtx.count, "data: %d bursts sent, expected %d", n_txb, dtx.count);
    for (int i = 0; i < n_txb && i < dtx.count; i++) {
        uint8_t cc, dt, info[12];
        bool ok = data_of(txb[i].b, &cc, &dt, info) && (cc == channel_cc) && (dt == dtx.burst[i].type) &&
                  (sync_of(txb[i].b) == DMR_SYNC_MS_DATA) && (txb[i].block == 2 * i);
        if (dt == DMR_DT_CSBK) {
            ok = ok && dmr_crc_ccitt_check(info, DMR_MASK_CSBK) && !memcmp(info, dtx.burst[i].payload, 10);
        } else if (dt == DMR_DT_DATA_HEADER) {
            ok = ok && dmr_crc_ccitt_check(info, DMR_MASK_DATA_HEADER) && !memcmp(info, dtx.burst[i].payload, 10);
        } else {
            ok = ok && !memcmp(info, dtx.burst[i].payload, 12);
        }
        CHECK(ok, "data: burst %d not as asked (type %u)", i, dtx.burst[i].type);
    }
    // received again
    ops->rx_init();
    sig_reset(&syms);
    sig_gap(&syms, 200);
    sig_dibits(&syms, fifo, fifo_n);
    sig_gap(&syms, SIG_SLOT_SYMS * 4);
    render();
    feed_all();
    CHECK(n_sms == 1 && sms[0].p.length == 150 && sms[0].p.src == MY_ID && sms[0].p.dst == 5550001,
          "data loopback: %d packets (length %d)", n_sms, n_sms ? sms[0].p.length : 0);
}

// cancelled before sending; the physical layer busy; the FIFO never empties; the receiver stopped with one pending;
// what dmr_soft_send_data() refuses
static void tx_data_fails(void)
{
    make_data(20);
    start_rx();
    dmr_soft_send_data(&dtx);
    dmr_soft_data_cancel();
    ops->data();
    CHECK(dmr_soft_data_failed() && !dmr_soft_data_busy(), "data cancel: failed %d busy %d", dmr_soft_data_failed(),
          dmr_soft_data_busy());
    dmr_soft_send_data(&dtx);
    begin_rc = -1;
    ops->data();
    CHECK(dmr_soft_data_failed(), "data begin fails: not failed");
    begin_rc = 0;
    dmr_soft_send_data(&dtx);
    level_busy_ms = now_ms + 60000;
    ops->data();
    CHECK(dmr_soft_data_failed(), "data FIFO stuck: not failed");
    CHECK(now_ms - (level_busy_ms - 60000) >= 5000, "data FIFO stuck: gave up before 5 s");
    level_busy_ms = 0;
    dmr_soft_send_data(&dtx);
    dmr_soft_stop();
    CHECK(dmr_soft_data_failed() && !dmr_soft_data_busy() && !dmr_soft_running(), "data stop: failed %d busy %d",
          dmr_soft_data_failed(), dmr_soft_data_busy());
    CHECK(call_overs == 1, "data stop: the call shown not ended (%d)", call_overs);
    start_rx();
    dtx.count = 0;
    CHECK(!dmr_soft_send_data(&dtx), "data: no bursts taken");
    dtx.count = DMR_DATA_TX_MAX + 1;
    CHECK(!dmr_soft_send_data(&dtx), "data: too many bursts taken");
}

// repeater mode: woken first (asked again once it answers), failed without a repeater; with the downlink, on its
// time line
static void tx_data_repeater(void)
{
    device.trxDMRModeTx = DMR_MODE_RMO;
    wake_attempts = 0;
    make_data(20);
    start_rx();
    dmr_soft_send_data(&dtx);
    ops->data();
    CHECK(dmr_soft_rmo_stats[0] == 1 && afrx_data_calls == 2 && dmr_soft_data_busy(),
          "data repeater: wake-ups %u, asked %d, busy %d", (unsigned)dmr_soft_rmo_stats[0], afrx_data_calls,
          dmr_soft_data_busy());
    now_ms += 600;
    ops->data(); // no answer, attempts used up
    CHECK(dmr_soft_data_failed() && !dmr_soft_data_busy(), "data repeater: failed %d busy %d", dmr_soft_data_failed(),
          dmr_soft_data_busy());
    uint32_t ts1_us = downlink(10);
    CHECK(dmr_soft_send_data(&dtx), "data repeater: refused");
    ops->data();
    CHECK(tx_begins_at == 1 && !dmr_soft_data_failed(), "data repeater: begun at a time %d, failed %d", tx_begins_at,
          dmr_soft_data_failed());
    int32_t m = (((int32_t)(begin_at + (uint32_t)dmr_soft_rmo_lead_us - ts1_us) % 60000) + 60000) % 60000;
    CHECK((m < 70) || (m > 60000 - 70), "data repeater: begun %d us off the repeater's TS1 bursts less the lead",
          (m > 30000) ? m - 60000 : m);
    CHECK(pa_later_on >= 1 && gate_at_arg == p25_phy_tx_reset_us + (uint32_t)dmr_soft_rmo_pa_us,
          "data repeater: the PA gate at %u", (unsigned)gate_at_arg);
}

// the engine sends the data (dmr_soft_tx 0): its bursts handed over, waited for; aborted when too long
static void tx_data_engine(void)
{
    dmr_soft_tx = 0;
    make_data(20);
    start_rx();
    dmr_soft_send_data(&dtx);
    hrc_done_after = 3;
    engine_busy_polls = 2;
    ops->data();
    CHECK(hrc_sent == 1 && hrc_count == dtx.count && hrc_types[0] == DMR_DT_CSBK, "data engine: sent %d count %d",
          hrc_sent, hrc_count);
    CHECK(!dmr_soft_data_failed() && !dmr_soft_data_busy() && engine_resumes == 1, "data engine: failed %d busy %d",
          dmr_soft_data_failed(), dmr_soft_data_busy());
    dmr_soft_send_data(&dtx);
    hrc_done_after = -1; // never done: aborted after 5 s
    ops->data();
    CHECK(hrc_aborts == 1 && dmr_soft_data_failed(), "data engine: aborts %d failed %d", hrc_aborts,
          dmr_soft_data_failed());
    dmr_soft_send_data(&dtx);
    hrc_done_after = 0;
    hrc_failed = true;
    ops->data();
    CHECK(dmr_soft_data_failed(), "data engine: its failure not passed on");
}

// more bursts than the engine takes (DMR_DATA_BURSTS_MAX, 12; dmr_soft_send_data() takes up to 34): refused, nothing
// handed to it, and nothing written past its arrays of 12 (the sanitizers see that)
static void tx_data_engine_long(void)
{
    dmr_soft_tx = 0;
    make_data(150);
    start_rx();
    CHECK(dmr_soft_send_data(&dtx), "data engine long: refused by dmr_soft_send_data()");
    ops->data();
    CHECK(dmr_soft_data_failed() && hrc_sent == 0, "data engine long: failed %d, handed over %d",
          dmr_soft_data_failed(), hrc_sent);
}

/* ======== the rest of the interface ======== */

static void api(void)
{
    CHECK(dmr_soft_wanted(), "api: not wanted on a DMR channel");
    settingsUsbMode = USB_MODE_HOTSPOT;
    CHECK(!dmr_soft_wanted(), "api: wanted in hotspot mode");
    settingsUsbMode = USB_MODE_CPS;
    dmr_soft_enabled = 0;
    CHECK(!dmr_soft_wanted(), "api: wanted while disabled");
    dmr_soft_enabled = 1;
    CHECK(!dmr_soft_running() && !dmr_soft_has_sync() && !dmr_soft_busy() && !dmr_soft_transmitting(),
          "api: something before starting");
    dmr_soft_start();
    CHECK(dmr_soft_running(), "api: not running");
    CHECK(ops->bw == AFREC_BW_FLAT && ops->precise_clock && ops->overlay == OVERLAY_AMBE && ops->play,
          "api: the recording not as DMR needs it");
    CHECK(!dmr_soft_transmitting(), "api: transmitting before the PTT");
    dmr_soft_ptt(true);
    CHECK(dmr_soft_transmitting(), "api: not transmitting with the PTT");
    dmr_soft_ptt(false);
    CHECK(ops->end_call, "api: no end_call");
    // a call on, then ended by end_call() (transmitting, stopping)
    uint8_t lc[9];
    lc_of(lc, DMR_FLCO_GROUP, 9, 1);
    signal_reset();
    lc_burst(0, DMR_DT_VOICE_LC_HEADER, channel_cc, lc, DMR_SYNC_BS_DATA, false);
    voice(0, channel_cc, lc, 1, DMR_SYNC_BS_VOICE, 0, -1, 0);
    render_bs(0);
    feed_all();
    CHECK(dmr_soft_busy() && dmr_soft_has_sync(), "api: busy %d sync %d during a call", dmr_soft_busy(),
          dmr_soft_has_sync());
    ops->end_call();
    CHECK(!dmr_soft_busy() && call_overs == 1, "api: end_call left the call on (%d)", call_overs);
    dmr_soft_stop();
    CHECK(!dmr_soft_running() && !dmr_soft_busy(), "api: still running after stop");
    dmr_soft_stop(); // stopped twice: nothing more
    CHECK(call_overs == 2, "api: call over %d times, expected 2 (end_call, the first stop)", call_overs);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0); // each FAIL line out before a sanitizer stops it (_IOLBF: buffered on Windows)
    static const struct {
        const char *name;
        void (*fn)(void);
    } list[] = {
        {"rx_repeater_call", rx_repeater_call},
        {"rx_direct_ms", rx_direct_ms},
        {"rx_tdma_direct", rx_tdma_direct},
        {"rx_late_entry", rx_late_entry},
        {"rx_missed_sync", rx_missed_sync},
        {"rx_colour_code", rx_colour_code},
        {"rx_timeslot_filter", rx_timeslot_filter},
        {"rx_bad_crc", rx_bad_crc},
        {"rx_filtered", rx_filtered},
        {"rx_talker_alias", rx_talker_alias},
        {"rx_two_calls", rx_two_calls},
        {"rx_slot_takeover", rx_slot_takeover},
        {"rx_timeout", rx_timeout},
        {"rx_privacy", rx_privacy},
        {"rx_privacy_header", rx_privacy_header},
        {"rx_counters", rx_counters},
        {"rx_data", rx_data},
        {"rx_lrrp", rx_lrrp},
        {"rx_data_refused", rx_data_refused},
        {"tx_direct", tx_direct},
        {"tx_encoder_priority", tx_encoder_priority},
        {"tx_private_gps", tx_private_gps},
        {"tx_key_fails", tx_key_fails},
        {"tx_engine", tx_engine},
        {"tx_repeater", tx_repeater},
        {"tx_wake", tx_wake},
        {"tx_data", tx_data},
        {"tx_data_fails", tx_data_fails},
        {"tx_data_repeater", tx_data_repeater},
        {"tx_data_engine", tx_data_engine},
        {"tx_data_engine_long", tx_data_engine_long},
        {"api", api},
    };
    if (argc < 2) {
        printf("usage: dmr_soft <scenario>\n");
        return 2;
    }
    for (unsigned i = 0; i < sizeof(list) / sizeof(list[0]); i++) {
        if (!strcmp(argv[1], list[i].name)) {
            list[i].fn();
            printf("END %d\n", failures);
            return failures ? 1 : 0;
        }
    }
    printf("no scenario %s\n", argv[1]);
    return 2;
}
