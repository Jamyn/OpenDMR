// The software receivers' task (src/services/afrx.c) on the PC: the modem's recording a model of its two 32 ms halves
// (a half not read before the next one is written is lost), the receiver, the playback and the transmit FIFO faked
// and recorded. What is checked comes from afrx.c's header and afrx.h: every half to the receiver in order, the
// halves that went by unread counted, the PTT's transmission with the recording and the playback off and back, the
// samples' clock to some us with precise_clock.
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "modem.h"
#include "vocoder.h"
#include "p25_phy.h"
#include "afrx.h"
#include "scenario.h"

// afrx.c's counters over the cable: [1] the recording not started again after a transmission, [2] transmissions
extern volatile uint32_t afrx_debug[5];

/* ---- time and the task ---- */

static uint32_t now_us = 1000000;
static TaskFunction_t task_fn;
static int tasks_created;
static bool in_task;
static jmp_buf task_exit;
static uint32_t end_us;
static void (*world)(void); // the scenario's doing at each of the task's waits

TickType_t xTaskGetTickCount(void) { return (TickType_t)(now_us / 1000); }
uint32_t systime_get_us(void) { return now_us++; } // a call takes a microsecond: the task's watch for a half ends

TaskHandle_t xTaskCreateStatic(TaskFunction_t code, const char *const name, const configSTACK_DEPTH_TYPE depth,
                               void *const arg, UBaseType_t priority, StackType_t *const stack, StaticTask_t *const tcb)
{
    (void)name, (void)depth, (void)arg, (void)priority, (void)stack;
    task_fn = code;
    tasks_created++;
    return (TaskHandle_t)tcb;
}

static char log_text[8192]; // what the task and the calls did, in order
static void note(const char *what)
{
    if (strlen(log_text) + strlen(what) + 2 < sizeof(log_text)) {
        strcat(log_text, what);
        strcat(log_text, " ");
    }
}

void vTaskDelay(const TickType_t ticks)
{
    now_us = (now_us / 1000 + ticks) * 1000; // on the tick
    if (in_task) {
        if (world) {
            world();
        }
        if (now_us >= end_us) {
            longjmp(task_exit, 1);
        }
    }
}

static void run_task(uint32_t ms)
{
    end_us = now_us + ms * 1000;
    in_task = true;
    if (setjmp(task_exit) == 0) {
        task_fn(NULL);
    }
    in_task = false;
}

/* ---- the recording: two halves of 256 samples, 32 ms each ---- */

static bool recording, rec_start_fails;
static int last_given; // the half samples() had last, this recording
static uint32_t rec_bw, rec_start_us;
static int rec_next;      // the next half to give (1: the first)
static bool rec_quarter;  // its first quarter given already
static bool quarters;     // the first quarter given while the modem writes the second
static int lost_halves;
static bool rec_parts;    // afrec_start(): the half being written read as it comes (afrx_ops_t.read_parts)
static int rec_parts_n;   // ... its samples given already
static uint32_t rec_seen_us; // when the reader last saw the selector toggle (p25_phy.c sw_seen_us)
static int rec_switches;  // toggles seen since the start, up to 2 (sw_changes): parts from the second on
static bool rec_skip;     // the half being written given up (early_skip)
static uint32_t given_upto; // the samples given since the recording's start (the clock of the latest one)
volatile uint32_t afrec_half_us;
static uint32_t half_end_at(int k) { return rec_start_us + 32000u * (uint32_t)k; }
// read_parts (p25_phy.c afrec_read()): the half being written as it comes, the samples written 2 ms before the time
// its toggle was seen, 8 or more at a time; none before the second toggle seen, given up 30 ms after the last one
#define PARTS_LATE_US 2000
#define PARTS_MIN     8
#define LATE_US       30000

bool afrec_start(uint32_t bw, bool parts)
{
    note("afrec_start");
    rec_parts = parts;
    if (rec_start_fails) {
        return false;
    }
    recording = true;
    rec_bw = bw;
    rec_start_us = now_us + 1234; // the modem's halves out of step with the ticks
    rec_next = 1;
    rec_quarter = false;
    rec_parts_n = 0;
    rec_switches = 0;
    rec_skip = false;
    given_upto = 0;
    last_given = 0;
    return true;
}

void afrec_stop(void)
{
    note("afrec_stop");
    recording = false;
}

// The modem's half selector (FM_ADDR_SW): it toggles as each half is finished, nothing more; a reader that misses an
// even number of toggles sees none, and takes the half after them
static int finished_halves(void) { return (int)((now_us - rec_start_us) / 32000); }
static bool toggled(void) { return (finished_halves() & 1) != ((rec_next - 1) & 1); }

bool afrec_half_switched(void) { return recording && (now_us >= rec_start_us) && toggled(); }

int afrec_read(int16_t out[256], bool *half_end)
{
    if (!recording || (now_us < rec_start_us)) {
        return 0;
    }
    int latest = finished_halves();
    if (toggled()) { // the newest finished half; the ones before it since the last read written over
        if (latest > rec_next) {
            lost_halves += latest - rec_next;
            rec_next = latest;
            rec_quarter = false;
            rec_parts_n = 0;
        }
        int n = rec_quarter ? 128 : (256 - rec_parts_n);
        for (int i = 0; i < n; i++) {
            out[i] = (int16_t)rec_next;
        }
        *half_end = true;
        afrec_half_us = now_us;
        given_upto = 256u * (uint32_t)rec_next;
        rec_next++;
        rec_quarter = false;
        rec_parts_n = 0;
        rec_seen_us = now_us;
        rec_switches += rec_switches < 2;
        rec_skip = false;
        return n;
    }
    if (rec_parts) {
        uint32_t since = now_us - rec_seen_us;
        if ((rec_switches < 2) || rec_skip || (since < PARTS_LATE_US)) {
            return 0;
        }
        if (since >= LATE_US) {
            rec_skip = true;
            return 0;
        }
        int avail = (int)((since - PARTS_LATE_US) / 125);
        avail = (avail > 256) ? 256 : avail;
        if (avail - rec_parts_n < PARTS_MIN) {
            return 0;
        }
        int n = avail - rec_parts_n;
        for (int i = 0; i < n; i++) {
            out[i] = (int16_t)rec_next;
        }
        *half_end = false;
        rec_parts_n = avail;
        given_upto = 256u * (uint32_t)(rec_next - 1) + (uint32_t)avail;
        return n;
    }
    // no toggle: the half being written is the next one only if none went by (p25_phy.c gives a late one up)
    if (quarters && !rec_quarter && (latest == rec_next - 1) && (now_us >= half_end_at(rec_next) - 16000)) {
        for (int i = 0; i < 128; i++) {
            out[i] = (int16_t)rec_next;
        }
        *half_end = false;
        rec_quarter = true;
        return 128;
    }
    return 0;
}

/* ---- the receiver ---- */

static int got_halves[2000]; // the half each call of samples() had
static int got_n[2000];
static int got_calls;
static long got_samples;
static uint32_t decode_us; // the receiver's time per call
static int rx_inits, polls, end_calls, transmits, datas, tx_ready_calls, tx_ready_after;
static bool samples_while_transmitting;
static uint32_t late_max_us; // the longest from a sample's recording to the receiver (the first of each read)
static volatile uint32_t st_halves, st_missed, st_busy_max, st_busy_sum;

static void rx_init(void)
{
    note("rx_init");
    rx_inits++;
}

static void samples(int16_t *x, int n)
{
    check("a half given after the one before it", x[0] >= last_given);
    last_given = x[0];
    if (got_calls < 2000) {
        got_halves[got_calls] = x[0];
        got_n[got_calls] = n;
    }
    got_calls++;
    got_samples += n;
    uint32_t late = now_us - (rec_start_us + (given_upto - (uint32_t)n + 1u) * 125u);
    late_max_us = (late > late_max_us) ? late : late_max_us;
    samples_while_transmitting = samples_while_transmitting || afrx_transmitting();
    now_us += decode_us;
}

static void poll(void) { polls++; }
static void end_call(void)
{
    note("end_call");
    end_calls++;
}

static void transmit(void)
{
    note("transmit");
    transmits++;
    check("transmitting: afrx_transmitting()", afrx_transmitting());
    while (afrx_ptt_held()) {
        vTaskDelay(1);
    }
    note("released");
}

static bool tx_ready(void)
{
    tx_ready_calls++;
    return tx_ready_calls > tx_ready_after;
}

static void data(void)
{
    note("data");
    datas++;
}

static int16_t play_frames[4][VOICE_PLAY_SAMPLES];
static const voice_play_cfg_t play = {.frames = &play_frames[0][0], .count = 4, .start = 2};

static afrx_ops_t ops = {
    .bw = AFREC_BW_NXDN,
    .overlay = OVERLAY_M17,
    .play = &play,
    .rx_init = rx_init,
    .samples = samples,
    .poll = poll,
    .end_call = end_call,
    .transmit = transmit,
    .tx_ready = tx_ready,
    .precise_clock = false,
    .data = data,
    .stats = {&st_halves, &st_missed, &st_busy_max, &st_busy_sum},
};

/* ---- below: the playback, the overlay, the transmit FIFO, the mic ---- */

static const voice_play_cfg_t *playing;
void voice_play_start(const voice_play_cfg_t *cfg)
{
    note("voice_start");
    playing = cfg;
}
void voice_play_stop(void)
{
    note("voice_stop");
    playing = NULL;
}

static int claimed = OVERLAY_NONE;
void overlay_claim(int which)
{
    note("claim");
    claimed = which;
}
void overlay_release(int which)
{
    note("release");
    if (claimed == which) {
        claimed = OVERLAY_NONE;
    }
}

static uint32_t mod_scale = MODEM_MOD_SCALE_ONE;
void modem_set_mod_scale(uint32_t scale)
{
    note(scale == MODEM_MOD_SCALE_ONE ? "scale_one" : "scale");
    mod_scale = scale;
}
void sound_mic_start(void) { note("mic_start"); }
void soundStopMicCapture(void) { note("mic_stop"); }
volatile uint32_t p25_phy_tx_underrun;
// The transmit FIFO (p25_phy.c), its level in dibits: the transmit timeslot interrupt every 30 ms takes a whole block
// (144 dibits, TX_BLOCK_DIBITS) into the modem's other half, which sends it during the next 30 ms; one that finds less
// than a block sends zeros and counts an underrun (p25_phy.c next_block()). Interrupts from the fill to tx_end().
#define TX_BLOCK_DIBITS (P25_PHY_BLOCK_BYTES * 4)
#define ISR_US          30000
#define ISR_PHASE_US    7000 // the first interrupt after the fill
static uint32_t fifo_level, fifo_filled_us, isr_next;
static bool fifo_keyed;
static uint32_t tx_end_us;
static uint32_t isr_at(uint32_t k) { return fifo_filled_us + ISR_PHASE_US + k * ISR_US; } // the k-th, from 0
static void isr_run(void)
{
    while (fifo_keyed && (isr_at(isr_next) <= now_us)) {
        if (fifo_level >= TX_BLOCK_DIBITS) {
            fifo_level -= TX_BLOCK_DIBITS;
        } else {
            p25_phy_tx_underrun++;
        }
        isr_next++;
    }
}
static void fifo_fill(uint32_t dibits)
{
    fifo_level = dibits;
    fifo_filled_us = now_us;
    isr_next = 0;
    fifo_keyed = true;
}
static int key_result;
static bool key_low_power;
static uint32_t key_at;
void p25_phy_tx_reset(void) { note("tx_reset"); }
int p25_phy_tx_begin(bool low_power)
{
    note("tx_begin");
    key_low_power = low_power;
    return key_result;
}
int p25_phy_tx_begin_at(bool low_power, uint32_t at)
{
    key_at = at;
    return p25_phy_tx_begin(low_power);
}
void p25_phy_tx_pad(void) { note("tx_pad"); }
uint32_t p25_phy_tx_level(void)
{
    isr_run();
    return fifo_level;
}
void p25_phy_tx_end(void)
{
    isr_run();
    fifo_keyed = false;
    note("tx_end");
    tx_end_us = now_us;
}

/* ---- the scenarios ---- */

static void setup(void)
{
    log_text[0] = 0;
}

static bool logged(const char *seq) { return strstr(log_text, seq) != NULL; }

// Started: the recording first, then the overlay, the receiver's state and its playback; again with the same
// receiver: running; another one: refused; stopped: the playback and the recording off, the call ended, the overlay
// given back; a receiver whose recording cannot start is not started
static void a_start_stop(void)
{
    afrx_ops_t other = ops;
    rec_start_fails = true;
    check("the recording not started: refused", !afrx_start(&ops));
    check("the recording not started: not running", !afrx_running(&ops));
    check_int("the recording not started: the overlay not claimed", claimed, OVERLAY_NONE);
    rec_start_fails = false;
    log_text[0] = 0;
    check("started", afrx_start(&ops));
    check("started in order", logged("afrec_start claim rx_init voice_start"));
    check_int("its recording's bandwidth", rec_bw, AFREC_BW_NXDN);
    check_int("its overlay claimed", claimed, OVERLAY_M17);
    check("the playback its own", playing == &play);
    check("running", afrx_running(&ops) && !afrx_running(&other));
    check("started again: running", afrx_start(&ops));
    check_int("started again: not set up again", rx_inits, 1);
    check("another receiver while it runs: refused", !afrx_start(&other));
    check_int("the task created once", tasks_created, 1);
    log_text[0] = 0;
    afrx_stop();
    check("stopped in order", logged("voice_stop afrec_stop end_call release"));
    check("stopped: not running", !afrx_running(&ops));
    check_int("stopped: the overlay given back", claimed, OVERLAY_NONE);
    log_text[0] = 0;
    afrx_stop();
    check("stopped again: nothing", log_text[0] == 0);

    other.play = NULL; // a receiver without playback or call end
    other.end_call = NULL;
    other.overlay = OVERLAY_AMBE;
    log_text[0] = 0;
    check("another receiver once stopped", afrx_start(&other));
    check("without playback: none started", !logged("voice_start"));
    afrx_stop();
    check_int("its overlay given back", claimed, OVERLAY_NONE);
    check_int("the task created once", tasks_created, 1);
    int n = got_calls;
    run_task(200);
    check_int("stopped: no halves to a receiver", got_calls, n);
}

// Every half to the receiver in order, whole (its quarters too), its poll after; the halves counted, the receiver's
// time measured
static void a_halves(void)
{
    quarters = true;
    decode_us = 700;
    afrx_start(&ops);
    run_task(1000);
    check("halves given", got_calls > 50);
    check_int("no half lost", lost_halves, 0);
    bool in_order = true;
    long samples_of_half = 0;
    int whole = 0;
    for (int i = 0; i < got_calls; i++) {
        samples_of_half += got_n[i];
        if ((i + 1 == got_calls) || (got_halves[i + 1] != got_halves[i])) {
            whole += samples_of_half == 256;
            in_order = in_order && ((i + 1 == got_calls) || (got_halves[i + 1] == got_halves[i] + 1));
            samples_of_half = 0;
        }
    }
    check("each half once, in order", in_order && (got_halves[0] == 1));
    check_int("each half whole (a quarter and the rest)", whole, (int)st_halves);
    check("quarters given", got_calls > (int)st_halves);
    check_int("halves counted", (long)st_halves, got_halves[got_calls - 1]);
    check_int("none missed", (long)st_missed, 0);
    check("polled every few ms", polls >= 1000 / 4 - 2);
    check("the receiver's time: its longest", (st_busy_max >= 700) && (st_busy_max < 720));
    check("the receiver's time: summed", (st_busy_sum >= 700u * (uint32_t)got_calls) &&
                                             (st_busy_sum < 720u * (uint32_t)got_calls));
    afrx_stop();
}

// The task late (the receiver took 100 ms on a half): the halves that went by unread counted, the clock started again
static int stalls;
static uint32_t stall_us = 100000;
static void stall_once(int16_t *x, int n)
{
    samples(x, n);
    if ((x[0] == 10) && !stalls++) {
        now_us += stall_us;
    }
}

static void a_missed(void)
{
    afrx_ops_t slow = ops;
    slow.samples = stall_once;
    afrx_start(&slow);
    run_task(1000);
    check("halves lost to the stall", lost_halves >= 2);
    check_int("the halves that went by unread counted", (long)st_missed, lost_halves);
    check_int("each half read counted", (long)st_halves, got_calls);
    afrx_stop();
}

// Late by two halves exactly: the selector toggled twice, seen as not at all; the halves lost still counted (by the
// time), the next one read whole after them. Two stalls 2 ms apart: the half after them read at another point of the
// 4 ms poll than half 10 was
static void missed_even(uint32_t stall)
{
    afrx_ops_t slow = ops;
    slow.samples = stall_once;
    stall_us = stall;
    afrx_start(&slow);
    run_task(1000);
    check_int("two halves lost, the selector back where it was", lost_halves, 2);
    check_int("the halves that went by unread counted", (long)st_missed, lost_halves);
    int after = -1;
    for (int i = 0; (i + 1 < got_calls) && (i + 1 < 2000); i++) {
        after = (got_halves[i] == 10) ? got_halves[i + 1] : after;
    }
    check_int("after half 10: half 13, whole", after, 13);
    afrx_stop();
}

static void a_missed_even(void) { missed_even(68000); }
static void a_missed_early(void) { missed_even(70000); }

// The PTT: once the receiver is ready to transmit (receiving meanwhile), its call ended, the playback and the
// recording off, its transmission until the PTT is released, then the recording, its state and the playback again;
// the transmission's time not counted as halves missed
static uint32_t ptt_on_us, ptt_off_us;
static void ptt_world(void)
{
    if ((now_us >= ptt_on_us) && (now_us < ptt_on_us + 1000)) {
        afrx_ptt(true);
    }
    if (now_us >= ptt_off_us) {
        afrx_ptt(false);
    }
}

static void a_ptt(void)
{
    tx_ready_after = 3;
    afrx_start(&ops);
    ptt_on_us = now_us + 300000;
    ptt_off_us = now_us + 2300000;
    world = ptt_world;
    log_text[0] = 0;
    run_task(3000);
    check_int("one transmission", transmits, 1);
    check("the receiver asked until ready", tx_ready_calls >= 4);
    check("in order", logged("end_call voice_stop afrec_stop transmit released afrec_start rx_init voice_start"));
    check("receiving until ready, not while transmitting", !samples_while_transmitting);
    check_int("no halves missed for the transmission", (long)st_missed, 0);
    check("halves after it", got_halves[got_calls - 1] > 10);
    check("the PTT released: not transmitting", !afrx_transmitting() && !afrx_ptt_held());
    check_int("transmissions counted", (long)afrx_debug[2], 1);
    check_int("the recording started again", (long)afrx_debug[1], 0);

    // the recording failing to start again after a transmission: counted, the receiver set up again anyway
    rec_start_fails = true;
    ptt_on_us = now_us + 100000;
    ptt_off_us = now_us + 300000;
    int inits = rx_inits;
    run_task(500);
    check_int("the recording not started again: counted", (long)afrx_debug[1], 1);
    check_int("the receiver set up again", rx_inits, inits + 1);
    rec_start_fails = false;
    world = NULL;
    afrx_ptt(true);
    afrx_stop();
    check("stopped: the PTT no longer held", !afrx_ptt_held());
    afrx_ptt(false);
}

// A data transmission: the receiver's data() once, as a transmission (the recording off and back); none without one
static void a_data(void)
{
    afrx_start(&ops);
    run_task(100);
    log_text[0] = 0;
    afrx_data();
    run_task(100);
    check_int("data sent once", datas, 1);
    check_int("no voice transmission", transmits, 0);
    check("as a transmission", logged("end_call voice_stop afrec_stop data afrec_start rx_init voice_start"));
    afrx_stop();

    afrx_ops_t no_data = ops;
    no_data.data = NULL;
    afrx_start(&no_data);
    afrx_data();
    run_task(100);
    check_int("a receiver without data: nothing sent", datas, 1);
    afrx_stop();
}

static int next_datas;
static void next_data(void)
{
    note("next data");
    next_datas++;
}

// A data request still waiting for tx_ready() (a repeater that does not answer) when its receiver stops: not the next
// receiver's to send. M17's data() (m17_radio.c) has no tx_ready() and keys the transmitter whatever is pending
static void a_data_stale(void)
{
    tx_ready_after = 1000000;
    afrx_start(&ops);
    afrx_data();
    run_task(100);
    check_int("waiting for tx_ready(): nothing sent", datas, 0);
    afrx_stop();

    afrx_ops_t next = ops;
    next.tx_ready = NULL;
    next.data = next_data;
    afrx_start(&next);
    run_task(100);
    check_int("the next receiver sends no data it was not asked for", next_datas, 0);
    afrx_stop();
}

// The samples' clock: none before 3 halves; then the end of each sample, from the earliest of the halves' ends seen.
// Polled every 4 ms: late by the polling, at most 4 ms; with precise_clock to some us
static long clock_error(void)
{
    uint32_t us;
    int k = rec_next - 1; // the last half read
    if ((k < 1) || !afrx_sample_us((uint32_t)(256 * k - 1) * 16, &us)) {
        return -1000000;
    }
    return (long)(int32_t)(us - half_end_at(k));
}

static void a_clock(void)
{
    afrx_start(&ops);
    uint32_t us;
    run_task(70);
    check("two halves: no clock yet", !afrx_sample_us(0, &us));
    run_task(1000);
    long late = clock_error();
    char line[96];
    snprintf(line, sizeof(line), "polled: the last sample's end within 4 ms (%ld us late)", late);
    check(line, (late >= 0) && (late <= 4000));
    afrx_stop();

    afrx_ops_t precise = ops;
    precise.precise_clock = true;
    afrx_start(&precise);
    run_task(1000);
    long error = clock_error();
    snprintf(line, sizeof(line), "precise clock: the last sample's end to some us (%ld us)", error);
    check(line, (error >= 0) && (error <= 50));
    check_int("precise clock: no half lost", lost_halves, 0);
    afrx_stop();
}

// #485 read_parts: polled every 1 ms, the half being written read as it comes (afrec_start(bw, true), at its start and
// after each transmission), not in halves; every half still whole and in order, counted, the clock from the halves'
// ends within the 1 ms poll
static void a_parts(void)
{
    afrx_ops_t parts = ops;
    parts.read_parts = true;
    check("started", afrx_start(&parts));
    check("the recording asked in parts", rec_parts);
    polls = 0;
    run_task(100);
    late_max_us = 0; // from the fourth half: not the first read, behind by the start's wait
    run_task(900);
    char line[120];
    snprintf(line, sizeof(line), "polled every 1 ms: %d polls in 1 s", polls);
    check(line, polls >= 990);
    bool in_order = true;
    int samples_of_half = 0, whole = 0;
    for (int i = 0; i < got_calls; i++) {
        samples_of_half += got_n[i];
        if ((i + 1 == got_calls) || (got_halves[i + 1] != got_halves[i])) {
            whole += samples_of_half == 256;
            in_order = in_order && ((i + 1 == got_calls) || (got_halves[i + 1] == got_halves[i] + 1));
            samples_of_half = 0;
        }
    }
    check("each half once, in order", in_order && (got_halves[0] == 1));
    check_int("each half whole, in its parts", whole, (int)st_halves);
    snprintf(line, sizeof(line), "read in parts: %d reads for %d halves", got_calls, (int)st_halves);
    check(line, got_calls >= 8 * (int)st_halves);
    check("at least 8 samples a read", got_n[0] >= 8);
    check_int("no half lost", lost_halves, 0);
    check_int("none missed", (long)st_missed, 0);
    long late = clock_error();
    snprintf(line, sizeof(line), "the last sample's end within the 1 ms poll (%ld us late)", late);
    check(line, (late >= 0) && (late <= 1100));

    // after a transmission: in parts again
    rec_parts = false;
    afrx_data();
    run_task(100);
    check_int("data sent", datas, 1);
    check("after a transmission: the recording asked in parts again", rec_parts);
    afrx_stop();

    // with precise_clock too (dmr_soft.c): the halves' ends watched, the clock to some us
    afrx_ops_t both = parts;
    both.precise_clock = true;
    afrx_start(&both);
    int calls = got_calls;
    long halves0 = (long)st_halves;
    run_task(1000);
    long error = clock_error();
    snprintf(line, sizeof(line), "in parts with the precise clock: the last sample's end to some us (%ld us)", error);
    check(line, (error >= 0) && (error <= 50));
    check("in parts with the precise clock: read in parts", got_calls - calls >= 8 * ((long)st_halves - halves0));
    check_int("in parts with the precise clock: no half lost", lost_halves, 0);
    check_int("in parts with the precise clock: none missed", (long)st_missed, 0);
    afrx_stop();

    // a receiver without it: whole halves (and their quarters), polled every 4 ms, up to a half late
    afrx_start(&ops);
    check("without read_parts: whole halves asked", !rec_parts);
    polls = 0;
    late_max_us = 0;
    run_task(1000);
    snprintf(line, sizeof(line), "without read_parts: polled every 4 ms (%d polls in 1 s)", polls);
    check(line, (polls >= 245) && (polls <= 255));
    snprintf(line, sizeof(line), "without read_parts: a half's first sample 32 ms late or more (%ld us)",
             (long)late_max_us);
    check(line, late_max_us >= 32000);
    afrx_stop();
}

// read_parts' latency: each sample to the receiver some 3 ms after its recording (2 ms behind the modem, the 1 ms
// poll, 8 samples at least), the half's last samples too
static void a_parts_latency(void)
{
    afrx_ops_t parts = ops;
    parts.read_parts = true;
    afrx_start(&parts);
    run_task(100);
    late_max_us = 0; // from the fourth half: not the start
    run_task(900);
    char line[120];
    snprintf(line, sizeof(line), "each sample to the receiver within 4 ms of its recording: %ld us",
             (long)late_max_us);
    check(line, late_max_us <= 4000);
    afrx_stop();
}

// The transmit FIFO for the receivers that transmit through it: prepared (the mic, the FIFO, the deviation), keyed,
// finished (padded, sent out, the deviation and the mic back), its underruns returned
static void a_fifo(void)
{
    afrx_fifo_prepare(900);
    check("prepared: the mic, the FIFO, the deviation", logged("mic_start tx_reset scale"));
    check_int("the deviation set", mod_scale, 900);
    key_result = 0;
    check("keyed", afrx_fifo_key(true) && key_low_power);
    check("keyed at a time", afrx_fifo_key_at(false, 123456) && !key_low_power && (key_at == 123456));
    key_result = -1;
    check("the physical layer busy: not keyed", !afrx_fifo_key(false));

    fifo_fill(TX_BLOCK_DIBITS * 20);
    p25_phy_tx_underrun = 2;
    log_text[0] = 0;
    // the 2 before, and the two interrupts in the 60 ms wait that find the FIFO empty
    check_int("finished: its underruns", afrx_fifo_finish(true), 4);
    check("finished: padded, sent out, the transmitter off", logged("tx_pad tx_end scale_one mic_stop"));
    // under a block left once the 20th interrupt took the last one into the modem; the transmitter off 60 ms after
    // that (+ the 5 ms poll that saw it)
    uint32_t drained_us = isr_at(19);
    char line[120];
    snprintf(line, sizeof(line), "finished: the transmitter off 60-66 ms after the last block went to the modem: %ld us",
             (long)tx_end_us - (long)drained_us);
    check(line, (tx_end_us >= drained_us + 60000) && (tx_end_us <= drained_us + 66000));
    check_int("finished: the deviation as calibrated", mod_scale, MODEM_MOD_SCALE_ONE);

    // one short of giving up (9 underruns): still waited for, the FIFO sent out and its two empty interrupts counted
    fifo_fill(TX_BLOCK_DIBITS * 20);
    p25_phy_tx_underrun = 9;
    uint32_t t9 = now_us;
    check_int("9 underruns: waited for, its underruns", afrx_fifo_finish(true), 11);
    check("9 underruns: the FIFO sent out first (20 blocks, 600 ms)", now_us - t9 >= 600000);

    // the stream broken down already (10 underruns): not waited for, the blocks left not sent
    fifo_fill(TX_BLOCK_DIBITS * 20);
    p25_phy_tx_underrun = 10;
    uint32_t t0 = now_us;
    check("10 underruns already: given up", afrx_fifo_finish(true) >= 10);
    check("10 underruns already: the FIFO not waited for, 60 ms only", now_us - t0 < 61000);

    log_text[0] = 0;
    check_int("never keyed: nothing to send", afrx_fifo_finish(false), 0);
    check("never keyed: the deviation and the mic back only", !logged("tx_pad") && !logged("tx_end") &&
                                                                   logged("scale_one mic_stop"));
}

static const scenario_t scenarios[] = {
    {"a_start_stop", a_start_stop},
    {"a_halves", a_halves},
    {"a_missed", a_missed},
    {"a_missed_even", a_missed_even},
    {"a_missed_early", a_missed_early},
    {"a_ptt", a_ptt},
    {"a_data", a_data},
    {"a_data_stale", a_data_stale},
    {"a_clock", a_clock},
    {"a_parts", a_parts},
    {"a_parts_latency", a_parts_latency},
    {"a_fifo", a_fifo},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, setup);
}

void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}
