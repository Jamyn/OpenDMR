// The receivers' glue (src/services/{nxdn,m17,ysf,dstar,p25}_radio.c) on the PC: afrx.c faked as its task runs them
// (afrx.h: rx_init, the recorded halves into samples(), poll(), the PTT's transmit(), end_call()), the layers below
// faked (the vocoder, the playback, the physical layer's transmit FIFO, the mic, the clock, the UI's events); the
// cores (nxdn_core.c ...) and last heard are the firmware's own.
#ifndef GLUE_H
#define GLUE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "afrx.h"

/* ---- checks: one scenario a run (harness.c), FAIL lines, END n at the end ---- */
extern int failures;
void check(const char *what, bool ok);
void check_int(const char *what, long got, long want);

typedef struct {
    const char *name;
    void (*run)(void);
} scenario_t;

/* ---- the clock: xTaskGetTickCount() in ms (configTICK_RATE_HZ 1000), systime_get_us() with it ---- */
extern uint32_t fake_ms;

/* ---- afrx.c, as its task runs a receiver: the glue's callbacks in afrx.c's order; not its recording, overlay, the
   PTT's timing or the FIFO's padding and draining (afrx_fifo_finish() returns at once) ---- */
extern const afrx_ops_t *fake_ops;  // afrx_start()'s
extern bool fake_modem_busy;        // afrx_start() refused (the modem another's)
extern int fake_rx_inits;
void glue_feed(const int16_t *x, int n); // recorded samples: halves of 256 into samples(), poll() after each (32 ms)
void glue_idle(uint32_t ms);             // no samples (silence recorded) for this long, poll() as the task does
void glue_poll(uint32_t ms);             // the clock on, poll() only (the recording stopped)
void glue_gone(uint32_t ms); // the transmitter gone, the squelch open: noise at the radio's level (rms 4650) this long

/* ---- the PTT and transmit(): the mic gives halves of 80 samples (10 ms), sample i of half k = k + 1 ---- */
extern int fake_mic_halves;        // the mic's halves given so far
extern int fake_mic_mode;          // 0: half k all k + 1; 1: a square wave +-4000, 20 samples a period; 2: DC 2400
extern int fake_ptt_release_after; // the PTT released once the mic gave this many halves (-1: never by itself)
extern bool fake_key_fails;        // afrx_fifo_key() false: the transmitter could not be keyed
extern int fake_fifo_prepares, fake_fifo_keys, fake_fifo_finishes;
extern bool fake_fifo_finish_keyed;
extern uint32_t fake_fifo_underruns;    // what afrx_fifo_finish() returns
extern uint32_t fake_mod_scale;         // afrx_fifo_prepare()'s
extern bool fake_low_power;             // afrx_fifo_key()'s
void glue_transmit(int mic_halves);     // the PTT held for so many mic halves: the task's transmit, as afrx.c does it
bool glue_data(void);                   // afrx_data() asked: the task's data(), as afrx.c does it (false: not asked)

/* ---- the physical layer's FIFO: the dibits put (4800 a second) ---- */
#define TX_MAX 200000
extern uint8_t fake_tx[TX_MAX];
extern int fake_tx_n;
extern int fake_tx_puts_before_key; // dibits put before afrx_fifo_key()
// the FIFO (p25_phy.c TX_FIFO): 4096 dibits, emptied by afrx_fifo_prepare(), drained at 4800 a second once keyed (not
// in blocks of 144 as the interrupt takes them); a put with no room for it wraps over what is not sent yet
// (p25_phy_tx_put() has no room check): counted
extern int fake_fifo_overflows;

/* ---- the vocoder: the encoder writes its frame from the mic's halves, the decoder keeps what it is given ---- */
#define VOX_MAX 512
extern uint8_t fake_decoded[VOX_MAX][9];
extern int fake_decoded_n;
extern int fake_vocoder_resets, fake_encodes;
void fake_ambe_for(int first_half, uint8_t out[9]); // the fake encoder's frame for mic halves first_half, +1
void fake_ambe_of(int a, int b, uint8_t out[9]);    // ... for the samples a (first half) and b (0, 0: silence)

/* ---- the playback (voice_play.c) ---- */
extern int fake_play_prepares, fake_play_ends, fake_play_puts, fake_play_starts, fake_play_stops;
extern bool fake_play_full; // voice_play_frame() NULL: the queue full
extern int fake_play_silent;     // frames put all 0 (the decoders' fakes write no 0: silence written in place of voice)
extern int fake_play_untouched;  // frames put with something of voice_play_frame()'s marker left: not written whole
extern int fake_decoded_in_place; // decodings straight into the frame voice_play_frame() gave
bool fake_is_play_frame(const int16_t *pcm); // the frame voice_play_frame() gave (a decoder fake counts its own)
// every decoding into the playback's frame and put, every frame put written whole
void check_playback(const char *what, int decoded);

/* ---- Codec 2 (c2dec.c, c2enc.c): the decoder keeps the frames, the encoder numbers its frames, keeps its input ---- */
#define C2_MAX 512
extern uint8_t fake_c2_decoded[C2_MAX][8];
extern int fake_c2_decoded_n, fake_c2_dec_inits, fake_c2_enc_inits;
extern int fake_c2_encodes;
extern int16_t fake_c2_enc_max[C2_MAX][2]; // each encoding's input: the largest |sample| of its two halves
extern int16_t fake_c2_enc_first[C2_MAX];  // its first sample
void fake_c2_frame(int k, uint8_t out[8]); // the fake encoder's k-th frame since c2enc_init()

/* ---- the radio's name (codeplug), the messages (sms.c) ---- */
extern const char *fake_radio_name; // codeplug_get_radio_name()'s: "VE3OWN"
extern char fake_sms_src[16], fake_sms_dst[16], fake_sms_text[200];
extern int fake_sms_n;

/* ---- the UI's events (the delay log is p25_radio.c's own) ---- */
extern int fake_signal_posts; // UI_EVENT_DATA / UI_DATA_SIGNAL posted

/* ---- the channel: symbols to 8 kHz discriminator samples (+3 = 9000), a little noise ---- */
#define AUDIO_MAX 400000
extern int16_t audio[AUDIO_MAX];
extern int audio_n;
void channel_reset(void);
void channel_quiet(int samples);
// dibits at symbols_per_s (NXDN48: 2400): 01 +3, 00 +1, 10 -1, 11 -3 (TIA-102.BAAA / NXDN TS 1-A 3.3-1)
void channel_symbols(const uint8_t *dibits, int count, int symbols_per_s);
// dibits at 4800 symbols/s shaped as C4FM's (YSF, P25): root raised cosine 0.2 (the receiver's p25_demod.c filter is
// its match); one stream until the next channel_quiet / _noise / _symbols (its tail made then), glue_feed_audio() makes
// what it can (all but the last 8 symbols)
void channel_symbols_rrc(const uint8_t *dibits, int count);
// bits (one a byte) at 4800 a second as GMSK's discriminator output (D-STAR): NRZ, a 1 positive (6000), through a
// Gaussian filter of BT 0.5, a DC of 1500 (the carrier's offset), as tests/dstar/test_dstar.py's gmsk(); one stream as
// channel_symbols_rrc()'s
void channel_bits_gmsk(const uint8_t *bits, int count);
void channel_symbols_m17(const uint8_t *dibits, int count); // the same at M17's root raised cosine 0.5
void channel_flush(void);  // the stream over: all of it into samples
void channel_render(void); // all whose symbols are in
void channel_noise(int samples, int rms); // noise alone, of this rms
void glue_feed_audio(void);              // all of audio[] into the receiver, then cleared

#endif
