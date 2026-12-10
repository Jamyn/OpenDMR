// The DMR call audio (src/dmr/dmr_sound.c, through dmr_sound_unit.c) on the PC: the codec's wav buffers, the playback
// and its PCM read interrupt, the mic capture and its PCM write interrupt, the receive AGC, the modem's registers as
// variables. Expected values from dmr_sound.c's comments: one frame of buffering (12 buffers) before the playback,
// silence when out of buffers (the 100 Hz buzz), the AGC's target peak of 2000 times the setting's factor (1, 2, 4 ..
// 128) at most 32 times, buffers no louder than a kerchunk (200) left out of it; the mic's level per buffer.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hw.h"
#include "dmr_compat.h"
#include "scenario.h"

#define BIT_MIC  (1u << 4) // AUDIO_CONTROL: the mic capture (PCM write interrupt)
#define BIT_PLAY (1u << 5) //   the playback (PCM read interrupt)
#define BIT_FM   (1u << 6) //   the FM audio path
#define SAMPLES  (WAV_BUFFER_SIZE / 2)

volatile uint32_t reg_audio_control, reg_interp_clear, reg_work_mode;
volatile uint8_t reg_soundbuf_rx[WAV_BUFFER_SIZE];
volatile uint32_t reg_soundbuf_tx[WAV_BUFFER_SIZE / 4];

settings_t settings;
volatile bool trxTransmissionEnabled;
static bool p25_on;
uint32_t p25_phy_work_mode = 0x55;
bool p25_phy_active(void) { return p25_on; }
void p25_ev_log(uint16_t event, uint16_t arg) { (void)event, (void)arg; }
uint32_t dmr_critical_enter(void) { return 0; }
void dmr_critical_exit(uint32_t state) { (void)state; }

static irq_handler_t pcm_read, pcm_write;
void irq_register(int irq, irq_handler_t handler)
{
    if (irq == 59 - 32) {
        pcm_read = handler;
    } else if (irq == 60 - 32) {
        pcm_write = handler;
    }
}

extern volatile int sound_rx_prebuffer;
extern volatile int16_t wavbuffer_count;
extern volatile bool isReceiving;
extern uint8_t *currentWaveBuffer;
typedef struct { // as src/dmr/dmr_sound.c's own mic_level_t (not in a header)
    int16_t min;
    int16_t max;
    uint32_t variance;
} mic_level_t;
extern mic_level_t mic_levels[];
extern volatile uint32_t mic_level_count;

/* ---- the codec's side ---- */

// a decoded buffer as the codec writes it (soundSetupBuffer(), 80 samples, soundStoreBuffer()): sample i of buffer n
static int16_t (*shape)(int n, int i);
static int16_t numbered(int n, int i) { return (int16_t)(n * 100 + i + 1); }

static void decode(int n)
{
    soundSetupBuffer();
    for (int i = 0; i < SAMPLES; i++) {
        int16_t s = shape(n, i);
        currentWaveBuffer[2 * i] = (uint8_t)s;
        currentWaveBuffer[2 * i + 1] = (uint8_t)((uint16_t)s >> 8);
    }
    soundStoreBuffer();
}

static int16_t played(int i) { return (int16_t)(reg_soundbuf_rx[2 * i] | (reg_soundbuf_rx[2 * i + 1] << 8)); }

static bool played_is(int n)
{
    for (int i = 0; i < SAMPLES; i++) {
        if (played(i) != shape(n, i)) {
            return false;
        }
    }
    return true;
}

static int played_peak(void)
{
    int p = 0;
    for (int i = 0; i < SAMPLES; i++) {
        int a = abs(played(i));
        p = (a > p) ? a : p;
    }
    return p;
}

static void setup(void)
{
    reg_audio_control = BIT_MIC | BIT_PLAY | BIT_FM; // as a restart through the bootloader leaves it
    shape = numbered;
    dmr_sound_init();
    soundInit();
}

/* ---- scenarios ---- */

// The capture and the playback off at the start, the two interrupts taken
static void d_init(void)
{
    check("the mic capture off at the start", !(reg_audio_control & BIT_MIC));
    check("the playback off at the start", !(reg_audio_control & BIT_PLAY));
    check("both interrupts cleared", (reg_interp_clear & (BIT_MIC | BIT_PLAY)) == (BIT_MIC | BIT_PLAY));
    check("the PCM read and write interrupts registered", pcm_read && pcm_write);
}

// One frame (12 buffers) before the playback; then each buffer in order at each PCM read interrupt; silence once
// none is left, and the playback again at the next 12
static void d_playback(void)
{
    reg_work_mode = 0;
    for (int n = 0; n < 11; n++) {
        decode(n);
        soundTickRXBuffer();
    }
    check("11 buffers: no playback yet", !(reg_audio_control & BIT_PLAY));
    decode(11);
    soundTickRXBuffer();
    check("12 buffers: the playback on", reg_audio_control & BIT_PLAY);
    check("the FM audio path off", !(reg_audio_control & BIT_FM));
    check_int("the modem in DMR", reg_work_mode, 0x6E);
    check("the first buffer played first", played_is(0));
    for (int n = 1; n < 12; n++) {
        reg_interp_clear = 0;
        pcm_read();
        char line[64];
        snprintf(line, sizeof(line), "buffer %d played in order", n);
        check(line, played_is(n));
        check("the read interrupt cleared", reg_interp_clear & BIT_PLAY);
    }
    pcm_read(); // none left
    check_int("none left: silence, not the last buffer again (the 100 Hz buzz)", played_peak(), 0);
    decode(20);
    soundTickRXBuffer();
    check("one buffer after running out: the playback waits", played_peak() == 0);
    for (int n = 21; n < 32; n++) {
        decode(n);
    }
    soundTickRXBuffer();
    check("12 again: the playback again", played_is(20));
}

// Transmitting: received buffers never played; P25 receiving: its own prebuffer and its own work mode kept
static void d_modes(void)
{
    trxTransmissionEnabled = true;
    for (int n = 0; n < 20; n++) {
        decode(n);
    }
    soundTickRXBuffer();
    check("transmitting: no playback", !(reg_audio_control & BIT_PLAY) && (played_peak() == 0));
    trxTransmissionEnabled = false;
    soundTerminateSound();
    check_int("not transmitting, terminated: the buffers emptied", wavbuffer_count, 0);

    p25_on = true;
    sound_rx_prebuffer = 4;
    reg_work_mode = 0x6E;
    for (int n = 0; n < 4; n++) {
        decode(n);
    }
    soundTickRXBuffer();
    check("P25: its prebuffer of 4", played_is(0));
    check_int("P25: the modem kept in its receive mode", reg_work_mode, 0x55);
}

// The ring of 30 buffers: no more stored when full, taken out in order across its end, nothing when empty
static void d_ring(void)
{
    for (int n = 0; n < WAV_BUFFER_COUNT + 5; n++) {
        decode(n);
    }
    check_int("full: 30 buffers", wavbuffer_count, WAV_BUFFER_COUNT);
    for (int round = 0; round < 3; round++) {
        for (int k = 0; k < 20; k++) {
            soundRetrieveBuffer();
            decode(1000 + round * 20 + k);
        }
    }
    bool in_order = true;
    for (int k = 0; k < WAV_BUFFER_COUNT; k++) {
        soundRetrieveBuffer();
        int16_t s = (int16_t)(currentWaveBuffer[0] | (currentWaveBuffer[1] << 8));
        in_order = in_order && (s == numbered(1060 - WAV_BUFFER_COUNT + k, 0));
    }
    check("the last 30 stored taken out in order", in_order);
    uint8_t *last = currentWaveBuffer;
    soundRetrieveBuffer();
    check("empty: nothing taken", (wavbuffer_count == 0) && (currentWaveBuffer == last));
}

// The ring full (the playback stalled): a buffer decoded then is not stored, the queued ones still played in order,
// each once (codec.c codecDecode() decodes without looking at the room left). Every check but the oldest's passes
// today: only the next one due is written over, by the newest
static void d_ring_full(void)
{
    for (int n = 0; n < WAV_BUFFER_COUNT; n++) {
        decode(n);
    }
    decode(WAV_BUFFER_COUNT); // one more
    check_int("30 buffers queued", wavbuffer_count, WAV_BUFFER_COUNT);
    soundTickRXBuffer();
    // the first played: the oldest (the known fault: the one decoded into the full ring, the newest, in its place)
    check("the first played: the oldest queued or the newest", played_is(0) || played_is(WAV_BUFFER_COUNT));
    check("the oldest queued played first, not written over by the next one decoded", played_is(0));
    for (int n = 1; n < WAV_BUFFER_COUNT; n++) {
        pcm_read();
        char line[64];
        snprintf(line, sizeof(line), "buffer %d played next, as decoded", n);
        check(line, played_is(n));
    }
    pcm_read();
    check_int("then silence: nothing else queued", played_peak(), 0);
}

// The AGC over a call: buffers decoded as they are played (one each PCM read)
static int amplitude;
static int16_t tone(int n, int i) { return (int16_t)lrint(amplitude * sin((n * SAMPLES + i) * 0.39)); }

static int play_call(int buffers)
{
    for (int n = 0; n < 12; n++) {
        decode(n);
    }
    soundTickRXBuffer();
    for (int n = 12; n < buffers; n++) {
        pcm_read();
        decode(n);
    }
    return played_peak();
}

static void agc_case(const char *what, uint8_t agc, int input, int want, double tolerance)
{
    char line[160];
    settings.dmr_rx_agc = agc;
    amplitude = input;
    int got = play_call(1200);
    snprintf(line, sizeof(line), "%s: peak %d in, %d out, expected %d", what, input, got, want);
    check(line, abs(got - want) <= want * tolerance);
    soundStopMicCapture(); // the call over, the buffers emptied
    pcm_read();            // silence: the average back to the default
}

static void d_agc(void)
{
    shape = tone;
    agc_case("AGC off: as decoded", 0, 500, 500, 0.01);
    agc_case("AGC 1: the peak to 2000", 1, 500, 2000, 0.05);
    agc_case("AGC 1: a loud call to 2000 too", 1, 8000, 2000, 0.05);
    agc_case("AGC 3: 2000 times 4", 3, 500, 8000, 0.05);
    agc_case("AGC 4: at most 32 times", 4, 250, 250 * 32, 0.05);
    // #448: the attack, a buffer the gain would take past 30000 played at most at 30000 (5 and 8 aim at 32000, 256000)
    agc_case("AGC 5: held at 30000", 5, 2000, 30000, 0.01);
    agc_case("AGC 8: held at 30000, not clipped to full scale", 8, 2000, 30000, 0.01);

    // a kerchunk's quiet buffers (peak 200 or less) leave the average: played with the gain of the voice before
    settings.dmr_rx_agc = 1;
    amplitude = 500;
    soundStopMicCapture();
    play_call(1200);
    amplitude = 100;
    for (int n = 0; n < 200; n++) {
        pcm_read();
        decode(n);
    }
    char line[96];
    snprintf(line, sizeof(line), "quiet buffers after a peak of 500: their gain kept (peak %d)", played_peak());
    check(line, abs(played_peak() - 400) <= 20);

    // a loud call at the loudest setting: every sample at most 30000 (#448: the attack), its sign kept
    settings.dmr_rx_agc = 8;
    amplitude = 4000;
    soundStopMicCapture(); // the last call's playback over
    play_call(400);
    bool sign_kept = true;
    for (int i = 0; i < SAMPLES; i++) {
        int16_t want = tone(400 - 12, i); // the last buffer played: 12 behind the last decoded
        sign_kept = sign_kept && (((want > 0) && (played(i) > 0)) || ((want < 0) && (played(i) < 0)) || (want == 0));
    }
    check("a loud call's samples keep their sign", sign_kept);
    snprintf(line, sizeof(line), "a loud call at AGC 8: peak %d, at most 30000", played_peak());
    check(line, (played_peak() > 29000) && (played_peak() <= 30000));

}

// The mic: captured only while transmitting, the playback stopped first (every transmission after the first was
// silent); a terminate from the receive side leaves it on; its level per buffer; stopped and emptied at the end
static void mic_buffer(int16_t dc, int16_t swing)
{
    volatile uint8_t *b = (volatile uint8_t *)reg_soundbuf_tx;
    for (int i = 0; i < SAMPLES; i++) {
        int16_t s = (int16_t)(dc + (((i / 4) % 2) ? -swing : swing));
        b[2 * i] = (uint8_t)s;
        b[2 * i + 1] = (uint8_t)((uint16_t)s >> 8);
    }
}

static void d_mic(void)
{
    check("not transmitting: no mic capture", !soundReceiveData());
    trxTransmissionEnabled = true;
    reg_audio_control |= BIT_PLAY; // left on by the last received call
    check("transmitting: the mic capture", soundReceiveData());
    check("the playback off first", !(reg_audio_control & BIT_PLAY));
    check("the mic capture on", (reg_audio_control & BIT_MIC) && isReceiving);

    mic_buffer(2470, 1000);
    reg_interp_clear = 0;
    pcm_write();
    check("the write interrupt cleared", reg_interp_clear & BIT_MIC);
    check_int("a mic buffer stored", wavbuffer_count, 1);
    check_int("its level counted", (long)mic_level_count, 1);
    check_int("its lowest sample", mic_levels[0].min, 1470);
    check_int("its highest sample", mic_levels[0].max, 3470);
    check_int("its variance / 16 around the DC", (long)mic_levels[0].variance, 1000L * 1000 / 16);
    soundRetrieveBuffer();
    bool same = true;
    for (int i = 0; i < WAV_BUFFER_SIZE; i++) {
        same = same && (currentWaveBuffer[i] == ((volatile uint8_t *)reg_soundbuf_tx)[i]);
    }
    check("the mic's samples to the encoder as they came", same);

    mic_buffer(2470, 0);
    pcm_write();
    check_int("a silent mic: no variance", (long)mic_levels[0].variance, 0);

    soundTerminateSound(); // a terminator from the repeater while transmitting
    check("a receive side terminate: the mic stays on", isReceiving && (reg_audio_control & BIT_MIC));
    for (int n = 0; n < 40; n++) {
        pcm_write();
    }
    check_int("captured until one short of full", wavbuffer_count, WAV_BUFFER_COUNT - 1);

    soundStopMicCapture();
    check("the transmission's end: the capture off", !isReceiving && !(reg_audio_control & BIT_MIC));
    check_int("its buffers dropped (never played as received audio)", wavbuffer_count, 0);
    reg_interp_clear = 0;
    pcm_write();
    check_int("no capture after it", wavbuffer_count, 0);
    check("not capturing: the write interrupt cleared all the same", reg_interp_clear & BIT_MIC);
    trxTransmissionEnabled = false;
}

// P25's mic capture without the DMR engine: 80 samples each, in order, none when empty
static void d_mic_p25(void)
{
    int16_t got[SAMPLES];
    reg_audio_control |= BIT_PLAY;
    sound_mic_start();
    check("the playback off, the mic on", !(reg_audio_control & BIT_PLAY) && (reg_audio_control & BIT_MIC));
    check("nothing to take yet", !sound_mic_take(got));
    for (int n = 0; n < 3; n++) {
        mic_buffer((int16_t)(100 * n), 50);
        pcm_write();
    }
    bool in_order = true;
    for (int n = 0; n < 3; n++) {
        in_order = in_order && sound_mic_take(got) && (got[0] == 100 * n + 50) && (got[4] == 100 * n - 50);
    }
    check("taken in order, as captured", in_order);
    check("all taken", !sound_mic_take(got));
}

static const scenario_t scenarios[] = {
    {"d_init", d_init},
    {"d_playback", d_playback},
    {"d_modes", d_modes},
    {"d_ring", d_ring},
    {"d_ring_full", d_ring_full},
    {"d_agc", d_agc},
    {"d_mic", d_mic},
    {"d_mic_p25", d_mic_p25},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, setup);
}
