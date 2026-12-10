// The beeps and melodies (src/services/sound.c) on the PC: its task run with the speaker side (voice_play.c's beep
// calls) faked, every sample it hands over recorded and measured: each note's frequency from its zero crossings, its
// length, its level. A melody is pairs of (Hz, ms), 0 Hz a pause (sound.c's header); expected values come from there,
// from the boot melody's "semitones from 104 Hz", and from the prompt modes as settings and sound.h name them.
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "settings.h"
#include "custom_data.h"
#include "sound.h"
#include "scenario.h"

settings_t settings;
bool settings_valid(void) { return true; }

/* ---- the task ---- */

static TickType_t now;
static TaskFunction_t task_fn;
static jmp_buf task_exit;
static bool notified;
static TickType_t deadline;
static bool (*idle_step)(int n); // the scenario at each wait of the idle task; false: done
static int idle_n;

TickType_t xTaskGetTickCount(void) { return now; }

TaskHandle_t xTaskCreateStatic(TaskFunction_t code, const char *const name, const configSTACK_DEPTH_TYPE depth,
                               void *const arg, UBaseType_t priority, StackType_t *const stack, StaticTask_t *const tcb)
{
    (void)name, (void)depth, (void)arg, (void)priority, (void)stack;
    task_fn = code;
    return (TaskHandle_t)tcb;
}

BaseType_t xTaskGenericNotify(TaskHandle_t task, UBaseType_t index, uint32_t value, eNotifyAction action,
                              uint32_t *previous)
{
    (void)task, (void)index, (void)value, (void)action, (void)previous;
    notified = true;
    return pdPASS;
}

// The idle task's wait: woken at once, else the scenario's next step, else its timeout goes by
uint32_t ulTaskGenericNotifyTake(UBaseType_t index, BaseType_t clear, TickType_t ticks)
{
    (void)index, (void)clear;
    if (notified) {
        notified = false;
        return 1;
    }
    if (!idle_step || !idle_step(idle_n++)) {
        longjmp(task_exit, 1);
    }
    if (notified) {
        notified = false;
        return 1;
    }
    now += ticks;
    return 0;
}

void vTaskDelay(const TickType_t ticks)
{
    now += ticks;
    if (now > deadline) {
        check("the sound task stuck waiting", false);
        longjmp(task_exit, 1);
    }
}

static void run_task(bool (*step)(int n))
{
    idle_step = step;
    idle_n = 0;
    deadline = now + 3600000;
    if (setjmp(task_exit) == 0) {
        task_fn(NULL);
    }
}

/* ---- the speaker side (voice_play.c) ---- */

#define OUT_MAX 400000
static int16_t out[OUT_MAX];
static int out_n;
static int begins, ends, ready_polls, puts_refused;
static int refuse_every; // every n-th block refused once (the FIFO full); 0: never
static int put_calls;
static TickType_t begin_t[16];
static void (*on_block)(int blocks); // after each block taken
static bool speaker_on;

void voice_play_beep_begin(void)
{
    if (begins < 16) {
        begin_t[begins] = now;
    }
    begins++;
    speaker_on = true;
    ready_polls = 0;
}

bool voice_play_beep_ready(void) { return speaker_on && (++ready_polls > 85); } // the path and the amplifier: 85 ms

bool voice_play_beep_put(const int16_t x[16])
{
    check("a block before the speaker was ready", speaker_on && (ready_polls > 85));
    if (refuse_every && ((++put_calls % refuse_every) == 0)) {
        puts_refused++;
        return false;
    }
    if (out_n + 16 <= OUT_MAX) {
        memcpy(&out[out_n], x, 16 * sizeof(int16_t));
        out_n += 16;
    }
    if (on_block) {
        on_block(out_n / 16);
    }
    return true;
}

void voice_play_beep_end(void)
{
    ends++;
    speaker_on = false;
}

/* ---- the rest below sound.c ---- */

static bool battery_low, transmitting;
bool battery_is_low(void) { return battery_low; }
bool radio_is_transmitting(void) { return transmitting; }

static uint8_t boot_data[600];
static uint32_t boot_length; // 0: no boot melody block
static bool have_tones;
static sound_tx_tones_t stored_tones;
static int tone_writes;
static bool tone_write_fails;

uint32_t custom_data_find(uint32_t type, uint32_t *length)
{
    if ((type == CUSTOM_DATA_TYPE_BEEP) && boot_length) {
        *length = boot_length;
        return 0x1000;
    }
    return 0;
}

bool custom_data_read(uint32_t type, uint8_t *data, uint32_t length)
{
    if ((type == CUSTOM_DATA_TYPE_BEEP) && boot_length && (length == boot_length)) {
        memcpy(data, boot_data, length);
        return true;
    }
    if ((type == CUSTOM_DATA_TYPE_TX_TONES) && have_tones && (length == sizeof(stored_tones))) {
        memcpy(data, &stored_tones, length);
        return true;
    }
    return false;
}

bool custom_data_write(uint32_t type, const uint8_t *data, uint32_t length)
{
    check("only the transmit tones written", (type == CUSTOM_DATA_TYPE_TX_TONES) && (length == sizeof(stored_tones)));
    tone_writes++;
    if (tone_write_fails) {
        return false;
    }
    memcpy(&stored_tones, data, sizeof(stored_tones));
    have_tones = true;
    return true;
}

/* ---- measuring what was played ---- */

// The frequency from the rising zero crossings (interpolated) from..from+n; 0: fewer than two
static double frequency(int from, int n)
{
    double first = -1, last = -1;
    int crossings = 0;
    for (int i = from + 1; i < from + n; i++) {
        if ((out[i - 1] < 0) && (out[i] >= 0)) {
            double at = (i - 1) + (double)(-out[i - 1]) / (double)(out[i] - out[i - 1]);
            if (first < 0) {
                first = at;
            }
            last = at;
            crossings++;
        }
    }
    return (crossings < 2) ? 0 : (crossings - 1) * 8000.0 / (last - first);
}

// The power of one frequency (Goertzel), the samples' mean square
static double power_at(int from, int n, double hz)
{
    double k = 2.0 * cos(2.0 * 3.14159265358979 * hz / 8000.0), s1 = 0, s2 = 0;
    for (int i = from; i < from + n; i++) {
        double s = out[i] + k * s1 - s2;
        s2 = s1;
        s1 = s;
    }
    return (s1 * s1 + s2 * s2 - k * s1 * s2) / ((double)n * n);
}

// The strongest within 1.5 % of hz (the DTMF tones' tolerance, ITU-T Q.23)
static double power_within(int from, int n, double hz, double part)
{
    double best = 0;
    for (double f = hz * (1 - part); f <= hz * (1 + part); f += 1.0) {
        double p = power_at(from, n, f);
        best = (p > best) ? p : best;
    }
    return best;
}

static double power_near(int from, int n, double hz)
{
    double best = 0;
    for (double f = hz * 0.985; f <= hz * 1.015; f += 1.0) {
        double p = power_at(from, n, f);
        best = (p > best) ? p : best;
    }
    return best;
}

// A DTMF tone: its frequency where its power peaks (within 5 % of the nominal one) within 1.8 %, its amplitude half
// the volume's (the two summed at half each)
static void dtmf_tone(const char *digit, int from, int n, double nominal, int shift)
{
    double best = 0, at = 0;
    for (double f = nominal * 0.95; f <= nominal * 1.05; f += 0.25) {
        double p = power_at(from, n, f);
        if (p > best) {
            best = p;
            at = f;
        }
    }
    double amplitude = 2.0 * sqrt(best), want = (double)(32767 >> (shift + 1));
    char line[160];
    snprintf(line, sizeof(line), "%s: %.0f Hz within 1.8 %%: played at %.1f Hz", digit, nominal, at);
    check(line, fabs(at - nominal) <= nominal * 0.018);
    snprintf(line, sizeof(line), "%s: %.0f Hz at half the volume (%.0f): %.0f", digit, nominal, want, amplitude);
    check(line, fabs(amplitude - want) <= want * 0.1);
}

// A DTMF digit's other row and column tones absent: each at least 20 dB (a tenth of the amplitude) under its own,
// anywhere within 2.5 % of them (Q.23's 1.8 % and more)
static void dtmf_alone(const char *digit, int from, int n, int row, int column)
{
    static const int tones[] = {697, 770, 852, 941, 1209, 1336, 1477, 1633};
    double own = power_near(from, n, row);
    for (unsigned i = 0; i < 8; i++) {
        if ((tones[i] == row) || (tones[i] == column)) {
            continue;
        }
        char line[96];
        snprintf(line, sizeof(line), "%s: no %d Hz (20 dB under its tones)", digit, tones[i]);
        check(line, power_within(from, n, tones[i], 0.025) * 100 < own);
    }
}

static int peak(int from, int n)
{
    int p = 0;
    for (int i = from; i < from + n; i++) {
        int a = (out[i] < 0) ? -out[i] : out[i];
        p = (a > p) ? a : p;
    }
    return p;
}

static int samples_of(int ms) { return ((ms + 1) / 2) * 16; } // whole 2 ms blocks of 16 samples (8 kHz)

// One note at out[at]: its length, frequency (within tolerance) and level; the next note's start
static int check_note(const char *what, int at, int hz, int ms, int shift, double tolerance)
{
    char line[160];
    int n = samples_of(ms);
    if (at + n > out_n) {
        snprintf(line, sizeof(line), "%s: %d Hz %d ms played whole (%d samples, %d left)", what, hz, ms, n, out_n - at);
        check(line, false);
        return out_n;
    }
    if (hz == 0) {
        snprintf(line, sizeof(line), "%s: a pause of %d ms silent", what, ms);
        check_int(line, peak(at, n), 0);
        return at + n;
    }
    double f = frequency(at, n);
    snprintf(line, sizeof(line), "%s: %d Hz %d ms played at %.1f Hz", what, hz, ms, f);
    check(line, fabs(f - hz) <= hz * tolerance);
    int want = 32767 >> shift;
    snprintf(line, sizeof(line), "%s: %d Hz at its volume (peak %d, the full scale >> %d: %d)", what, hz, peak(at, n),
             shift, want);
    check(line, (peak(at, n) <= want + 1) && (peak(at, n) >= want * 0.75)); // a negative sample shifted: one more
    return at + n;
}

static int check_melody(const char *what, const int16_t *melody, int at, int shift)
{
    for (int i = 0; melody[i] >= 0; i += 2) {
        at = check_note(what, at, melody[i], melody[i + 1], shift, 0.01);
    }
    return at;
}

static int melody_samples(const int16_t *melody)
{
    int n = 0;
    for (int i = 0; melody[i] >= 0; i += 2) {
        n += samples_of(melody[i + 1]);
    }
    return n;
}

/* ---- scenarios ---- */

static void setup(void)
{
    now = 1;
    settings.audio_prompt_mode = SOUND_PROMPT_BEEP;
    settings.beep_volume_divider = 2;
    sound_start();
}

static const int16_t *queued[8];
static int queued_n;
static bool play_queued(int n) // a melody at each idle wait, then done
{
    if (n < queued_n) {
        sound_play(queued[n]);
        return true;
    }
    return false;
}

static void play(const int16_t *melody)
{
    queued[0] = melody;
    queued_n = 1;
    run_task(play_queued);
}

static bool playing_seen;
static void see_playing(int blocks)
{
    (void)blocks;
    playing_seen = playing_seen || sound_is_playing();
}

// A melody: each (Hz, ms) in order at the beep volume, pauses silent; the speaker on for it once, off after. The
// expected notes: OpenDM32's own tables (research/re/external_refs/opendm32_source/dh4570_IAP/user/SOURCE/functions/
// sound.c:81-125, DIT 60 ms, DAH 180 ms), which sound.c follows. SOUND_SMS is OpenDMR's own (no such table there):
// C6, E6, G6 rising, as sound.c has it since the text messages came in (8b9ee51, 2026-11-24)
static const int16_t DM32_KEY[] = {600, 60, -1, -1};
static const int16_t DM32_KEY_LONG[] = {880, 60, -1, -1};
static const int16_t DM32_KEY_FIRST_ITEM[] = {800, 100, -1, -1};
static const int16_t DM32_ACK[] = {440, 120, 660, 120, 880, 120, -1, -1};
static const int16_t DM32_NACK[] = {494, 120, 466, 120, -1, -1};
static const int16_t DM32_ERROR[] = {440, 30, 0, 30, 440, 30, 0, 30, 440, 30, -1, -1};
static const int16_t DM32_TX_TIMEOUT[] = {440, 60, 494, 60, 440, 60, 494, 60, 440, 60, 494, 60, 440, 60, 494, 60, -1, -1};
static const int16_t DM32_LOW_BATTERY[] = {440, 200, 415, 200, 392, 200, -1, -1};
static const int16_t DM32_APO[] = {440, 100, 392, 100, 440, 100, 392, 100, 440, 100, 392, 100, -1, -1};
static const int16_t DM32_RX_BEGIN[] = {1397, 60, -1, -1};
static const int16_t DM32_RX_END[] = {698, 60, -1, -1};
static const int16_t DM32_CALLER_BEGIN[] = {660, 30, 1200, 30, -1, -1};
static const int16_t DM32_CALLER_END[] = {880, 30, 660, 30, -1, -1};
static const int16_t DM32_DMR_TX_START[] = {800, 50, -1, -1};
static const int16_t DM32_DMR_TX_STOP[] = {500, 50, -1, -1};
static const int16_t OPENDMR_SMS[] = {1047, 70, 0, 50, 1319, 70, 0, 50, 1568, 110, -1, -1};
static const int16_t DM32_POWER_ON[] = {880, 180, 0, 60, 880, 60, 0, 60, 880, 180, 0, 60, 880, 60, 0, 60, 880, 180,
                                        -1, -1};

static void s_melodies(void)
{
    static const struct {
        const int16_t *played;
        const int16_t *expected;
    } melodies[] = {
        {SOUND_KEY, DM32_KEY}, {SOUND_KEY_LONG, DM32_KEY_LONG}, {SOUND_KEY_FIRST_ITEM, DM32_KEY_FIRST_ITEM},
        {SOUND_ACK, DM32_ACK}, {SOUND_NACK, DM32_NACK}, {SOUND_ERROR, DM32_ERROR},
        {SOUND_TX_TIMEOUT, DM32_TX_TIMEOUT}, {SOUND_LOW_BATTERY, DM32_LOW_BATTERY}, {SOUND_APO_TRIGGERED, DM32_APO},
        {SOUND_RX_BEGIN, DM32_RX_BEGIN}, {SOUND_RX_END, DM32_RX_END}, {SOUND_RX_TALKER_BEGIN, DM32_CALLER_BEGIN},
        {SOUND_RX_TALKER_END, DM32_CALLER_END}, {SOUND_DMR_TX_START, DM32_DMR_TX_START},
        {SOUND_DMR_TX_STOP, DM32_DMR_TX_STOP}, {SOUND_POWER_ON, DM32_POWER_ON}, {SOUND_SMS, OPENDMR_SMS},
    };
    check("nothing playing at first", !sound_is_playing());
    on_block = see_playing;
    for (unsigned m = 0; m < sizeof(melodies) / sizeof(melodies[0]); m++) {
        char what[32];
        snprintf(what, sizeof(what), "melody %u", m);
        out_n = 0;
        int b = begins, e = ends;
        play(melodies[m].played);
        int end = check_melody(what, melodies[m].expected, 0, 2);
        check_int("nothing after the melody", out_n - end, 0);
        check_int("the speaker on once for a melody", begins - b, 1);
        check_int("the speaker off once after it", ends - e, 1);
    }
    check("sound_is_playing() while it plays", playing_seen);
    check("sound_is_playing() false once played", !sound_is_playing());
}

// The volume: settings.beep_volume_divider halves the level per step; sound_play_volume() its own
static void s_volume(void)
{
    settings.beep_volume_divider = 0;
    play(SOUND_KEY);
    check_melody("divider 0", SOUND_KEY, 0, 0);
    out_n = 0;
    settings.beep_volume_divider = 3;
    play(SOUND_KEY);
    check_melody("divider 3", SOUND_KEY, 0, 3);
    out_n = 0;
    sound_play_volume(SOUND_KEY_LONG, 1);
    run_task(NULL);
    check_melody("sound_play_volume(1)", SOUND_KEY_LONG, 0, 1);
}

// The prompt modes: silent plays nothing but the 1750 Hz tone heard while sending it; no key beep drops the three
// key beeps only
static int stop_after;
static void stop_at(int blocks)
{
    if (blocks == stop_after) {
        sound_play(NULL);
    }
}

static void s_prompt_modes(void)
{
    static const int16_t *const prompts[] = {SOUND_KEY, SOUND_KEY_LONG, SOUND_KEY_FIRST_ITEM, SOUND_ACK, SOUND_NACK,
                                             SOUND_RX_BEGIN, SOUND_RX_END, SOUND_DMR_TX_START, SOUND_SMS,
                                             SOUND_TOT_WARN};
    settings.audio_prompt_mode = SOUND_PROMPT_SILENT;
    for (unsigned i = 0; i < sizeof(prompts) / sizeof(prompts[0]); i++) {
        sound_play(prompts[i]);
        check("silent: nothing asked", !sound_is_playing());
    }
    run_task(NULL);
    check_int("silent: nothing played", out_n, 0);

    stop_after = 50;
    on_block = stop_at;
    play(SOUND_1750);
    check_note("silent: the 1750 Hz tone", 0, 1750, 100, 2, 0.01);
    check("stopped with sound_play(NULL) at its next block", (out_n >= 50 * 16) && (out_n <= 51 * 16));
    check_int("the speaker off after the stop", ends, 1);
    on_block = NULL;

    settings.audio_prompt_mode = SOUND_PROMPT_NO_KEY_BEEP;
    out_n = 0;
    for (int i = 0; i < 3; i++) {
        sound_play(prompts[i]);
        check("no key beep: a key beep not asked", !sound_is_playing());
    }
    play(SOUND_ACK);
    int end = check_melody("no key beep: a prompt", SOUND_ACK, 0, 2);
    check_int("no key beep: only the prompt", out_n, end);
    // #470: the time-out countdown, once a second in the last 5 s, is no key beep: heard with No key beep
    out_n = 0;
    play(SOUND_TOT_WARN);
    end = check_melody("no key beep: the time-out warning", SOUND_TOT_WARN, 0, 2);
    check("the time-out warning shorter than its second", (end > 0) && (end < 8000));

    settings.audio_prompt_mode = SOUND_PROMPT_BEEP;
    out_n = 0;
    play(SOUND_KEY);
    check_melody("beep: the key beep", SOUND_KEY, 0, 2);
}

// Another melody asked while one plays: the first stops at its next block, the second follows at once, the speaker
// kept on between them
static void replace_at(int blocks)
{
    if (blocks == 20) {
        sound_play(SOUND_KEY_LONG);
    }
}

static void s_replace(void)
{
    on_block = replace_at;
    play(SOUND_LOW_BATTERY);
    check_note("the first melody until replaced", 0, SOUND_LOW_BATTERY[0], 38, 2, 0.01);
    int at = 20 * 16; // from the block after the one that asked
    int end = check_melody("the second melody", SOUND_KEY_LONG, at, 2);
    check_int("nothing after the second", out_n, end);
    check_int("the speaker on once", begins, 1);
    check_int("the speaker off once", ends, 1);
}

// The FIFO full now and then: each block tried again, none lost
static void s_retry(void)
{
    refuse_every = 3;
    play(SOUND_ACK);
    check("blocks refused", puts_refused > 10);
    int end = check_melody("blocks refused now and then", SOUND_ACK, 0, 2);
    check_int("the whole melody", out_n, end);
    check_int("its samples", out_n, melody_samples(SOUND_ACK));
}

// DTMF: both tones of a digit, each within 1.8 % of its frequency (ITU-T Q.23 7) and at half the volume, no other
// row or column tone; the next digit follows on the speaker kept on; stopped with NULL
static void dtmf_steps(int blocks)
{
    if (blocks == 100) {
        sound_play_dtmf(852, 1477); // 9
    } else if (blocks == 200) {
        sound_play(NULL);
    }
}

static bool dtmf_first(int n)
{
    if (n == 0) {
        sound_play_dtmf(697, 1209); // 1
        return true;
    }
    return false;
}

static void s_dtmf(void)
{
    settings.beep_volume_divider = 1;
    on_block = dtmf_steps;
    run_task(dtmf_first);
    check("two digits played", out_n >= 200 * 16);
    int n = 96 * 16;
    dtmf_tone("digit 1", 0, n, 697, 1);
    dtmf_tone("digit 1", 0, n, 1209, 1);
    dtmf_tone("digit 9", 101 * 16, n, 852, 1);
    dtmf_tone("digit 9", 101 * 16, n, 1477, 1);
    dtmf_alone("digit 1", 0, n, 697, 1209);
    dtmf_alone("digit 9", 101 * 16, n, 852, 1477);
    check("the two tones summed at half each: within the volume", peak(0, out_n) <= (32767 >> 1) + 1);
    check_int("the speaker on once for both digits", begins, 1);
    check_int("the speaker off once", ends, 1);

    // A DTMF tone after it no longer has the second tone in a melody
    out_n = 0;
    on_block = NULL;
    play(SOUND_ACK);
    check_melody("a melody after DTMF", SOUND_ACK, 0, 1);
}

// The boot melody: only with the boot screen option; the codeplug's (note, length) pairs, notes semitones from 104 Hz,
// lengths 27 ms units, ended by a 0 length (each note within half a semitone); without one the power on melody, silent mode or not; an empty one silent
static double semitone(int note) { return 104.0 * pow(2.0, (note - 1) / 12.0); }

static void s_boot(void)
{
    settings.bitfield_options = 0;
    sound_play_boot();
    check("no boot screen option: no melody", !sound_is_playing());

    settings.bitfield_options = SETTINGS_BIT_BOOT_SCREEN;
    settings.audio_prompt_mode = SOUND_PROMPT_SILENT;
    sound_play_boot();
    run_task(NULL);
    check_melody("no boot melody in the codeplug: the power on one, silent mode or not", SOUND_POWER_ON, 0, 2);
    check_int("the power on melody whole", out_n, melody_samples(SOUND_POWER_ON));

    static const uint8_t song[] = {1, 4, 0, 1, 13, 3, 25, 2, 70, 2, 49, 2, 5, 0, 7, 9};
    memcpy(boot_data, song, sizeof(song));
    boot_length = sizeof(song);
    out_n = 0;
    sound_play_boot();
    run_task(NULL);
    int at = 0;
    at = check_note("boot note 1", at, (int)semitone(1), 4 * 27, 2, 0.029);
    at = check_note("boot pause", at, 0, 27, 2, 0.029);
    at = check_note("boot note 13", at, (int)semitone(13), 3 * 27, 2, 0.029);
    at = check_note("boot note 25", at, (int)semitone(25), 2 * 27, 2, 0.029);
    at = check_note("boot note 70, the highest (63)", at, (int)semitone(63), 2 * 27, 2, 0.029);
    at = check_note("boot note 49", at, (int)semitone(49), 2 * 27, 2, 0.029);
    check_int("nothing after the 0 length", out_n, at);

    static const uint8_t empty[] = {12, 0, 13, 4};
    memcpy(boot_data, empty, sizeof(empty));
    boot_length = sizeof(empty);
    out_n = 0;
    sound_play_boot();
    check("an empty boot melody: nothing", !sound_is_playing());

    boot_length = 512; // longer than 255 notes: not read
    sound_play_boot();
    run_task(NULL);
    check_int("a boot melody too long: the power on one", out_n, melody_samples(SOUND_POWER_ON));
}

// The low battery beep: when nothing plays, not while transmitting, then again every 2 minutes (#470); again at
// once after the battery was fine
static TickType_t until;
static bool idle_until(int n)
{
    (void)n;
    return now < until;
}

static void s_low_battery(void)
{
    battery_low = true;
    transmitting = true;
    until = now + 60000;
    run_task(idle_until);
    check_int("transmitting: no low battery beep", begins, 0);

    transmitting = false;
    TickType_t t0 = now;
    until = now + (4 * 60000) + 2000;
    run_task(idle_until);
    check_int("low battery for 4 minutes: three beeps", begins, 3);
    check("the first within a second", begin_t[0] - t0 <= 1000);
    check("the second 2 minutes on", (begin_t[1] - begin_t[0] >= 120000) && (begin_t[1] - begin_t[0] <= 122000));
    check("the third 2 minutes on", (begin_t[2] - begin_t[1] >= 120000) && (begin_t[2] - begin_t[1] <= 122000));
    check_melody("the low battery beep", SOUND_LOW_BATTERY, 0, 2);

    battery_low = false;
    until = now + 5000;
    run_task(idle_until);
    battery_low = true;
    until = now + 3000;
    TickType_t t1 = now;
    run_task(idle_until);
    check_int("low again after fine: at once", begins, 4);
    check("low again after fine: within a second", begin_t[3] - t1 <= 1000);
}

// The FM transmit tones: the patterns by their names, the stored choice loaded at the start, written only when
// changed, again after a write that failed
static int notes_in(const int16_t *m)
{
    int n = 0;
    for (int i = 0; m[i] >= 0; i += 2) {
        n += m[i] != 0;
    }
    return n;
}

static void s_tx_tones(void)
{
    check("off: no tone", sound_tx_tone(SOUND_TX_TONE_OFF) == NULL);
    check("past the patterns: no tone", sound_tx_tone(SOUND_TX_TONE_PATTERNS) == NULL);
    const int16_t *beep = sound_tx_tone(SOUND_TX_TONE_BEEP), *dbl = sound_tx_tone(SOUND_TX_TONE_DOUBLE);
    const int16_t *rise = sound_tx_tone(SOUND_TX_TONE_RISING), *fall = sound_tx_tone(SOUND_TX_TONE_FALLING);
    const int16_t *k = sound_tx_tone(SOUND_TX_TONE_MORSE_K);
    check("each pattern a melody", beep && dbl && rise && fall && k);
    if (!(beep && dbl && rise && fall && k)) {
        return;
    }
    check_int("a beep: one tone", notes_in(beep), 1);
    check_int("double: two tones", notes_in(dbl), 2);
    check("double: a pause between", dbl[2] == 0);
    check("rising: up", (notes_in(rise) == 2) && (rise[2] > rise[0]));
    check("falling: down", (notes_in(fall) == 2) && (fall[2] < fall[0]));
    check("Morse K: dah dit dah, a dah three dits", (notes_in(k) == 3) && (k[1] == 3 * k[5]) && (k[9] == k[1]));
    play(rise);
    int at = check_melody("rising played", rise, 0, 2);
    check_int("rising whole", out_n, at);

    check("no stored tones: the air level 5, local volume 2",
          (sound_tx_tones.air_level == 5) && (sound_tx_tones.local_volume == 2) && (sound_tx_tones.air_start == 0));
    sound_tx_tones_save();
    check_int("unchanged: not written", tone_writes, 0);
    sound_tx_tones.air_start = SOUND_TX_TONE_RISING;
    sound_tx_tones_changed();
    tone_write_fails = true;
    sound_tx_tones_save();
    tone_write_fails = false;
    sound_tx_tones_save();
    check_int("a failed write tried again", tone_writes, 2);
    sound_tx_tones_save();
    check_int("written: not again", tone_writes, 2);
    check_int("the choice stored", stored_tones.air_start, SOUND_TX_TONE_RISING);

    sound_tx_tones.air_start = 0;
    sound_start(); // the next power on
    check_int("the stored choice loaded at the start", sound_tx_tones.air_start, SOUND_TX_TONE_RISING);
}

static const scenario_t scenarios[] = {
    {"s_melodies", s_melodies},
    {"s_volume", s_volume},
    {"s_prompt_modes", s_prompt_modes},
    {"s_replace", s_replace},
    {"s_retry", s_retry},
    {"s_dtmf", s_dtmf},
    {"s_boot", s_boot},
    {"s_low_battery", s_low_battery},
    {"s_tx_tones", s_tx_tones},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, setup);
}

void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}
