// The prompt FIFO's writer (src/services/voice_play.c) on the PC: its task run one round a tick, the modem's prompt
// FIFO a model that plays a block (16 samples) every 2 ms, the path and amplifier switches recorded with their tick.
// What is checked comes from voice_play.c's header (PATH_SETTLE_MS, AMP_START_MS, AMP_STOP_MS as its comments give
// them, one block a tick, #107) and voice_play.h.
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "modem.h"
#include "settings.h"
#include "voice_play.h"
#include "scenario.h"

#define PATH_SETTLE 10 // ms, voice_play.c header: silence after the path switched, before the amplifier
#define AMP_START   10 // ms, the amplifier on before the sound (#485: it plays at once, was 75)
#define AMP_STOP    20 // ms, the amplifier off before the path switches back
#define FIFO_BLOCKS 4  // the modem's prompt FIFO: 4 blocks (8 ms)
#define FRAMES      8

/* ---- time and the task ---- */

static TickType_t now;
static TaskFunction_t feed_fn;
static int tasks_created;
static bool in_round;
static int round_delays;
static jmp_buf round_jmp;
static void (*on_tick)(void); // another task's doing, each tick before the feed task's round
static bool in_hook;

TickType_t xTaskGetTickCount(void) { return now; }

TaskHandle_t xTaskCreateStatic(TaskFunction_t code, const char *const name, const configSTACK_DEPTH_TYPE depth,
                               void *const arg, UBaseType_t priority, StackType_t *const stack, StaticTask_t *const tcb)
{
    (void)name, (void)depth, (void)arg, (void)priority, (void)stack;
    feed_fn = code;
    tasks_created++;
    return (TaskHandle_t)tcb;
}

static void tick(void);
static TickType_t feed_due;     // the tick the feed task wakes at (its vTaskDelay())
static TickType_t feed_held_to; // another task of a higher priority runs until then: the feed task waits

// The feed task's vTaskDelay(): the one that began this round has gone by (tick()); the next one ends the round, the
// task waking again after its ticks
void vTaskDelay(const TickType_t ticks)
{
    if (in_round) {
        if (round_delays++ == 0) {
            return;
        }
        feed_due = now + ticks;
        longjmp(round_jmp, 1);
    }
    for (TickType_t i = 0; i < ticks; i++) {
        tick();
    }
}

static void feed_round(void)
{
    in_round = true;
    round_delays = 0;
    if (setjmp(round_jmp) == 0) {
        feed_fn(NULL);
    }
    in_round = false;
}

/* ---- the modem's prompt FIFO, the switches ---- */

// The FIFO: 4 blocks (8 ms, voice_play.c: "the FIFO's 4-8 ms"), one played every 2 ms; its full flag as it was before
// this tick's block went out (it comes late)
static int fifo_level;
static int fifo_q[FIFO_BLOCKS + 8]; // the blocks in it, by their number in out[]
static bool fifo_full_flag;
static bool fifo_held_full;     // the FIFO's full flag set, nothing played (the modem late)
static int writes_this_tick, ticks_with_two_writes, fifo_overflows;
#define GAPS_MAX 4096
static TickType_t gap_t[GAPS_MAX]; // a block due to play, the FIFO empty, the voice's or a beep's amplifier on
static int gap_n;
#define OUT_MAX 200000
static int16_t out[OUT_MAX]; // every sample written, in order
static TickType_t out_t[OUT_MAX / 16]; // each block's tick
static long played_t[OUT_MAX / 16];    // the tick each block began to play (-1: not yet)
static uint8_t out_raw[OUT_MAX / 16][MODEM_BEEP_BLOCK];
static int out_n; // samples

// The FIFO found empty while sound was still to come (before the last block with any sound in it was written): an
// underrun heard. Empty after that is the sound played out (the amplifier left on for it to drain, the tail).
static long gaps(void)
{
    TickType_t last = 0;
    for (int b = 0; b < out_n / 16; b++) {
        for (int i = 0; i < 16; i++) {
            if (out[b * 16 + i] != 0) {
                last = out_t[b];
                break;
            }
        }
    }
    long n = 0;
    for (int g = 0; g < gap_n; g++) {
        n += (gap_t[g] <= last);
    }
    return n;
}

enum { SW_RADIO_PATH, SW_MODEM_BEEP, SW_DMR_AUDIO, SW_LED, SW_BEEP_AMP, SW_KINDS };
static bool sw_state[SW_KINDS];

static void tick(void)
{
    now++;
    writes_this_tick = 0;
    fifo_full_flag = fifo_level >= FIFO_BLOCKS;
    if (((now % 2) == 0) && !fifo_held_full) {
        if (fifo_level > 0) {
            int b = fifo_q[0];
            if (b >= 0) {
                played_t[b] = (long)now;
            }
            memmove(fifo_q, fifo_q + 1, sizeof(fifo_q[0]) * (size_t)(--fifo_level));
        } else if ((sw_state[SW_DMR_AUDIO] || sw_state[SW_BEEP_AMP]) && (gap_n < GAPS_MAX)) {
            gap_t[gap_n++] = now;
        }
    }
    if (on_tick && !in_hook) {
        in_hook = true;
        on_tick();
        in_hook = false;
    }
    if (feed_fn && (now >= feed_due) && (now >= feed_held_to)) {
        feed_round();
    }
}

static void run(int ms)
{
    vTaskDelay((TickType_t)ms);
}

bool modem_beep_fifo_full(void) { return fifo_held_full || fifo_full_flag; }

void modem_beep_write(const uint8_t data[MODEM_BEEP_BLOCK])
{
    if (++writes_this_tick == 2) {
        ticks_with_two_writes++;
    }
    if (fifo_level >= FIFO_BLOCKS) {
        fifo_overflows++; // lost
    } else {
        fifo_q[fifo_level++] = (out_n + 16 <= OUT_MAX) ? out_n / 16 : -1;
    }
    if (out_n + 16 > OUT_MAX) {
        return;
    }
    played_t[out_n / 16] = -1;
    out_t[out_n / 16] = now;
    memcpy(out_raw[out_n / 16], data, MODEM_BEEP_BLOCK);
    for (int i = 0; i < 16; i++) {
        out[out_n++] = (int16_t)(data[2 * i] | (data[2 * i + 1] << 8));
    }
}

static struct {
    TickType_t t;
    int kind;
    bool on;
} sw[2000];
static int sw_n;

static void record(int kind, bool on)
{
    if (sw_n < (int)(sizeof(sw) / sizeof(sw[0]))) {
        sw[sw_n].t = now;
        sw[sw_n].kind = kind;
        sw[sw_n].on = on;
        sw_n++;
    }
    sw_state[kind] = on;
}

void modem_beep(bool on) { record(SW_MODEM_BEEP, on); }
void radio_beep_path(bool on) { record(SW_RADIO_PATH, on); }
void radio_dmr_audio(bool on) { record(SW_DMR_AUDIO, on); }
void leds_green(bool on) { record(SW_LED, on); }
void radio_beep_amp(bool on) { record(SW_BEEP_AMP, on); }
void p25_ev_log(uint16_t event, uint16_t arg) { (void)event, (void)arg; }

// the tick of the n-th (0: first) switch of kind to on, at or after from; -1: none
static long when(int kind, bool on, TickType_t from)
{
    for (int i = 0; i < sw_n; i++) {
        if ((sw[i].kind == kind) && (sw[i].on == on) && (sw[i].t >= from)) {
            return (long)sw[i].t;
        }
    }
    return -1;
}

static int switched(int kind, bool on, TickType_t from, TickType_t to)
{
    int n = 0;
    for (int i = 0; i < sw_n; i++) {
        n += (sw[i].kind == kind) && (sw[i].on == on) && (sw[i].t >= from) && (sw[i].t < to);
    }
    return n;
}

/* ---- a receiver's queue ---- */

static int16_t frames[FRAMES][VOICE_PLAY_SAMPLES];
static volatile uint32_t underruns, writes;
settings_t settings; // dmr_rx_agc: the receive AGC (#448), 0 (off) unless a scenario sets it

static long tapped;
static void tap(const int16_t *x, int n)
{
    (void)x;
    tapped += n;
}
static voice_play_cfg_t cfg = {.frames = &frames[0][0], .count = FRAMES, .start = 3, .start_ms = 60, .underruns = &underruns,
                               .writes = &writes, .tap = tap};

static int16_t voice_sample(int seq, int i) { return (int16_t)(seq * 200 + i + 1); } // never 0: not silence

static int frames_put;
static bool put_frame(void)
{
    int16_t *f = voice_play_frame();
    if (!f) {
        return false;
    }
    for (int i = 0; i < VOICE_PLAY_SAMPLES; i++) {
        f[i] = voice_sample(frames_put, i);
    }
    frames_put++;
    voice_play_put();
    return true;
}

// where frame seq's first sample was written; -1: never
static int find_frame(int seq)
{
    for (int i = 0; i < out_n; i++) {
        if (out[i] == voice_sample(seq, 0)) {
            return i;
        }
    }
    return -1;
}

// frames first .. first + n - 1 written one after the other, every sample, nothing between them
static bool voice_in_order(int first, int n, int16_t added)
{
    int at = find_frame(first);
    if ((at < 0) || ((at + (n * VOICE_PLAY_SAMPLES)) > out_n)) {
        return false;
    }
    for (int seq = first; seq < first + n; seq++) {
        for (int i = 0; i < VOICE_PLAY_SAMPLES; i++) {
            int16_t got = out[at++];
            if ((got != voice_sample(seq, i)) && (got != (int16_t)(voice_sample(seq, i) + added))) {
                return false;
            }
        }
    }
    return true;
}

static long nonzero_from(int from)
{
    long n = 0;
    for (int i = from; i < out_n; i++) {
        n += out[i] != 0;
    }
    return n;
}

static void setup(void)
{
    now = 1000;
    voice_play_start(&cfg);
    run(5);
}

// a frame every 20 ms, as a receiver decodes them, until feed_until frames; then the call's end
static int feed_until;
static bool feed_ends;
static void feed_realtime(void)
{
    if ((frames_put < feed_until) && ((now % 20) == 0)) {
        put_frame();
        if (feed_ends && (frames_put == feed_until)) {
            voice_play_end();
        }
    }
}

/* ---- the scenarios ---- */

// A call: the header turns the speaker on (path, then the amplifier 10 ms later, silence meanwhile), the voice once 3
// frames are queued and 60 ms after the first, every frame in order, one block a tick; at its end the queue is played
// out, the amplifier off, the path back 20 ms later
static void vp_call(void)
{
    check_int("the playback's task created once", tasks_created, 1);
    TickType_t t0 = now;
    voice_play_prepare();
    run(2);
    long path_on = when(SW_RADIO_PATH, true, t0);
    check("a call's header: the audio switch to the prompt path", path_on >= 0);
    check("a call's header: the prompt path on", when(SW_MODEM_BEEP, true, t0) == path_on);
    check("the amplifier not on with the path", !sw_state[SW_DMR_AUDIO]);
    run(120);
    long amp_on = when(SW_DMR_AUDIO, true, t0);
    check("the amplifier on after the path settled", amp_on >= path_on + PATH_SETTLE);
    check("the green LED with the voice's amplifier", when(SW_LED, true, t0) == amp_on);
    check("no beep amplifier for the voice", when(SW_BEEP_AMP, true, t0) < 0);
    check("silence written while the path settles and the amplifier starts", (out_n > 0) && (nonzero_from(0) == 0));

    TickType_t first_at = now;
    for (int i = 0; i < 3; i++) {
        put_frame();
    }
    run(40);
    check("no voice 40 ms after the first frame (start_ms 60)", nonzero_from(0) == 0);
    feed_until = 12;
    feed_ends = true;
    on_tick = feed_realtime;
    run(400);
    on_tick = NULL;
    int at = find_frame(0);
    check("the voice begins", at >= 0);
    check("the voice 60 ms after the call's first frame", (at >= 0) && (out_t[at / 16] >= first_at + 60));
    check("each frame played in order, none lost, no silence between", voice_in_order(0, 12, 0));
    check_int("underruns", (long)underruns, 0);
    check_int("voice blocks counted", (long)writes, 12 * VOICE_PLAY_SAMPLES / 16);
    check_int("voice samples tapped", tapped, 12 * VOICE_PLAY_SAMPLES);
    check_int("ticks with two blocks written (the FIFO overrun, 2026-11)", ticks_with_two_writes, 0);
    check_int("blocks due with the FIFO empty, sound still to come", gaps(), 0);
    check_int("blocks written into a full FIFO", fifo_overflows, 0);

    long amp_off = when(SW_DMR_AUDIO, false, t0);
    long path_off = when(SW_MODEM_BEEP, false, t0);
    long last_voice = out_t[(find_frame(11) + VOICE_PLAY_SAMPLES - 1) / 16];
    check("the amplifier off once the queue played out", amp_off >= last_voice);
    check("the green LED off with it", when(SW_LED, false, t0) == amp_off);
    check("the path back 20 ms after the amplifier off (the pop, 2026-11-20)", path_off >= amp_off + AMP_STOP);
    check("the audio switch back with the prompt path", when(SW_RADIO_PATH, false, t0) == path_off);
    int written = out_n;
    run(100);
    check_int("nothing written with the speaker off", out_n, written);
}

// The playback starts with both: start frames queued, start_ms after the first
static void vp_threshold(void)
{
    TickType_t t0 = now;
    put_frame();
    put_frame();
    run(200);
    check("two frames of three: the speaker stays off", when(SW_RADIO_PATH, true, t0) < 0);
    check("two frames of three: no voice", nonzero_from(0) == 0);
    put_frame();
    run(200);
    check("the third frame, 200 ms on: the voice", voice_in_order(0, 3, 0));
    long amp_on = when(SW_DMR_AUDIO, true, t0);
    check("the voice after the amplifier started", out_t[find_frame(0) / 16] >= (TickType_t)(amp_on + AMP_START));
    voice_play_end();
    run(150);

    voice_play_start(&cfg);
    out_n = 0;
    frames_put = 0;
    TickType_t first_at = now;
    put_frame();
    put_frame();
    put_frame();
    run(55);
    check("three frames at once: nothing before 60 ms", nonzero_from(0) == 0);
    check("three frames at once, no header: the speaker on only once they play", !sw_state[SW_RADIO_PATH]);
    run(200);
    int at = find_frame(0);
    check("three frames at once: played", voice_in_order(0, 3, 0));
    check("three frames at once: from 60 ms on", (at >= 0) && (out_t[at / 16] >= first_at + 60));
}

// The queue full: the next frame refused (to be dropped); stopped, nothing taken; started again, empty
static void vp_queue_full(void)
{
    voice_play_cfg_t never = cfg;
    never.start = FRAMES + 1; // never enough: nothing plays
    voice_play_start(&never);
    for (int i = 0; i < FRAMES; i++) {
        check("a frame while the queue has room", put_frame());
    }
    check("the queue full: no frame to fill", voice_play_frame() == NULL);
    voice_play_stop();
    check("stopped: no frame to fill", voice_play_frame() == NULL);
    voice_play_start(&cfg);
    for (int i = 0; i < FRAMES; i++) {
        check("started again: the queue empty", put_frame());
    }
    voice_play_end();
}

// Stopped in a call: no voice after voice_play_stop() returns, the queue dropped, the speaker off as at a call's end
static void vp_stop(void)
{
    TickType_t t0 = now;
    voice_play_prepare();
    feed_until = 30;
    on_tick = feed_realtime;
    run(400);
    on_tick = NULL;
    check("the call playing", (find_frame(0) >= 0) && sw_state[SW_DMR_AUDIO]);
    voice_play_stop();
    int after = out_n;
    run(100);
    check("no voice written once stopped", nonzero_from(after) == 0);
    long amp_off = when(SW_DMR_AUDIO, false, t0);
    check("stopped: the amplifier off", amp_off >= 0);
    check("stopped: the path back 20 ms later", when(SW_MODEM_BEEP, false, t0) >= amp_off + AMP_STOP);
    voice_play_start(&cfg);
    frames_put = 100;
    put_frame();
    put_frame();
    put_frame();
    run(250);
    int at = find_frame(100);
    check("the next call: its own frames first", (at >= 0) && voice_in_order(100, 3, 0));
    check("the next call: none of the stopped call's frames", (at >= 0) && (nonzero_from(after) == nonzero_from(at)));
    voice_play_end();
}

// Out of voice in a call: silence, counted, the speaker on; after the call's end no longer counted
static void vp_underrun(void)
{
    voice_play_cfg_t c = cfg;
    c.start = 2;
    c.start_ms = 0;
    voice_play_start(&c);
    put_frame();
    put_frame();
    run(300);
    check("the two frames played", voice_in_order(0, 2, 0));
    check("out of voice in the call: counted", underruns > 0);
    check("out of voice in the call: the speaker stays on", sw_state[SW_DMR_AUDIO] && sw_state[SW_MODEM_BEEP]);
    int at = find_frame(1) + VOICE_PLAY_SAMPLES;
    check("out of voice in the call: silence written", (out_n > at + 64) && (nonzero_from(at) == 0));
    put_frame();
    run(60);
    check("the voice going on after the gap", voice_in_order(2, 1, 0));
    voice_play_end();
    uint32_t n = underruns;
    run(200);
    check_int("the call over: no more underruns", (long)underruns, (long)n);
    check("the call over: the speaker off", !sw_state[SW_DMR_AUDIO] && !sw_state[SW_MODEM_BEEP]);
}

static void beep_block(int16_t x[16], int k)
{
    for (int i = 0; i < 16; i++) {
        x[i] = (int16_t)(1000 + k);
    }
}

// A beep alone: the speaker on with the beep's amplifier (no LED), ready once started, 8 blocks ahead at most, each
// block in order without holes, the speaker off after its end
static void vp_beep(void)
{
    int16_t x[16];
    TickType_t t0 = now;
    voice_play_beep_begin();
    beep_block(x, 0);
    check("a block before the speaker is ready: refused", !voice_play_beep_put(x));
    check("not ready at once", !voice_play_beep_ready());
    while (!voice_play_beep_ready() && (now < t0 + 500)) {
        run(1);
    }
    long path_on = when(SW_MODEM_BEEP, true, t0);
    long amp_on = when(SW_BEEP_AMP, true, t0);
    check("ready once the amplifier started", (path_on >= 0) && (amp_on >= path_on + PATH_SETTLE) &&
                                                  (now >= (TickType_t)(amp_on + AMP_START)));
    check("a beep: no voice amplifier, no LED", !sw_state[SW_DMR_AUDIO] && !sw_state[SW_LED]);
    int k = 0;
    for (; k < 8; k++) {
        beep_block(x, k);
        check("eight blocks queued ahead", voice_play_beep_put(x));
    }
    beep_block(x, k);
    check("a ninth refused (the FIFO paces them)", !voice_play_beep_put(x));
    int first = out_n;
    while (k < 60) { // the sound task: a block each time one is taken
        beep_block(x, k);
        if (voice_play_beep_put(x)) {
            k++;
        } else {
            run(1);
        }
    }
    voice_play_beep_end();
    run(100);
    int at = first;
    while ((at < out_n) && (out[at] == 0)) {
        at++;
    }
    bool in_order = (out_n - at) >= 60 * 16;
    for (int b = 0; in_order && (b < 60); b++) {
        for (int i = 0; i < 16; i++) {
            in_order = in_order && (out[at + (b * 16) + i] == 1000 + b);
        }
    }
    check("each beep block written in order, no hole between them", in_order);
    check("each sample low byte first (1000: E8 03)", (at % 16 == 0) && (out_raw[at / 16][0] == 0xE8) &&
                                                          (out_raw[at / 16][1] == 0x03));
    long amp_off = when(SW_BEEP_AMP, false, t0);
    check("the beep done: its amplifier off", amp_off >= 0);
    check("the beep done: the path back 20 ms later", when(SW_MODEM_BEEP, false, t0) >= amp_off + AMP_STOP);
    check_int("ticks with two blocks written", ticks_with_two_writes, 0);
    check_int("blocks due with the FIFO empty, sound still to come", gaps(), 0);
}

// #107: a key beep during a call is added to the voice; the voice goes on whole and the path stays on after the beep
static int beep_blocks_put;
static bool beeping;
static void call_and_beep(void)
{
    feed_realtime();
    if (beeping) {
        int16_t x[16];
        for (int i = 0; i < 16; i++) {
            x[i] = 5000;
        }
        if ((beep_blocks_put < 20) && voice_play_beep_put(x)) {
            beep_blocks_put++;
        }
        if (beep_blocks_put == 20) {
            voice_play_beep_end();
            beeping = false;
        }
    }
}

static void vp_beep_in_call(void)
{
    voice_play_cfg_t c = cfg;
    c.underruns = NULL; // the counters are optional
    c.writes = NULL;
    c.tap = NULL;
    voice_play_start(&c);
    TickType_t t0 = now;
    voice_play_prepare();
    feed_until = 20;
    on_tick = call_and_beep;
    run(250);
    check("the call's voice playing", find_frame(0) >= 0);
    TickType_t beep_at = now;
    voice_play_beep_begin();
    check("a beep in a call: ready at once (the amplifier on)", voice_play_beep_ready());
    beeping = true;
    run(300);
    voice_play_end();
    run(150);
    on_tick = NULL;
    check_int("the beep's blocks taken", beep_blocks_put, 20);
    check("the voice whole and in order through the beep", voice_in_order(0, 20, 5000));
    int at = find_frame(0);
    long mixed = 0;
    for (int i = at; i < at + 20 * VOICE_PLAY_SAMPLES; i++) {
        int seq = (i - at) / VOICE_PLAY_SAMPLES;
        mixed += out[i] == (int16_t)(voice_sample(seq, (i - at) % VOICE_PLAY_SAMPLES) + 5000);
    }
    check_int("voice samples with the beep added", mixed, 20 * 16);
    check("the beep's amplifier on for the beep", when(SW_BEEP_AMP, true, beep_at) >= 0);
    long beep_off = when(SW_BEEP_AMP, false, beep_at);
    long call_amp_off = when(SW_DMR_AUDIO, false, t0);
    check("the beep's amplifier off before the call's end", (beep_off >= 0) && (beep_off < call_amp_off));
    check_int("the path not switched off by the beep (#107)", switched(SW_MODEM_BEEP, false, t0, call_amp_off), 0);
    check_int("the voice's amplifier not switched off by the beep", switched(SW_DMR_AUDIO, false, t0, call_amp_off), 0);
}

// Voice and beep summed, clipped to 16 bits (not wrapped)
static void vp_mix(void)
{
    voice_play_cfg_t c = cfg;
    c.start = 1;
    c.start_ms = 0;
    voice_play_start(&c);
    for (int f = 0; f < 2; f++) {
        int16_t *p = voice_play_frame();
        for (int i = 0; i < VOICE_PLAY_SAMPLES; i++) {
            p[i] = (f == 0) ? 30000 : -30000;
        }
        voice_play_put();
    }
    voice_play_beep_begin();
    TickType_t t0 = now;
    while (!voice_play_beep_ready() && (now < t0 + 500)) {
        run(1);
    }
    int16_t x[16];
    int put = 0;
    while (put < 20) {
        for (int i = 0; i < 16; i++) {
            x[i] = (put < 10) ? 10000 : -10000;
        }
        if (voice_play_beep_put(x)) {
            put++;
        } else {
            run(1);
        }
    }
    voice_play_beep_end();
    voice_play_end();
    run(200);
    long high = 0, low = 0, wrapped = 0;
    for (int i = 0; i < out_n; i++) {
        high += out[i] == 32767;
        low += out[i] == -32768;
        wrapped += (out[i] == 30000 + 10000 - 65536) || (out[i] == -30000 - 10000 + 65536);
    }
    check("30000 + 10000: the largest sample", high > 0);
    check("-30000 - 10000: the smallest sample", low > 0);
    check_int("sums wrapped around", wrapped, 0);
}

// The FIFO full for a while: nothing written meanwhile, the voice then going on without a sample lost
static void hold_fifo(void)
{
    feed_realtime();
    fifo_held_full = (now >= 1400) && (now < 1430);
}

static void vp_fifo_full(void)
{
    voice_play_prepare();
    feed_until = 25;
    on_tick = hold_fifo;
    run(700);
    voice_play_end();
    run(200);
    on_tick = NULL;
    long during = 0;
    for (int b = 0; b < out_n / 16; b++) {
        during += (out_t[b] > 1400) && (out_t[b] < 1430);
    }
    check_int("blocks written while the FIFO was full", during, 0);
    check("the voice whole after the FIFO had room again", voice_in_order(0, 25, 0));
}

// The feed task held up 3 ms at a time by a task of a higher priority (the DMR receiver's): within the FIFO's 4 ms
// at its least (voice_play.c: 4-8 ms), a block each tick refilling it between (twice real time), nothing missing
static void hold_feeder(void)
{
    feed_realtime();
    if ((now >= 1300) && (now < 1700) && ((now % 16) == 0)) {
        feed_held_to = now + 3;
    }
}

static void vp_held(void)
{
    voice_play_prepare();
    feed_until = 30;
    feed_ends = true;
    on_tick = hold_feeder;
    run(900);
    on_tick = NULL;
    check("the voice whole", voice_in_order(0, 30, 0));
    check_int("blocks due with the FIFO empty, sound still to come", gaps(), 0);
}

// The end of a call and of a beep: their last block played before the amplifier goes off (blocks still in the FIFO
// are not heard once it is off)
static long last_voice_played(void)
{
    int at = find_frame(feed_until - 1);
    return (at < 0) ? -1 : played_t[(at + VOICE_PLAY_SAMPLES - 1) / 16];
}

static void vp_tail(void)
{
    TickType_t t0 = now;
    voice_play_prepare();
    feed_until = 10;
    feed_ends = true;
    on_tick = feed_realtime;
    run(500);
    on_tick = NULL;
    check("the voice written whole, its last blocks as fed", voice_in_order(0, 10, 0));
    long played = last_voice_played();
    long amp_off = when(SW_DMR_AUDIO, false, t0);
    char line[120];
    snprintf(line, sizeof(line), "the voice's last block played before its amplifier off: it plays from %ld for 2 ms, off at %ld", played,
             amp_off);
    check(line, (played >= 0) && (amp_off >= played + 2));

    int16_t x[16];
    TickType_t t1 = now;
    voice_play_beep_begin();
    while (!voice_play_beep_ready() && (now < t1 + 500)) {
        run(1);
    }
    int last = -1;
    for (int k = 0; k < 20;) {
        for (int i = 0; i < 16; i++) {
            x[i] = 3000;
        }
        if (voice_play_beep_put(x)) {
            k++;
        } else {
            run(1);
        }
    }
    voice_play_beep_end();
    run(100);
    int whole = 0;
    for (int b = 0; b < out_n / 16; b++) {
        bool beep = true;
        for (int i = 0; i < 16; i++) {
            beep = beep && (out[b * 16 + i] == 3000);
        }
        whole += beep;
        last = (out[b * 16] == 3000) ? b : last;
    }
    check_int("the beep written whole: its 20 blocks, the last ones too", whole, 20);
    played = (last < 0) ? -1 : played_t[last];
    amp_off = when(SW_BEEP_AMP, false, t1);
    snprintf(line, sizeof(line), "the beep's last block played before its amplifier off: it plays from %ld for 2 ms, off at %ld", played,
             amp_off);
    check(line, (played >= 0) && (amp_off >= played + 2));
}

/* ---- the receive AGC (#448) ---- */

// #448: the voice's peak made 2000 times the setting's factor (1, 2, 4, 8, 16), at most 32 times as loud, a block the
// gain would take past 30000 played at most at 30000 at once; quiet blocks (a kerchunk, 200 or less) leave the gain as
// it was; the gain back to its default at each call; none with the setting 0 or on a voice without it (SSB)
static int agc_amplitude;
static int32_t agc_tapped_peak;
static void agc_tap(const int16_t *x, int n)
{
    for (int i = 0; i < n; i++) {
        int32_t m = (x[i] < 0) ? -(int32_t)x[i] : x[i];
        agc_tapped_peak = (m > agc_tapped_peak) ? m : agc_tapped_peak;
    }
}

// a frame every 20 ms: a square wave, its peak the amplitude in every block of 16
static void feed_agc(void)
{
    if ((now % 20) != 0) {
        return;
    }
    int16_t *f = voice_play_frame();
    if (f) {
        for (int i = 0; i < VOICE_PLAY_SAMPLES; i++) {
            f[i] = (int16_t)(((i / 8) % 2) ? -agc_amplitude : agc_amplitude);
        }
        voice_play_put();
    }
}

// the loudest sample written from sample from on
static int peak_from(int from)
{
    int p = 0;
    for (int i = from; i < out_n; i++) {
        int a = (out[i] < 0) ? -out[i] : out[i];
        p = (a > p) ? a : p;
    }
    return p;
}

// A call begun (voice_play_start(), the setting, the header), its voice at the amplitude for ms
static void agc_call_begin(bool on, uint8_t setting, int amplitude, int ms)
{
    voice_play_cfg_t c = cfg;
    c.agc = on;
    c.tap = agc_tap;
    settings.dmr_rx_agc = setting;
    agc_amplitude = amplitude;
    agc_tapped_peak = 0;
    out_n = 0;
    voice_play_start(&c);
    voice_play_prepare();
    on_tick = feed_agc;
    run(ms);
}

static void agc_call_end(void)
{
    on_tick = NULL;
    voice_play_end();
    run(200);
}

static void vp_agc_levels(void)
{
    static const struct {
        const char *what;
        bool on;
        uint8_t setting;
        int amplitude, want;
    } cases[] = {
        {"a voice without the AGC (SSB's): as decoded", false, 3, 500, 500},
        {"Rx AGC off (0): as decoded", true, 0, 500, 500},
        {"Rx AGC 1: a quiet voice raised to 2000", true, 1, 500, 2000},
        {"Rx AGC 1: a loud voice lowered to 2000", true, 1, 8000, 2000},
        {"Rx AGC 2: 2000 times 2", true, 2, 500, 4000},
        {"Rx AGC 3: 2000 times 4", true, 3, 500, 8000},
        {"Rx AGC 4: at most 32 times as loud", true, 4, 250, 250 * 32},
        {"Rx AGC 5: held at 30000 (2000 times 16 would be 32000)", true, 5, 2000, 30000},
    };
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
        char line[160];
        agc_call_begin(cases[k].on, cases[k].setting, cases[k].amplitude, 1500);
        int from = out_n;
        run(300);
        int got = peak_from(from);
        int want = cases[k].want;
        snprintf(line, sizeof(line), "%s: peak %d in, %d out", cases[k].what, cases[k].amplitude, got);
        check(line, (got <= want) ? (got >= want - (want / 20)) : ((want < 30000) && (got <= want + (want / 20))));
        snprintf(line, sizeof(line), "%s: the tap given the voice as decoded (peak %d)", cases[k].what,
                 (int)agc_tapped_peak);
        check(line, agc_tapped_peak == cases[k].amplitude);
        agc_call_end();
    }
}

// A loud block after a quiet voice: at most 30000 from its first block on, then the gain follows the loud talker
static void vp_agc_attack(void)
{
    agc_call_begin(true, 1, 500, 1500);
    int from = out_n;
    agc_amplitude = 16000; // the gain of 4 would take it to 64000
    run(100);
    int at = from;
    while ((at < out_n) && (out[at] <= 3000) && (out[at] >= -3000)) {
        at++;
    }
    char line[120];
    snprintf(line, sizeof(line), "a loud block after a quiet voice: at most 30000 at once (peak %d)", peak_from(from));
    check(line, (at < out_n) && (peak_from(from) <= 30000));
    int first = (at / 16) * 16;
    int p = 0;
    for (int i = first; (i < first + 16) && (i < out_n); i++) {
        int a = (out[i] < 0) ? -out[i] : out[i];
        p = (a > p) ? a : p;
    }
    snprintf(line, sizeof(line), "its first block held at 30000, not lower (peak %d)", p);
    check(line, (p >= 29000) && (p <= 30000));
    run(900);
    from = out_n;
    run(300);
    snprintf(line, sizeof(line), "the loud talker 1 s on: at 2000 (peak %d)", peak_from(from));
    check(line, (peak_from(from) >= 1900) && (peak_from(from) <= 2100));
    agc_call_end();
}

// A kerchunk's quiet blocks (peak 200 or less) leave the gain of the voice before them
static void vp_agc_kerchunk(void)
{
    agc_call_begin(true, 1, 500, 1500);
    agc_amplitude = 100;
    run(1000);
    int from = out_n;
    run(300);
    char line[120];
    snprintf(line, sizeof(line), "quiet blocks after a peak of 500: its gain of 4 kept (peak %d)", peak_from(from));
    check(line, (peak_from(from) >= 380) && (peak_from(from) <= 420));
    agc_call_end();
}

// Each call starts at the default gain, not the last call's
static void vp_agc_reset(void)
{
    agc_call_begin(true, 1, 8000, 1500);
    int from = out_n;
    run(300);
    check("the first call lowered to 2000", (peak_from(from) >= 1900) && (peak_from(from) <= 2100));
    on_tick = NULL;
    voice_play_end();
    run(200);
    out_n = 0;
    agc_amplitude = 500;
    voice_play_prepare();
    on_tick = feed_agc;
    run(300);
    int at = 0;
    while ((at < out_n) && (out[at] == 0)) {
        at++;
    }
    int p = 0;
    for (int i = at; (i < at + 16) && (i < out_n); i++) {
        int a = (out[i] < 0) ? -out[i] : out[i];
        p = (a > p) ? a : p;
    }
    char line[120];
    snprintf(line, sizeof(line), "the next call's first block at the default gain (peak %d; the last call's gain: 125)", p);
    check(line, (at < out_n) && (p == 500));
    agc_call_end();
}

static const scenario_t scenarios[] = {
    {"vp_call", vp_call},
    {"vp_threshold", vp_threshold},
    {"vp_queue_full", vp_queue_full},
    {"vp_stop", vp_stop},
    {"vp_underrun", vp_underrun},
    {"vp_beep", vp_beep},
    {"vp_beep_in_call", vp_beep_in_call},
    {"vp_mix", vp_mix},
    {"vp_fifo_full", vp_fifo_full},
    {"vp_held", vp_held},
    {"vp_tail", vp_tail},
    {"vp_agc_levels", vp_agc_levels},
    {"vp_agc_attack", vp_agc_attack},
    {"vp_agc_kerchunk", vp_agc_kerchunk},
    {"vp_agc_reset", vp_agc_reset},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, setup);
}

void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}
