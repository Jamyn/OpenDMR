// What the receivers' glue calls below it, faked (glue.h); afrx.c as its task runs a receiver (src/services/afrx.c:
// afrx_start() rx_init and the playback, the halves into samples() and poll() after them, the PTT: end_call, the
// playback and the recording off, transmit(), then rx_init and the playback again).
#include "glue.h"

#include "FreeRTOS.h"
#include "task.h"
#include "dmr_compat.h"
#include "dmr_ids.h"
#include "p25_phy.h"
#include "p25_radio.h"
#include "position.h"
#include "ui.h"
#include "vocoder.h"
#include "voice_play.h"

/* ---- the clock ---- */

uint32_t fake_ms = 1000;
static uint32_t us_extra;
static uint32_t delayed_in_tx; // ms of vTaskDelay() in one transmit(): a stuck loop ends as a failure, not a hang
static bool in_tx;

TickType_t xTaskGetTickCount(void) { return (TickType_t)fake_ms; }
uint32_t systime_get_ms(void) { return fake_ms; }
uint32_t systime_get_us(void) { return (fake_ms * 1000u) + (us_extra++ % 500u); }

static bool tx_want, tx_busy, running, data_want, stuck;
static bool fifo_keyed;
static uint32_t fifo_level; // dibits in the FIFO not sent yet

void vTaskDelay(const TickType_t ticks)
{
    fake_ms += (uint32_t)ticks;
    if (in_tx && ((delayed_in_tx += (uint32_t)ticks) > 60000u)) {
        if (!stuck) {
            printf("FAIL the transmission still waiting after 60 s\n");
            failures++;
            stuck = true;
        }
        tx_want = false;
        running = false;  // afrx_ptt_held() false: its loop must end
        fifo_level = 0;   // the FIFO empty: a wait for room ends
        fifo_keyed = false;
    }
}

/* ---- afrx.c ---- */

const afrx_ops_t *fake_ops;
bool fake_modem_busy;
int fake_rx_inits;
int fake_mic_halves;
int fake_mic_mode;
int fake_ptt_release_after = -1;
bool fake_key_fails;
int fake_fifo_keys, fake_fifo_finishes;
bool fake_fifo_finish_keyed;
uint32_t fake_fifo_underruns;
uint32_t fake_mod_scale;
bool fake_low_power;
uint32_t fake_p25_hang_ms = 400; // extra_options_p25_hang_ms(): its first step, the default (#498)
uint32_t extra_options_p25_hang_ms(void) { return fake_p25_hang_ms; }
static uint32_t rx_start_us;

static void receive_again(void)
{
    rx_start_us = systime_get_us();
    fake_ops->rx_init();
    fake_rx_inits++;
    if (fake_ops->play) {
        voice_play_start(fake_ops->play);
    }
}

bool afrx_start(const afrx_ops_t *ops)
{
    if (running) {
        return fake_ops == ops;
    }
    if (fake_modem_busy) {
        return false;
    }
    tx_want = false;
    fake_ops = ops;
    receive_again();
    running = true;
    return true;
}

void afrx_stop(void)
{
    if (!running || !fake_ops) {
        return;
    }
    running = false;
    voice_play_stop();
    if (fake_ops->end_call) {
        fake_ops->end_call();
    }
    fake_ops = NULL;
}

bool afrx_running(const afrx_ops_t *ops) { return running && (fake_ops == ops); }
void afrx_ptt(bool on) { tx_want = on; }
void afrx_data(void) { data_want = true; }
bool afrx_ptt_held(void)
{
    if ((fake_ptt_release_after >= 0) && (fake_mic_halves >= fake_ptt_release_after)) {
        tx_want = false; // the user let go
    }
    return tx_want && running;
}
bool afrx_transmitting(void) { return tx_want || tx_busy; }

bool afrx_sample_us(uint32_t at, uint32_t *us)
{
    *us = rx_start_us + (uint32_t)(((uint64_t)at * 125u + 125u * 16u) >> 4);
    return true;
}

void afrx_fifo_prepare(uint32_t mod_scale)
{
    fifo_level = 0; // p25_phy_tx_reset()
    fifo_keyed = false;
    fake_mod_scale = mod_scale;
}

static uint32_t fifo_ms, fifo_frac; // the time the level was last brought up to, the part of a dibit sent since
int fake_fifo_overflows;

// sent since: 4.8 dibits a ms while keyed; an empty FIFO sends zeros and takes nothing (no credit for later puts)
static void fifo_update(void)
{
    if (fifo_keyed) {
        uint32_t d = ((fake_ms - fifo_ms) * 24u) + fifo_frac;
        uint32_t sent = d / 5u;
        fifo_frac = d % 5u;
        fifo_level = (sent >= fifo_level) ? 0 : (fifo_level - sent);
        if (!fifo_level) {
            fifo_frac = 0;
        }
    }
    fifo_ms = fake_ms;
}

uint32_t p25_phy_tx_room(void)
{
    fifo_update();
    return 4096u - fifo_level;
}

bool afrx_fifo_key(bool low_power)
{
    fake_fifo_keys++;
    if (!fake_key_fails) {
        fifo_update();
        fifo_keyed = true;
        fifo_frac = 0;
    }
    fake_low_power = low_power;
    fake_tx_puts_before_key = fake_tx_n;
    return !fake_key_fails;
}

bool afrx_fifo_key_at(bool low_power, uint32_t at)
{
    (void)at;
    return afrx_fifo_key(low_power);
}

uint32_t afrx_fifo_finish(bool keyed)
{
    fifo_keyed = false; // padded and sent out (afrx.c), the transmitter off
    fifo_level = 0;
    fake_fifo_finishes++;
    fake_fifo_finish_keyed = keyed;
    return keyed ? fake_fifo_underruns : 0;
}

static int16_t half_buf[256];

void glue_feed(const int16_t *x, int n)
{
    while ((n > 0) && running) {
        int k = (n > 256) ? 256 : n;

        memcpy(half_buf, x, (size_t)k * sizeof(int16_t));
        fake_ms += (uint32_t)(k / 8); // 8 samples a ms
        fake_ops->samples(half_buf, k);
        if (running && fake_ops->poll) {
            fake_ops->poll();
        }
        x += k;
        n -= k;
    }
}

void glue_feed_audio(void)
{
    channel_render();
    glue_feed(audio, audio_n);
    audio_n = 0;
}

void glue_idle(uint32_t ms)
{
    int keep = audio_n;

    channel_noise((int)(ms * 8u), 150);
    glue_feed(audio + keep, audio_n - keep);
    audio_n = keep;
}

void glue_gone(uint32_t ms)
{
    int keep = audio_n;

    channel_noise((int)(ms * 8u), 4650);
    glue_feed(audio + keep, audio_n - keep);
    audio_n = keep;
}

void glue_poll(uint32_t ms)
{
    for (uint32_t t = 0; (t < ms) && running; t += 4) {
        fake_ms += 4;
        if (fake_ops->poll) {
            fake_ops->poll();
        }
    }
}

void glue_transmit(int mic_halves)
{
    fake_mic_halves = 0;
    fake_ptt_release_after = mic_halves;
    afrx_ptt(true);
    if (!running || !fake_ops || !fake_ops->transmit) {
        return;
    }
    tx_busy = true; // afrx.c transmit()
    if (fake_ops->end_call) {
        fake_ops->end_call();
    }
    voice_play_stop();
    in_tx = true;
    delayed_in_tx = 0;
    fake_ops->transmit();
    in_tx = false;
    tx_want = false;
    if (running) {
        receive_again();
    }
    tx_busy = false;
}

bool glue_data(void)
{
    if (!data_want || !running || !fake_ops || !fake_ops->data) {
        return false;
    }
    data_want = false;
    tx_busy = true; // afrx.c: the playback and the recording off, data(), then receiving again
    if (fake_ops->end_call) {
        fake_ops->end_call();
    }
    voice_play_stop();
    in_tx = true;
    delayed_in_tx = 0;
    fake_ops->data();
    in_tx = false;
    if (running) {
        receive_again();
    }
    tx_busy = false;
    return true;
}

/* ---- the mic ---- */

void sound_mic_start(void) {}
void soundStopMicCapture(void) {}
bool sound_mic_take(int16_t out[WAV_BUFFER_SIZE / 2])
{
    for (int i = 0; i < WAV_BUFFER_SIZE / 2; i++) {
        out[i] = (int16_t)((fake_mic_mode == 1) ? (((i % 20) < 10) ? 4000 : -4000)
                           : (fake_mic_mode == 2) ? 2400 : (fake_mic_halves + 1));
    }
    fake_mic_halves++;
    fake_ms += 10;
    return true;
}

/* ---- the physical layer's transmit FIFO ---- */

uint8_t fake_tx[TX_MAX];
int fake_tx_n;
int fake_tx_puts_before_key;

void p25_phy_tx_put(const uint8_t *dibits, int n)
{
    if ((uint32_t)n > p25_phy_tx_room()) {
        if (!fake_fifo_overflows) { // the real FIFO wraps over what is not sent yet: a failure in any scenario
            printf("FAIL the transmit FIFO overfilled (%d dibits put, room for %u)\n", n, (unsigned)p25_phy_tx_room());
            failures++;
        }
        fake_fifo_overflows++;
    }
    fifo_level += (uint32_t)n;
    for (int i = 0; (i < n) && (fake_tx_n < TX_MAX); i++) {
        fake_tx[fake_tx_n++] = dibits[i] & 3;
    }
}

/* ---- the vocoder ---- */

uint8_t fake_decoded[VOX_MAX][9];
int fake_decoded_n;
int fake_vocoder_resets;

void fake_ambe_of(int a, int b, uint8_t out[9])
{
    out[0] = (uint8_t)a;
    out[1] = (uint8_t)(a >> 8);
    out[2] = (uint8_t)b;
    out[3] = (uint8_t)(b >> 8);
    for (int i = 4; i < 9; i++) {
        out[i] = (uint8_t)((a * 7) + (b * 3) + (i * 29));
    }
}

void fake_ambe_for(int first_half, uint8_t out[9])
{
    fake_ambe_of(first_half + 1, first_half + 2, out);
}

void vocoderReset(void) { fake_vocoder_resets++; }
void vocoderEncodeFrame(const int16_t *pcm, uint8_t *out9)
{
    fake_ambe_of(pcm[0], pcm[80], out9);
}
static int16_t play_frame[VOICE_PLAY_SAMPLES];
int fake_decoded_in_place;

bool fake_is_play_frame(const int16_t *pcm) { return pcm == play_frame; }

void vocoderDecodeFrame(const uint8_t *in9, int16_t *pcm)
{
    fake_decoded_in_place += pcm == play_frame;
    if (fake_decoded_n < VOX_MAX) {
        memcpy(fake_decoded[fake_decoded_n++], in9, 9);
    }
    for (int i = 0; i < VOICE_PLAY_SAMPLES; i++) {
        pcm[i] = (int16_t)(in9[i % 9] | 1); // speech: never 0
    }
}

/* ---- the playback ---- */

int fake_play_prepares, fake_play_ends, fake_play_puts, fake_play_stops;
bool fake_play_full;

void voice_play_start(const voice_play_cfg_t *cfg)
{
    (void)cfg;
}
void voice_play_stop(void) { fake_play_stops++; }
void voice_play_prepare(void) { fake_play_prepares++; }
int fake_play_silent, fake_play_untouched;
int16_t *voice_play_frame(void)
{
    if (fake_play_full) {
        return NULL;
    }
    for (int i = 0; i < VOICE_PLAY_SAMPLES; i++) {
        play_frame[i] = 0x7777; // what was there: neither silence nor a decoder's
    }
    return play_frame;
}
void voice_play_put(void)
{
    bool silent = true, untouched = false;
    for (int i = 0; i < VOICE_PLAY_SAMPLES; i++) {
        silent &= play_frame[i] == 0;
        untouched |= play_frame[i] == 0x7777;
    }
    fake_play_silent += silent;
    fake_play_untouched += untouched;
    fake_play_puts++;
}
void voice_play_end(void) { fake_play_ends++; }

/* ---- Codec 2 ---- */

#include "c2dec.h"
#include "c2enc.h"

uint8_t fake_c2_decoded[C2_MAX][8];
int fake_c2_decoded_n;
int fake_c2_encodes;
int16_t fake_c2_enc_max[C2_MAX][2];
const int16_t c2_sintab[1024]; // the test sweep's (m17_tx_source 1), not tested here
static int c2_enc_k;

void fake_c2_frame(int k, uint8_t out[8])
{
    for (int i = 0; i < 8; i++) {
        out[i] = (uint8_t)((k * 13) + (i * 41) + 7);
    }
}

void c2dec_init(c2dec_t *d)
{
    (void)d;
}

void c2dec_decode(c2dec_t *d, const uint8_t frame[C2DEC_BYTES], int16_t pcm[C2DEC_SAMPLES])
{
    (void)d;
    fake_decoded_in_place += pcm == play_frame;
    if (fake_c2_decoded_n < C2_MAX) {
        memcpy(fake_c2_decoded[fake_c2_decoded_n++], frame, 8);
    }
    for (int i = 0; i < C2DEC_SAMPLES; i++) {
        pcm[i] = (int16_t)(frame[i % 8] | 1); // speech: never 0
    }
}

void c2enc_init(c2enc_t *e)
{
    (void)e;
    c2_enc_k = 0;
}

void c2enc_encode(c2enc_t *e, const int16_t pcm[C2DEC_SAMPLES], uint8_t frame[C2DEC_BYTES])
{
    (void)e;
    if (fake_c2_encodes < C2_MAX) {
        for (int h = 0; h < 2; h++) {
            int m = 0;
            for (int i = 0; i < C2DEC_N; i++) {
                int a = pcm[(h * C2DEC_N) + i];
                m = (a < 0 ? -a : a) > m ? (a < 0 ? -a : a) : m;
            }
            fake_c2_enc_max[fake_c2_encodes][h] = (int16_t)m;
        }
    }
    fake_c2_encodes++;
    fake_c2_frame(c2_enc_k++, frame);
}

/* ---- the radio's name, the messages ---- */

char fake_sms_src[16], fake_sms_dst[16], fake_sms_text[200];
int fake_sms_n;

const char *fake_radio_name = "VE3OWN";

void codeplug_get_radio_name(char *out)
{
    strcpy(out, fake_radio_name);
}

void sms_m17_text(const char *src, const char *dst, const char *text)
{
    fake_sms_n++;
    snprintf(fake_sms_src, sizeof(fake_sms_src), "%s", src);
    snprintf(fake_sms_dst, sizeof(fake_sms_dst), "%s", dst);
    snprintf(fake_sms_text, sizeof(fake_sms_text), "%s", text);
}

/* ---- the UI, the IDs, the delay log, the flash ---- */

int fake_signal_posts;

bool ui_post(const ui_event_t *ev)
{
    if ((ev->type == UI_EVENT_DATA) && (ev->what & UI_DATA_SIGNAL)) {
        fake_signal_posts++;
    }
    return true;
}

// dmr_ids.c's rule with the P25 lookup on (its default, #126): DMR and P25 callers looked up, the others not
bool dmr_ids_lookup_for(uint8_t mode)
{
    return (mode == CODEPLUG_MODE_DMR) || (mode == CODEPLUG_MODE_P25);
}

void dmr_ids_caller_text(uint32_t id, char *text, size_t size)
{
    if (id == 1234) {
        snprintf(text, size, "VE3NXD Nadia");
    } else if (size) {
        text[0] = '\0';
    }
}

bool flash_read(uint32_t address, uint8_t *data, uint32_t length)
{
    (void)address;
    memset(data, 0, length);
    return true;
}

/* ---- one thread on the PC: the critical sections need nothing ---- */

void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}

/* ---- the radio's own position (position.c): what ysf_radio.c sends in a YSF call's GPS data ---- */

bool fake_own_position;
int32_t fake_own_lat, fake_own_lon;

bool position_own(int32_t *latitude_e5, int32_t *longitude_e5)
{
    if (!fake_own_position) {
        return false;
    }
    *latitude_e5 = fake_own_lat;
    *longitude_e5 = fake_own_lon;
    return true;
}
