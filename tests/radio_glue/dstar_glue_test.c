// src/services/dstar_radio.c, the D-STAR receiver's glue (its header comment and dstar_radio.h). Receive: calls made
// with the core's own transmitter pieces (the frame sync, dstar_header_encode(), voice frames with
// dstar_tx_slow_data(), the end pattern) as GMSK (glue.h) into the firmware's demodulator (dstar_demod.c); checked: the
// call shown (from the header, or late once a data sync confirms the frames, the callsigns from the header resent in
// the slow data), the slow data's message, every AMBE frame to the vocoder in order and bit for bit, the end on the end
// pattern or 300 ms without a frame. Transmit: the FIFO's symbols (only +3 and -3) as bits into the core's receiver:
// the header from the radio's name and the D-STAR settings (YOUR, MY2, the repeater on a repeater channel), the
// encoder's frames in order, the message, the end pattern.
#include "glue.h"

#include "custom_data.h"
#include "dstar_core.h"
#include "dstar_radio.h"
#include "vocoder.h"

// dstar_radio.c's settings over the cable (no header has them)
extern volatile uint32_t dstar_tx_dev, dstar_tx_lead, dstar_tx_low_power, dstar_tx_stats[4];

/* ---- the D-STAR settings block (custom_data.c): absent, or these 48 bytes ---- */

static dstar_settings_t settings;
static int settings_length; // 0: no block

uint32_t custom_data_find(uint32_t type, uint32_t *length)
{
    if ((type != CUSTOM_DATA_TYPE_DSTAR) || !settings_length) {
        return 0;
    }
    *length = (uint32_t)settings_length;
    return 0x1000;
}

bool custom_data_read(uint32_t type, uint8_t *data, uint32_t length)
{
    if ((type != CUSTOM_DATA_TYPE_DSTAR) || ((int)length != settings_length)) {
        return false;
    }
    memcpy(data, &settings, length);
    return true;
}

static void settings_set(const char *your, const char *my2, const char *rpt, char module, const char *msg)
{
    memset(&settings, 0xFF, sizeof(settings)); // never written: 0xFF
    settings.version = DSTAR_SETTINGS_VERSION;
    settings.module = module;
    memcpy(settings.your, your, strlen(your));
    memcpy(settings.my2, my2, strlen(my2));
    memcpy(settings.rpt_call, rpt, strlen(rpt));
    memcpy(settings.message, msg, strlen(msg));
    settings_length = (int)sizeof(settings);
}

/* ---- the vocoder's D-STAR side: the encoder a frame late (its first gives none) ---- */

static bool enc_primed;
static uint8_t enc_prev[9];
static int dstar_resets;

void vocoderDecodeFrameDstar(const uint8_t *in9, int16_t *pcm)
{
    vocoderDecodeFrame(in9, pcm); // kept as the other modes' (fakes.c)
}

bool vocoderEncodeFrameDstar(const int16_t *pcm, uint8_t *out9)
{
    bool had = enc_primed;
    memcpy(out9, enc_prev, 9);
    fake_ambe_of(pcm[0], pcm[80], enc_prev);
    enc_primed = true;
    return had;
}

static void encoder_reset_watch(void)
{
    if (fake_vocoder_resets != dstar_resets) { // vocoderReset(): the encoder from the start
        dstar_resets = fake_vocoder_resets;
        enc_primed = false;
    }
}

/* ---- a call on the air ---- */

static uint8_t sent[256][9];
static int sent_n;
static uint8_t hdr[DSTAR_HEADER_BYTES];

static void air_bits(const uint8_t *b, int n)
{
    channel_bits_gmsk(b, n);
}

static void air_header(const char *my1, const char *my2, const char *your, bool send, bool good_fcs)
{
    static uint8_t bits[DSTAR_HEADER_BITS];
    uint8_t lead[64];

    dstar_header_make(hdr, my1, my2, your, "DIRECT", "DIRECT");
    for (int i = 0; i < 64; i++) {
        lead[i] = (uint8_t)!(i & 1);
    }
    air_bits(lead, 64);
    if (send) {
        uint8_t h[DSTAR_HEADER_BYTES];
        memcpy(h, hdr, sizeof(h));
        if (!good_fcs) {
            h[DSTAR_HEADER_BYTES - 1] ^= 0x5A;
        }
        air_bits(dstar_frame_sync, DSTAR_SYNC_BITS);
        dstar_header_encode(h, bits);
        air_bits(bits, DSTAR_HEADER_BITS);
    }
}

// voice frames n0 .. n0 + count - 1 of the transmission (0: the first after the header, with the data sync)
static void air_voice(uint32_t n0, int count, const char *msg)
{
    uint8_t frame[12], bits[DSTAR_FRAME_BITS];

    for (int k = 0; k < count; k++) {
        for (int b = 0; b < 9; b++) {
            frame[b] = (uint8_t)((23 * (sent_n + 1)) + (19 * b) + 11);
        }
        memcpy(sent[sent_n++], frame, 9);
        dstar_tx_slow_data(hdr, msg, n0 + (uint32_t)k, &frame[9]);
        dstar_bits_of(frame, 12, bits);
        air_bits(bits, DSTAR_FRAME_BITS);
    }
}

static void air_end(void)
{
    air_bits(dstar_end_pattern, DSTAR_END_BITS);
}

static bool call_now(dstar_call_t *c)
{
    return dstar_radio_call(c);
}

// the AMBE frames decoded: those sent from first, count of them (and up to extra more: noise read on), in order
static void check_voice(const char *what, int first, int count, int extra)
{
    char line[96];

    check_playback(what, fake_decoded_n);
    snprintf(line, sizeof(line), "%s: AMBE frames decoded", what);
    if (extra) {
        check(line, (fake_decoded_n >= count) && (fake_decoded_n <= count + extra));
    } else {
        check_int(line, fake_decoded_n, count);
    }
    for (int i = 0; (i < count) && (i < fake_decoded_n); i++) {
        if (memcmp(fake_decoded[i], sent[first + i], 9) != 0) {
            snprintf(line, sizeof(line), "%s: AMBE frame %d as sent", what, i);
            check(line, false);
            return;
        }
    }
}

/* ---- receive ---- */

// A call with its header: shown with every callsign while on, the message once its superframe is in, every AMBE frame
// decoded in order, the end pattern ends it at once
static void rx_call(void)
{
    dstar_call_t c;

    dstar_radio_start();
    channel_quiet(1600);
    air_header("VE3DST", "ID51", "CQCQCQ", true, true);
    air_voice(0, 30, "hello from VE3DST");
    glue_feed_audio();
    check("in the call, its header", call_now(&c) && c.header);
    check("MY1 MY2 YOUR RPT1 RPT2", (strcmp(c.my1, "VE3DST") == 0) && (strcmp(c.my2, "ID51") == 0) &&
                                        (strcmp(c.ur, "CQCQCQ") == 0) && (strcmp(c.rpt1, "DIRECT") == 0) &&
                                        (strcmp(c.rpt2, "DIRECT") == 0));
    check("the message", strcmp(c.msg, "hello from VE3DST") == 0);
    check_int("the speaker made ready once", fake_play_prepares, 1);
    air_end();
    glue_feed_audio();
    glue_gone(40);
    check("the end pattern ended it", !call_now(&c));
    check("the playback told the call ended", fake_play_ends >= 1);
    check_voice("call", 0, 30, 0);
    check_int("one call counted", (long)dstar_radio_stats.calls, 1);
}

// Joined late (the header missed): the first data sync finds the frames, the next confirms them and the call begins
// (frames of AMBE needing corrections: not at once); the callsigns from the header resent in the slow data
static void rx_late(void)
{
    dstar_call_t c;

    dstar_radio_start();
    channel_quiet(1600);
    air_header("VE3LAT", "ID51", "CQCQCQ", false, true);
    air_voice(5, 60, NULL); // from the 6th frame on: the data syncs at 21 and 42
    glue_feed_audio();
    check("in the call", call_now(&c));
    check("the callsigns from the resent header", c.header && (strcmp(c.my1, "VE3LAT") == 0));
    air_end();
    glue_feed_audio();
    glue_gone(40);
    // sent: frames 5 .. 64; the data syncs at 21 and 42: decoded from frame 42 (sent[37]) on
    check_voice("joined late", 37, 23, 0);
}

// A header whose P_FCS is wrong: no call from it (its callsigns not trusted); the voice frames still begin one at the
// data sync
static void rx_bad_header(void)
{
    dstar_call_t c;

    dstar_radio_start();
    channel_quiet(1600);
    air_header("VE3BAD", "ID51", "CQCQCQ", true, false);
    air_voice(0, 2, NULL);
    glue_feed_audio();
    check("a bad header: no call", !call_now(&c));
    air_voice(2, 40, NULL);
    glue_feed_audio();
    check("then a call on the frames", call_now(&c));
    check("the header counted bad (the counters as of the frames' events)", dstar_radio_stats.headers_bad == 1);
}

// No end pattern: the receiver reads frames on where they should be until LOST_MISSES (3) data syncs in a row are
// missed, playing the noise as voice, then the call ends. At most 63 frames (the third sync): fewer misses pass too
static void rx_timeout(void)
{
    dstar_call_t c;

    dstar_radio_start();
    channel_quiet(1600);
    air_header("VE3DST", "", "CQCQCQ", true, true);
    air_voice(0, 10, NULL);
    glue_feed_audio();
    glue_gone(200);
    check("200 ms on: still in the call", call_now(&c));
    glue_gone(1000);
    check("1.2 s on: ended", !call_now(&c));
    check_voice("timed out", 0, 10, 3 * 21 - 10);
}

// The playback full: the newest frames dropped, counted, not decoded
static void rx_playback_full(void)
{
    dstar_radio_start();
    fake_play_full = true;
    channel_quiet(1600);
    air_header("VE3DST", "", "CQCQCQ", true, true);
    air_voice(0, 10, NULL);
    air_end();
    glue_feed_audio();
    glue_gone(40);
    check_int("nothing decoded", fake_decoded_n, 0);
    check_int("the drops counted", (long)dstar_radio_stats.pcm_drops, 10);
}

// Noise at the radio's level, 10 s: no call, nothing decoded
static void rx_noise(void)
{
    dstar_call_t c;

    dstar_radio_start();
    for (int s = 0; s < 10; s++) {
        channel_noise(8000, 4650);
        glue_feed_audio();
        check("noise: no call", !call_now(&c));
    }
    check_int("noise: nothing decoded", fake_decoded_n, 0);
}

// Stopped in a call: no call, shown so; started again: a call taken
static void rx_stop_start(void)
{
    dstar_call_t c;
    int posts;

    dstar_radio_start();
    channel_quiet(1600);
    air_header("VE3DST", "", "CQCQCQ", true, true);
    air_voice(0, 5, NULL);
    glue_feed_audio();
    check("in the call", call_now(&c));
    posts = fake_signal_posts;
    dstar_radio_stop();
    check("stopped: no call", !call_now(&c));
    check("stopped: shown", fake_signal_posts > posts);
    dstar_radio_stop();
    fake_modem_busy = true;
    dstar_radio_start();
    check("the modem another's: not started", fake_ops == NULL);
    fake_modem_busy = false;
    dstar_radio_start();
    sent_n = 0;
    fake_decoded_n = fake_decoded_in_place = fake_play_puts = fake_play_silent = 0;
    channel_quiet(1600);
    air_header("VE3TWO", "", "CQCQCQ", true, true);
    air_voice(0, 5, NULL);
    air_end();
    glue_feed_audio();
    glue_gone(40);
    check_voice("after the restart", 0, 5, 0);
}

// The scan's and the dual watch's D-STAR signal, dstar_radio_heard_within(), comes with audit C-05's fix:
// test_radio_glue.py defines DSTAR_HEARD_WITHIN once dstar_radio.h has it. Before: never heard
#ifdef DSTAR_HEARD_WITHIN
#define heard_within dstar_radio_heard_within
#else
static bool heard_within(uint32_t ms)
{
    (void)ms;
    return false;
}
#endif

// Heard (the scan stops, the dual watch checks the path): a header, a late entry once a data sync confirms its frames,
// a data sync in the call. Not the frames read on noise after the signal went (the call kept until 3 syncs are missed)
static void rx_heard(void)
{
    dstar_radio_start();
    channel_quiet(1600);
    glue_feed_audio();
    check("quiet: not heard", !heard_within(10000));
    air_header("VE3DST", "", "CQCQCQ", true, true);
    air_voice(0, 10, NULL);
    glue_feed_audio();
    check("a header: heard", heard_within(300));
    glue_gone(1000);
    check("the transmitter gone 1 s, its call still read on: not heard in the last 0.5 s", !heard_within(500));
    dstar_radio_stop();
    dstar_radio_start();
    check("started again: not heard", !heard_within(10000));

    channel_quiet(1600);
    air_header("VE3LAT", "", "CQCQCQ", false, true);
    air_voice(5, 20, NULL); // the data sync at 21 finds the frames (not at once: AMBE needing corrections)
    glue_feed_audio();
    check("joined late, before the next data sync: not heard", !heard_within(10000));
    air_voice(25, 20, NULL); // the data sync at 42 confirms them
    glue_feed_audio();
    check("joined late, the next data sync: heard", heard_within(200));
}

/* ---- transmit: the FIFO's symbols as bits into the core's receiver ---- */

static struct {
    int headers, ends, frames;
    bool header_ok, only_pm3;
    uint8_t header[DSTAR_HEADER_BYTES];
    uint8_t voice[256][9];
    char msg[DSTAR_MSG_LEN + 1];
} got;

static void decode_tx(int lead)
{
    static dstar_rx r;

    memset(&got, 0, sizeof(got));
    got.only_pm3 = true;
    dstar_rx_init(&r);
    for (int i = 0; i < fake_tx_n; i++) {
        got.only_pm3 &= (fake_tx[i] == 1) || (fake_tx[i] == 3);
        if ((i < lead) && (fake_tx[i] != ((i & 1) ? 3 : 1))) {
            got.only_pm3 = false; // the bit sync: 1010 ...
        }
        switch (dstar_rx_bit(&r, fake_tx[i] == 1)) {
        case DSTAR_RX_HEADER:
            got.headers++;
            got.header_ok = r.header_ok;
            memcpy(got.header, r.header, sizeof(got.header));
            break;
        case DSTAR_RX_VOICE:
            if (got.frames < 256) {
                memcpy(got.voice[got.frames], r.voice, 9);
            }
            got.frames++;
            if (r.msg_new) {
                memcpy(got.msg, r.msg, sizeof(got.msg));
            }
            break;
        case DSTAR_RX_END:
            got.ends++;
            break;
        default:
            break;
        }
    }
}

static void check_header(const char *what, const char *my2, const char *ur, const char *rpt1, const char *rpt2)
{
    char line[120], f[9];

    snprintf(line, sizeof(line), "%s: one header, its P_FCS right", what);
    check(line, (got.headers == 1) && got.header_ok);
    dstar_field(&got.header[DSTAR_H_MY1], 8, f);
    snprintf(line, sizeof(line), "%s: MY1 the radio's name", what);
    check(line, strcmp(f, "VE3OWN") == 0);
    dstar_field(&got.header[DSTAR_H_MY2], 4, f);
    snprintf(line, sizeof(line), "%s: MY2 %s (is %s)", what, my2, f);
    check(line, strcmp(f, my2) == 0);
    dstar_field(&got.header[DSTAR_H_YOUR], 8, f);
    snprintf(line, sizeof(line), "%s: YOUR %s (is %s)", what, ur, f);
    check(line, strcmp(f, ur) == 0);
    dstar_field(&got.header[DSTAR_H_RPT1], 8, f);
    snprintf(line, sizeof(line), "%s: RPT1 %s (is %s)", what, rpt1, f);
    check(line, strcmp(f, rpt1) == 0);
    dstar_field(&got.header[DSTAR_H_RPT2], 8, f);
    snprintf(line, sizeof(line), "%s: RPT2 %s (is %s)", what, rpt2, f);
    check(line, strcmp(f, rpt2) == 0);
}

// the voice frames sent: the encoder's, a frame late (its first gives none): frame i of mic halves 2i, 2i + 1
static void check_tx_voice(const char *what, int frames)
{
    char line[96];
    uint8_t want[9];

    snprintf(line, sizeof(line), "%s: voice frames on the air", what);
    check_int(line, got.frames, frames);
    for (int i = 0; (i < frames) && (i < got.frames); i++) {
        fake_ambe_for(2 * i, want);
        if (memcmp(got.voice[i], want, 9) != 0) {
            snprintf(line, sizeof(line), "%s: voice frame %d as encoded", what, i);
            check(line, false);
            return;
        }
    }
    snprintf(line, sizeof(line), "%s: then the end pattern", what);
    check(line, got.ends >= 1);
    snprintf(line, sizeof(line), "%s: only +3 and -3, the bit sync 1010 ...", what);
    check(line, got.only_pm3);
    snprintf(line, sizeof(line), "%s: the FIFO never overfilled", what);
    check_int(line, fake_fifo_overflows, 0);
}

static void transmit(int halves)
{
    fake_mic_halves = 0;
    fake_ptt_release_after = halves;
    encoder_reset_watch();
    enc_primed = false; // vocoderReset() at transmit()'s start: watched before the first encoding
    glue_transmit(halves);
}

// 1 s held (100 mic halves: 50 encodings, the first giving none: 49 frames) with the settings' YOUR, MY2 and message;
// a simplex channel: DIRECT; keyed after the bit sync, the frame sync and the header, at D-STAR's deviation
static void tx_call(void)
{
    settings_set("VE3ABC", "DM32", "VA3BPF", 'B', "73 from OpenDMR");
    dstar_radio_start();
    int inits = fake_rx_inits;
    transmit(100);
    check_int("keyed after the bit sync, the frame sync and the header", fake_tx_puts_before_key,
              64 + DSTAR_SYNC_BITS + DSTAR_HEADER_BITS);
    check_int("D-STAR's deviation", (long)fake_mod_scale, (long)dstar_tx_dev);
    // GMSK at 4800 bit/s, modulation index 0.5: +-1.2 kHz, of P25's +-1.8 kHz at MODEM_MOD_SCALE_ONE (1024)
    check("+-1.2 kHz", labs((long)fake_mod_scale * 18 - 1024L * 12) <= 18);
    check("finished keyed", (fake_fifo_finishes == 1) && fake_fifo_finish_keyed);
    check_int("receiving again afterwards", fake_rx_inits, inits + 1);
    check_int("49 frames counted", (long)dstar_tx_stats[1], 49);
    decode_tx(64);
    check_header("simplex", "DM32", "VE3ABC", "DIRECT", "DIRECT");
    check_tx_voice("call", 49);
    check("the message in the slow data", strcmp(got.msg, "73 from OpenDMR") == 0);
}

// A repeater channel with the repeater set: RPT1 its callsign and module, RPT2 its gateway; the settings' strings
static void tx_repeater(void)
{
    char rpt[16];

    settings_set("", "", "VA3BPF", 'B', "");
    dstar_radio_repeater(rpt, sizeof(rpt));
    check("the repeater shown: VA3BPF B", strcmp(rpt, "VA3BPF B") == 0);
    check("YOUR empty: CQCQCQ", strcmp(dstar_radio_your(), "CQCQCQ") == 0);
    dstar_radio_set_channel(true);
    dstar_radio_start();
    transmit(10);
    decode_tx(64);
    check_header("via the repeater", "", "CQCQCQ", "VA3BPF B", "VA3BPF G");
    check_tx_voice("via the repeater", 4);
    check("route kept for the cable", strcmp(dstar_tx_route.rpt1, "VA3BPF B") == 0);
    settings.module = 0; // no module: no repeater
    dstar_radio_repeater(rpt, sizeof(rpt));
    check("no module: no repeater shown", strcmp(rpt, "-") == 0);
    fake_tx_n = 0;
    transmit(10);
    decode_tx(64);
    check_header("no module", "", "CQCQCQ", "DIRECT", "DIRECT");
    dstar_radio_set_channel(false);
}

// The settings block absent, of another length, or of another version: none (CQCQCQ, DIRECT, no MY2, no message);
// the same transmission with the block right carries them all (the message within its 24 frames)
static void tx_settings_bad(void)
{
    static const int kinds[3] = {0, 47, 1};

    dstar_radio_start();
    dstar_radio_set_channel(true);
    settings_set("VE3ABC", "DM32", "VA3BPF", 'B', "msg");
    transmit(50);
    decode_tx(64);
    check_header("the block right", "DM32", "VE3ABC", "VA3BPF B", "VA3BPF G");
    check("the block right: its message", strcmp(got.msg, "msg") == 0);
    for (int k = 0; k < 3; k++) {
        settings_set("VE3ABC", "DM32", "VA3BPF", 'B', "msg");
        if (kinds[k] == 1) {
            settings.version = DSTAR_SETTINGS_VERSION + 1;
        } else {
            settings_length = kinds[k];
        }
        fake_tx_n = 0;
        transmit(50);
        decode_tx(64);
        check_header(k == 0 ? "absent" : (k == 1 ? "47 bytes" : "version 2"), "", "CQCQCQ", "DIRECT", "DIRECT");
        check_int("as long as the control: 24 frames", got.frames, 24);
        check("no message", got.msg[0] == '\0');
    }
    dstar_radio_set_channel(false);
}

// The route fixed over the cable: sent as set, the settings not read
static void tx_route_fixed(void)
{
    settings_set("VE3ABC", "DM32", "", 0, "");
    dstar_radio_start();
    memset(&dstar_tx_route, 0, sizeof(dstar_tx_route));
    strcpy(dstar_tx_route.your, "       E");
    strcpy(dstar_tx_route.rpt1, "VA3BPF B");
    strcpy(dstar_tx_route.rpt2, "VA3BPF G");
    strcpy(dstar_tx_route.my2, "TEST");
    dstar_tx_route_fixed = 1;
    transmit(10);
    dstar_tx_route_fixed = 0;
    decode_tx(64);
    check_header("fixed", "TEST", "       E", "VA3BPF B", "VA3BPF G");
}

// Released after 7 mic halves: 3 encodings (the 7th half dropped), 2 frames; the lead at most 640 bits, even
static void tx_partial_lead(void)
{
    dstar_radio_start();
    transmit(7);
    decode_tx(64);
    check_tx_voice("released after 7 halves", 2);
    fake_tx_n = 0;
    dstar_tx_lead = 1001;
    transmit(4);
    check_int("lead 1001 asked: 640", fake_tx_puts_before_key, 640 + DSTAR_SYNC_BITS + DSTAR_HEADER_BITS);
    fake_tx_n = 0;
    dstar_tx_lead = 65;
    transmit(4);
    dstar_tx_lead = 64;
    check_int("lead 65 asked: 64 (even)", fake_tx_puts_before_key, 64 + DSTAR_SYNC_BITS + DSTAR_HEADER_BITS);
}

// Not keyed: nothing after the header, the mic not read, the underruns kept; keyed: taken; 50 mW
static void tx_key_fails(void)
{
    dstar_radio_start();
    dstar_tx_stats[3] = 99;
    fake_fifo_underruns = 5;
    fake_key_fails = true;
    transmit(100);
    check_int("nothing put after the failed key", fake_tx_n, fake_tx_puts_before_key);
    check_int("the mic not read", fake_mic_halves, 0);
    check("finished unkeyed", (fake_fifo_finishes == 1) && !fake_fifo_finish_keyed);
    check_int("the underruns kept", (long)dstar_tx_stats[3], 99);
    fake_key_fails = false;
    dstar_tx_low_power = 1;
    transmit(10);
    dstar_tx_low_power = 0;
    check("50 mW asked", fake_low_power);
    check_int("keyed: the underruns taken", (long)dstar_tx_stats[3], 5);
}

// The PTT through dstar_radio_transmit()
static void tx_ptt(void)
{
    dstar_radio_start();
    check("not transmitting", !dstar_radio_transmitting());
    dstar_radio_transmit(true);
    check("held: transmitting", dstar_radio_transmitting());
    dstar_radio_transmit(false);
    check("released: not", !dstar_radio_transmitting());
}

// Smoke: the glue's transmission as GMSK into the glue's receiver
static void loopback(void)
{
    dstar_call_t c;
    static uint8_t bits[TX_MAX];

    settings_set("", "DM32", "", 0, "loop");
    dstar_radio_start();
    transmit(100);
    int n = fake_tx_n;
    for (int i = 0; i < n; i++) {
        bits[i] = fake_tx[i] == 1;
    }
    dstar_radio_stop();
    dstar_radio_start();
    channel_reset();
    channel_quiet(1600);
    channel_bits_gmsk(bits, n - DSTAR_END_BITS); // all but the end pattern
    glue_feed_audio();
    check("received: our call", call_now(&c) && (strcmp(c.my1, "VE3OWN") == 0) && (strcmp(c.my2, "DM32") == 0));
    check("the message", strcmp(c.msg, "loop") == 0);
    glue_gone(40);
    check("its 49 frames decoded (and noise read on)", fake_decoded_n >= 49);
    bool same = true;
    for (int i = 0; i < 49; i++) {
        uint8_t want[9];
        fake_ambe_for(2 * i, want);
        same &= memcmp(fake_decoded[i], want, 9) == 0;
    }
    check("as encoded", same);
}

// #485 read_parts: the recording into samples() a few at a time as afrx.c reads it (8 - 32 samples, poll() after each)
static void feed_parts(void)
{
    static const int sizes[] = {8, 8, 16, 24, 8, 32, 16};

    channel_render();
    for (int i = 0, k = 0; i < audio_n; k++) {
        int n = (audio_n - i < sizes[k % 7]) ? (audio_n - i) : sizes[k % 7];

        glue_feed(audio + i, n);
        i += n;
    }
    audio_n = 0;
}
// The call of ds_rx_call fed in parts: the same header and message, ended, every voice frame decoded in order
static void rx_parts(void)
{
    dstar_call_t c;

    dstar_radio_start();
    channel_quiet(1600);
    air_header("VE3DST", "ID51", "CQCQCQ", true, true);
    air_voice(0, 30, "hello from VE3DST");
    feed_parts();
    check("in parts: in the call, its header and message",
          call_now(&c) && c.header && (strcmp(c.my1, "VE3DST") == 0) && (strcmp(c.msg, "hello from VE3DST") == 0));
    air_end();
    feed_parts();
    glue_gone(40);
    check("in parts: the end pattern ended it", !call_now(&c));
    check_voice("in parts", 0, 30, 0);
}

const scenario_t dstar_scenarios[] = {
    {"ds_rx_call", rx_call},
    {"ds_rx_parts", rx_parts},
    {"ds_rx_late", rx_late},
    {"ds_rx_bad_header", rx_bad_header},
    {"ds_rx_timeout", rx_timeout},
    {"ds_rx_playback_full", rx_playback_full},
    {"ds_rx_noise", rx_noise},
    {"ds_rx_stop_start", rx_stop_start},
    {"ds_rx_heard", rx_heard},
    {"ds_tx_call", tx_call},
    {"ds_tx_repeater", tx_repeater},
    {"ds_tx_settings_bad", tx_settings_bad},
    {"ds_tx_route_fixed", tx_route_fixed},
    {"ds_tx_partial_lead", tx_partial_lead},
    {"ds_tx_key_fails", tx_key_fails},
    {"ds_tx_ptt", tx_ptt},
    {"ds_loopback", loopback},
    {NULL, NULL},
};
