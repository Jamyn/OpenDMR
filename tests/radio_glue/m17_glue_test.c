// src/services/m17_radio.c, the M17 receiver's glue (its header comment and m17_radio.h). Receive: calls made with
// the core's own transmitter (m17_tx_preamble / _lsf / _stream / _eot), shaped as the specification's (glue.h),
// into the firmware's demodulator (m17_demod.c); checked: the call shown (caller, destination, muted when not voice),
// every Codec 2 frame to the decoder in order and bit for bit, the end on the last frame or 400 ms without one, the
// caller learnt from the LICH when the LSF was missed, a text message to us or to ALL into the messages. Transmit: the
// FIFO's dibits read back with the core's receiver (m17_rx_symbol()), not the glue's.
#include "glue.h"

#include "crc.h"
#include "m17_core.h"
#include "m17_radio.h"

// m17_radio.c's settings over the cable (no header has them)
extern volatile uint32_t m17_tx_dev, m17_tx_low_power, m17_tx_stats[4];

/* ---- a call on the air, made with the core's transmitter ---- */

static uint8_t sent[256][8]; // the Codec 2 frames sent, in order
static int sent_n;
static uint8_t lsf[M17_LSF_BYTES];

static void air(const uint8_t d[M17_FRAME_DIBITS])
{
    channel_symbols_m17(d, M17_FRAME_DIBITS);
}

static void air_lsf(const char *dst, const char *src, bool voice, bool send)
{
    uint8_t d[M17_FRAME_DIBITS];

    m17_lsf_make(lsf, dst, src, 0);
    if (!voice) { // TYPE: stream, data (not 3200 voice)
        lsf[13] = (uint8_t)((lsf[13] & ~0x06) | 0x02);
        uint16_t crc = crc16(&CRC16_M17, lsf, M17_LSF_BYTES - 2);
        lsf[28] = (uint8_t)(crc >> 8);
        lsf[29] = (uint8_t)crc;
    }
    m17_tx_preamble(d);
    if (send) {
        air(d);
        m17_tx_lsf(lsf, d);
        air(d);
    }
}

static void air_streams(int first_fn, int count, bool last)
{
    uint8_t d[M17_FRAME_DIBITS], data[M17_STREAM_BYTES];

    for (int f = 0; f < count; f++) {
        for (int h = 0; h < 2; h++) {
            for (int b = 0; b < 8; b++) {
                data[(8 * h) + b] = (uint8_t)((29 * (sent_n + 1)) + (17 * b) + 5);
            }
            memcpy(sent[sent_n++], &data[8 * h], 8);
        }
        m17_tx_stream(lsf, (uint16_t)(first_fn + f), last && (f == count - 1), data, d);
        air(d);
    }
}

static void air_eot(void)
{
    uint8_t d[M17_FRAME_DIBITS];

    m17_tx_eot(d);
    air(d);
}

// the Codec 2 frames decoded, the signal stopped without its last frame: those sent from first, count of them, in
// order; then up to 3 frames more (6 Codec 2 frames) the demodulator read where they should be (m17_demod.c
// MAX_MISSES), noise
static void check_c2_coast(const char *what, int first, int count)
{
    char line[96];

    check_playback(what, fake_c2_decoded_n);
    snprintf(line, sizeof(line), "%s: Codec 2 frames decoded (and up to 6 of noise after)", what);
    check(line, (fake_c2_decoded_n >= count) && (fake_c2_decoded_n <= count + 6));
    for (int i = 0; (i < count) && (i < fake_c2_decoded_n); i++) {
        if (memcmp(fake_c2_decoded[i], sent[first + i], 8) != 0) {
            snprintf(line, sizeof(line), "%s: Codec 2 frame %d as sent", what, i);
            check(line, false);
            return;
        }
    }
}

static bool call_now(m17_call_t *c)
{
    return m17_radio_call(c);
}

// the Codec 2 frames decoded: those sent from first, count of them, in order
static void check_c2(const char *what, int first, int count)
{
    char line[96];

    snprintf(line, sizeof(line), "%s: Codec 2 frames decoded", what);
    check_int(line, fake_c2_decoded_n, count);
    check_playback(what, fake_c2_decoded_n);
    for (int i = 0; (i < count) && (i < fake_c2_decoded_n); i++) {
        if (memcmp(fake_c2_decoded[i], sent[first + i], 8) != 0) {
            snprintf(line, sizeof(line), "%s: Codec 2 frame %d as sent", what, i);
            check(line, false);
            return;
        }
    }
}

/* ---- receive ---- */

// A call to ALL: shown with its caller from the LSF (before the LICH could tell it) while on, its frames decoded in
// order, the last frame (EOS) ends it at once, without the EoT
static void rx_call(void)
{
    m17_call_t c;

    m17_radio_start();
    channel_quiet(1600);
    air_lsf(NULL, "VE3ABC", true, true);
    air_streams(0, 2, false);
    glue_feed_audio();
    check("the caller from the LSF", call_now(&c) && (strcmp(c.src, "VE3ABC") == 0) &&
                                         (m17_radio_stats.lsfs == 1));
    air_streams(2, 8, false);
    glue_feed_audio();
    check("in the call", call_now(&c));
    check("the caller and ALL", (strcmp(c.src, "VE3ABC") == 0) && (strcmp(c.dst, "ALL") == 0));
    check("voice: not muted", !c.muted);
    check_int("the speaker made ready once", fake_play_prepares, 1);
    check("heard within 200 ms", m17_radio_heard_within(200));
    air_streams(10, 2, true);
    glue_feed_audio();
    glue_gone(50); // well under the 400 ms timeout; no EoT
    check("the last frame ended it", !call_now(&c));
    check_int("no EoT seen", (long)m17_radio_stats.eots, 0);
    check("the playback told the call ended", fake_play_ends >= 1);
    check_c2("call", 0, 24);
    check_int("one call counted", (long)m17_radio_stats.calls, 1);
    check("the signal shown changed (begin, end)", fake_signal_posts >= 2);
    glue_gone(1500);
    check("not heard within 1 s, 1.5 s on", !m17_radio_heard_within(1000));
}

// No frame marked the last, then the EoT: it ends the call at once
static void rx_eot(void)
{
    m17_call_t c;

    m17_radio_start();
    channel_quiet(1600);
    air_lsf(NULL, "VE3ABC", true, true);
    air_streams(0, 4, false);
    air_eot();
    glue_feed_audio();
    glue_gone(50);
    check("the EoT ended it", !call_now(&c) && (m17_radio_stats.eots >= 1));
    check_c2("ended by the EoT", 0, 8);
}

// No last frame, no EoT: the demodulator reads up to 3 more frames where they should be (m17_demod.c MAX_MISSES), then
// the call ends 400 ms after the last. What those 3 frames of noise give the decoder is not checked here (white noise
// passes VOICE_METRIC, the radio's measured ~130 would not: an open question)
static void rx_timeout(void)
{
    m17_call_t c;

    m17_radio_start();
    channel_quiet(1600);
    air_lsf("VE3XYZ", "VE3ABC", true, true);
    air_streams(0, 6, false);
    glue_feed_audio();
    check("to VE3XYZ", call_now(&c) && (strcmp(c.dst, "VE3XYZ") == 0));
    glue_gone(400);
    check("400 ms on: still in the call", call_now(&c));
    glue_gone(300);
    check("700 ms on (3 frames, 120 ms, and 400 ms): ended", !call_now(&c));
    check_c2_coast("timed out", 0, 12);
}

// Joined late (the LSF missed): the call begins on the stream frames, its caller not known; once the LICH's six
// chunks are in, the caller shown
static void rx_late_lich(void)
{
    m17_call_t c;

    m17_radio_start();
    channel_quiet(1600);
    air_lsf(NULL, "VE3LAT", true, false);
    air_streams(0, 2, false);
    glue_feed_audio();
    check("joined late: in the call, the caller not known yet", call_now(&c) && (c.src[0] == '\0'));
    air_streams(2, 10, false);
    glue_feed_audio();
    glue_gone(100);
    check("the caller from the LICH", call_now(&c) && (strcmp(c.src, "VE3LAT") == 0) && (strcmp(c.dst, "ALL") == 0));
    check_c2_coast("joined late", 0, 24);
}

// A stream not of voice (data): the call shown, muted; its frames played as silence (the decoder not given them)
static void rx_muted(void)
{
    m17_call_t c;

    m17_radio_start();
    channel_quiet(1600);
    air_lsf(NULL, "VE3DAT", false, true);
    air_streams(0, 4, false);
    glue_feed_audio();
    glue_gone(100);
    check("in the call, muted", call_now(&c) && c.muted);
    check_int("nothing decoded", fake_c2_decoded_n, 0);
    check("silence played in its place (8 frames)", (fake_play_puts >= 8) && (fake_play_silent == fake_play_puts));
}

// An encrypted voice stream joined late, on the LICH chunk holding the LSF's TYPE (2): muted from that frame on, not
// only once the six chunks are in; nothing decoded
static void rx_late_encrypted(void)
{
    m17_call_t c;

    m17_radio_start();
    channel_quiet(1600);
    air_lsf(NULL, "VE3ENC", true, false);
    lsf[13] |= 0x10; // TYPE: encryption type 2 (AES)
    uint16_t crc = crc16(&CRC16_M17, lsf, M17_LSF_BYTES - 2);
    lsf[28] = (uint8_t)(crc >> 8);
    lsf[29] = (uint8_t)crc;
    air_streams(2, 10, false);
    glue_feed_audio();
    glue_gone(100);
    check("joined late, encrypted: in the call, muted", call_now(&c) && c.muted);
    check_int("joined late, encrypted: nothing decoded", fake_c2_decoded_n, 0);
}

// A voice stream joined late, its first LICH chunk 2 misread as encrypted (its LSF's CRC then fails, the LICH not
// tried again): muted from that frame only until the next chunk 2 (frame 8), its voice played from there on
static void rx_late_lich_misread(void)
{
    m17_call_t c;

    m17_radio_start();
    channel_quiet(1600);
    air_lsf(NULL, "VE3CLR", true, false);
    air_streams(0, 2, false);
    uint8_t type = lsf[13];
    lsf[13] |= 0x10; // chunk 2 (LSF bytes 10 .. 14) read with encryption type 2 (AES)
    air_streams(2, 1, false);
    lsf[13] = type;
    air_streams(3, 11, false);
    glue_feed_audio();
    glue_gone(100);
    check("joined late, a misread chunk 2: not muted after the next one", call_now(&c) && !c.muted);
    check("frames 0, 1 and 8 .. 13 decoded (16 Codec 2 frames)", fake_c2_decoded_n >= 16);
}

// The playback full: the newest frames dropped, counted, not decoded
static void rx_playback_full(void)
{
    m17_radio_start();
    fake_play_full = true;
    channel_quiet(1600);
    air_lsf(NULL, "VE3ABC", true, true);
    air_streams(0, 4, true);
    glue_feed_audio();
    glue_gone(100);
    check_int("nothing decoded", fake_c2_decoded_n, 0);
    check_int("the drops counted", (long)m17_radio_stats.pcm_drops, 8);
}

// Noise at the radio's level, 10 s: no call, nothing decoded
static void rx_noise(void)
{
    m17_call_t c;

    m17_radio_start();
    for (int s = 0; s < 10; s++) {
        channel_noise(8000, 4650);
        glue_feed_audio();
        check("noise: no call", !call_now(&c));
    }
    check_int("noise: nothing decoded", fake_c2_decoded_n, 0);
    check_int("noise: the speaker never readied", fake_play_prepares, 0);
}

// a packet on the air: the preamble, the LSF of packet type, its frames, the EoT
static void air_packet(const char *dst, const char *src, const uint8_t *p, int n)
{
    uint8_t d[M17_FRAME_DIBITS];

    m17_lsf_make_packet(lsf, dst, src, 0);
    m17_tx_preamble(d);
    air(d);
    m17_tx_lsf(lsf, d);
    air(d);
    for (int f = 0; m17_tx_packet_frame(p, n, f, d); f++) {
        air(d);
    }
    air_eot();
}

// Text messages: to ALL and to us (the radio's name, any case) into the messages; to another station, or not a text,
// not; none starts a call
static void rx_sms(void)
{
    m17_call_t c;
    uint8_t p[M17_PACKET_MAX];
    int n;

    m17_radio_start();
    channel_quiet(1600);
    n = m17_packet_sms("hello all", p, (int)sizeof(p));
    air_packet(NULL, "VE3ABC", p, n);
    channel_quiet(800);
    glue_feed_audio();
    check_int("to ALL: one message", fake_sms_n, 1);
    check("from VE3ABC to ALL, its text", (strcmp(fake_sms_src, "VE3ABC") == 0) &&
                                              (strcmp(fake_sms_dst, "ALL") == 0) &&
                                              (strcmp(fake_sms_text, "hello all") == 0));
    check("no call", !call_now(&c));
    n = m17_packet_sms("for you", p, (int)sizeof(p));
    air_packet("VE3OWN", "VE3ABC", p, n); // M17's addresses are upper case; the radio's name typed in lower
    fake_radio_name = "ve3own";
    channel_quiet(800);
    glue_feed_audio();
    fake_radio_name = "VE3OWN";
    check("to us (our name in lower case): taken", (fake_sms_n == 2) && (strcmp(fake_sms_text, "for you") == 0));
    n = m17_packet_sms("not yours", p, (int)sizeof(p));
    air_packet("VE3XYZ", "VE3ABC", p, n);
    channel_quiet(800);
    glue_feed_audio();
    check_int("to another station: not taken", fake_sms_n, 2);
    p[0] = 0x07; // not a text (its CRC made again)
    uint16_t crc = crc16(&CRC16_M17, p, (unsigned)(n - 2));
    p[n - 2] = (uint8_t)(crc >> 8);
    p[n - 1] = (uint8_t)crc;
    air_packet(NULL, "VE3ABC", p, n);
    channel_quiet(800);
    glue_feed_audio();
    check_int("not a text: not taken", fake_sms_n, 2);
    check("the packets counted (all four whole)", m17_radio_stats.packets == 4);
}

// Stopped in a call: no call, shown so; the modem another's: not started; started again: a call taken
static void rx_stop_start(void)
{
    m17_call_t c;
    int posts;

    m17_radio_start();
    channel_quiet(1600);
    air_lsf(NULL, "VE3ABC", true, true);
    air_streams(0, 4, false);
    glue_feed_audio();
    check("in the call", call_now(&c));
    posts = fake_signal_posts;
    m17_radio_stop();
    check("stopped: no call", !call_now(&c));
    check("stopped: shown", fake_signal_posts > posts);
    m17_radio_stop();
    fake_modem_busy = true;
    m17_radio_start();
    check("the modem another's: not started", fake_ops == NULL);
    fake_modem_busy = false;
    m17_radio_start();
    sent_n = 0;
    fake_c2_decoded_n = fake_decoded_in_place = fake_play_puts = fake_play_silent = 0;
    channel_quiet(1600);
    air_lsf(NULL, "VE3TWO", true, true);
    air_streams(0, 4, true);
    glue_feed_audio();
    glue_gone(100);
    check_c2("after the restart", 0, 8);
}

// The scan's next step retunes in a call (m17_radio_start() again, the receiver kept running): the demodulator reads up
// to 3 frames more on the noise where the call's should be (MAX_MISSES). Not heard, or the next channel pauses on it
static void rx_retune(void)
{
    m17_call_t c;

    m17_radio_start();
    channel_quiet(1600);
    air_lsf(NULL, "VE3ABC", true, true);
    air_streams(0, 10, false);
    glue_feed_audio();
    check("in the call, heard", call_now(&c) && m17_radio_heard_within(200));
    m17_radio_start();
    check("retuned: not heard", !m17_radio_heard_within(10000));
    glue_gone(20); // the call's last frame, recorded before the retune, out
    uint32_t streams = m17_radio_stats.streams;
    glue_gone(300);
    check("the call read on after the signal went", m17_radio_stats.streams >= streams + 2);
    check("the transmitter gone, its call read on: not heard in the last 250 ms", !m17_radio_heard_within(250));
}

/* ---- transmit: the FIFO's dibits read back with the core's receiver ---- */

static struct {
    int lsfs, eots, streams, packets, eos_at;
    bool fn_in_order;
    uint8_t lsf[M17_LSF_BYTES];
    uint8_t data[256][M17_STREAM_BYTES];
    uint8_t packet[M17_PACKET_MAX];
    int packet_len;
} got;

static void decode_tx(void)
{
    static m17_rx r;
    static const int8_t soft[4] = {M17_SOFT_ONE, 3 * M17_SOFT_ONE, -M17_SOFT_ONE, -3 * M17_SOFT_ONE};

    memset(&got, 0, sizeof(got));
    got.fn_in_order = true;
    got.eos_at = -1;
    m17_rx_init(&r);
    for (int i = 0; i < fake_tx_n; i++) {
        switch (m17_rx_symbol(&r, soft[fake_tx[i]])) {
        case M17_RX_LSF:
            got.lsfs++;
            memcpy(got.lsf, r.lsf, M17_LSF_BYTES);
            break;
        case M17_RX_STREAM:
            got.fn_in_order &= r.fn == got.streams;
            if (got.streams < 256) {
                memcpy(got.data[got.streams], r.stream, M17_STREAM_BYTES);
            }
            if (r.eos && (got.eos_at < 0)) {
                got.eos_at = got.streams;
            }
            got.streams++;
            break;
        case M17_RX_EOT: // once for each of its sync bursts
            got.eots++;
            break;
        case M17_RX_PACKET:
            got.packets++;
            got.packet_len = r.packet_len;
            memcpy(got.packet, r.packet, r.packet_len);
            break;
        default:
            break;
        }
    }
}

// the stream frames sent: the encoder's frames 0, 1, 2 ... two a frame
static void check_tx_data(const char *what, int streams)
{
    char line[96];

    snprintf(line, sizeof(line), "%s: stream frames on the air", what);
    check_int(line, got.streams, streams);
    for (int f = 0; f < got.streams; f++) {
        uint8_t want[8];
        for (int h = 0; h < 2; h++) {
            fake_c2_frame((2 * f) + h, want);
            if (memcmp(&got.data[f][8 * h], want, 8) != 0) {
                snprintf(line, sizeof(line), "%s: stream frame %d as encoded", what, f);
                check(line, false);
                return;
            }
        }
    }
    snprintf(line, sizeof(line), "%s: the frame numbers 0, 1, 2 ...", what);
    check(line, got.fn_in_order);
    snprintf(line, sizeof(line), "%s: the last frame (only) marked the last", what);
    check_int(line, got.eos_at, streams - 1);
}

// A call of 1 s (100 mic halves: 50 encodings, 25 stream frames; released on a frame's boundary, so a 26th of silence
// carries the end): the preamble and the LSF (from the radio's name to ALL, voice, the CAN) put before keying, at M17's
// deviation; the frames as encoded, numbered, the last marked; the EoT; receiving again afterwards
static void tx_call(void)
{
    char src[10], dst[10];

    m17_radio_start();
    m17_radio_set_can(0x1B); // 4 bits: 0x0B
    int inits = fake_rx_inits;
    fake_mic_mode = 1;
    glue_transmit(100);
    check_int("the preamble and the LSF put before keying", fake_tx_puts_before_key, 2 * M17_FRAME_DIBITS);
    check_int("M17's deviation", (long)fake_mod_scale, (long)m17_tx_dev);
    // +-2.4 kHz (M17 specification, the outer symbols) of P25's +-1.8 kHz at MODEM_MOD_SCALE_ONE (1024)
    check("+-2.4 kHz", labs((long)fake_mod_scale * 18 - 1024L * 24) <= 18);
    check("full power", !fake_low_power);
    check("finished keyed", (fake_fifo_finishes == 1) && fake_fifo_finish_keyed);
    check_int("receiving again afterwards", fake_rx_inits, inits + 1);
    check_int("52 encodings (the last two of silence)", fake_c2_encodes, 52);
    check("the last frame silence", (fake_c2_enc_max[50][0] | fake_c2_enc_max[50][1] | fake_c2_enc_max[51][0] |
                                     fake_c2_enc_max[51][1]) == 0);
    check_int("a call counted", (long)m17_tx_stats[0], 1);
    check_int("26 frames counted", (long)m17_tx_stats[1], 26);
    decode_tx();
    check_int("one LSF", got.lsfs, 1);
    m17_address(got.lsf + 6, src);
    m17_address(got.lsf, dst);
    check("from the radio's name to ALL", (strcmp(src, "VE3OWN") == 0) && (strcmp(dst, "ALL") == 0));
    check("a voice stream", m17_lsf_voice(got.lsf));
    check_int("the CAN (4 bits)", ((got.lsf[12] & 0x07) << 1) | (got.lsf[13] >> 7), 0x0B);
    check_tx_data("call", 26);
    check("then the EoT", got.eots >= 1);
    check("the mic through the DC block: the square wave kept", fake_c2_enc_max[10][0] > 3000);
}

// Released after 5 mic halves: encodings of halves 0-1 and 2-3, then 4 and silence, then silence: 2 frames, the
// second the last
static void tx_partial(void)
{
    m17_radio_start();
    fake_mic_mode = 1;
    glue_transmit(5);
    check_int("4 encodings", fake_c2_encodes, 4);
    check("the 5th half kept, silence after it", (fake_c2_enc_max[2][0] > 1000) && (fake_c2_enc_max[2][1] == 0));
    check("then all silence", (fake_c2_enc_max[3][0] == 0) && (fake_c2_enc_max[3][1] == 0));
    decode_tx();
    check_tx_data("released mid-frame", 2);
    check("then the EoT", got.eots >= 1);
}

// The mic's DC (2400): blocked, and from its first sample (no step from 0 to the DC: a click)
static void tx_dc_block(void)
{
    m17_radio_start();
    fake_mic_mode = 2;
    glue_transmit(200);
    check("no click: the first encoding's input near 0", (fake_c2_enc_max[0][0] < 50) && (fake_c2_enc_max[0][1] < 50));
    check("the DC blocked all along", (fake_c2_enc_max[50][0] < 50) && (fake_c2_enc_max[99][1] < 50));
}

// The transmitter not keyed: nothing after the LSF, the mic not read, finished unkeyed, the underruns kept
static void tx_key_fails(void)
{
    m17_radio_start();
    m17_tx_stats[3] = 99;
    fake_fifo_underruns = 5;
    fake_key_fails = true;
    glue_transmit(100);
    check_int("nothing put after the failed key", fake_tx_n, fake_tx_puts_before_key);
    check_int("the mic not read", fake_mic_halves, 0);
    check("finished unkeyed", (fake_fifo_finishes == 1) && !fake_fifo_finish_keyed);
    check_int("the underruns of the last call kept", (long)m17_tx_stats[3], 99);
}

// Keyed: the underruns of the call taken; 50 mW when asked
static void tx_underruns_low(void)
{
    m17_radio_start();
    fake_fifo_underruns = 5;
    m17_tx_low_power = 1;
    glue_transmit(8);
    m17_tx_low_power = 0;
    check("50 mW asked", fake_low_power);
    check_int("the underruns taken", (long)m17_tx_stats[3], 5);
}

// A text message: refused when not receiving, too long, or while one is pending; sent through the task's data(): the
// LSF of packet type from the radio's name to the station, the text in the packet, the EoT, keyed once all are in
static void tx_sms(void)
{
    char src[10], dst[10];
    char long_text[600];

    check("not receiving: refused", !m17_radio_send_sms("VE3XYZ", "hi"));
    m17_radio_start();
    memset(long_text, 'x', sizeof(long_text) - 1);
    long_text[sizeof(long_text) - 1] = 0;
    check("too long: refused", !m17_radio_send_sms("VE3XYZ", long_text));
    check("taken", m17_radio_send_sms("VE3XYZ", "73 de VE3OWN"));
    check("busy until sent", m17_radio_sms_busy());
    check("a second while one is pending: refused", !m17_radio_send_sms("VE3XYZ", "again"));
    check("sent by the task", glue_data());
    check("no longer busy", !m17_radio_sms_busy());
    check("not failed", !m17_radio_sms_failed());
    check_int("keyed once all was in", fake_tx_puts_before_key, fake_tx_n);
    decode_tx();
    m17_address(got.lsf + 6, src);
    m17_address(got.lsf, dst);
    check("an LSF of packet type, from us to VE3XYZ", (got.lsfs == 1) && m17_lsf_packet(got.lsf) &&
                                                          (strcmp(src, "VE3OWN") == 0) && (strcmp(dst, "VE3XYZ") == 0));
    check("the packet: a text, ours", (got.packets == 1) && (got.packet[0] == M17_PACKET_SMS) &&
                                          (strcmp((const char *)&got.packet[1], "73 de VE3OWN") == 0));
    check("then the EoT", got.eots >= 1);
    fake_key_fails = true;
    check("taken again", m17_radio_send_sms(NULL, "to all"));
    glue_data();
    check("not keyed: failed", m17_radio_sms_failed() && !m17_radio_sms_busy());
}

// A text message still pending when the receiver stops (the channel changed before the task sent it): failed, not
// left busy, so the next one is taken
static void tx_sms_stop(void)
{
    m17_radio_start();
    check("taken", m17_radio_send_sms("VE3XYZ", "73"));
    m17_radio_stop();
    check("stopped before it was sent: not busy", !m17_radio_sms_busy());
    check("stopped before it was sent: failed", m17_radio_sms_failed());
    m17_radio_start();
    check("started again: a new one taken", m17_radio_send_sms("VE3XYZ", "73"));
}

// The PTT through m17_radio_transmit()
static void tx_ptt(void)
{
    m17_radio_start();
    check("not transmitting", !m17_radio_transmitting());
    m17_radio_transmit(true);
    check("held: transmitting", m17_radio_transmitting());
    m17_radio_transmit(false);
    check("released: not", !m17_radio_transmitting());
}

// Smoke: the glue's transmission through the channel into the glue's receiver
static void loopback(void)
{
    m17_call_t c;
    static uint8_t syms[TX_MAX];

    m17_radio_start();
    fake_mic_mode = 1;
    glue_transmit(40);
    int n = fake_tx_n;
    memcpy(syms, fake_tx, (size_t)n);
    m17_radio_stop();
    m17_radio_start();
    channel_reset();
    channel_quiet(1600);
    channel_symbols_m17(syms, n - (2 * M17_FRAME_DIBITS)); // all but the last frame and the EoT
    glue_feed_audio();
    glue_gone(100);
    check("received: our call", call_now(&c) && (strcmp(c.src, "VE3OWN") == 0));
    check("its frames: 10 stream frames, 20 Codec 2 frames (and up to 6 of noise after)",
          (fake_c2_decoded_n >= 20) && (fake_c2_decoded_n <= 26));
    bool same = true;
    for (int i = 0; i < 20; i++) {
        uint8_t want[8];
        fake_c2_frame(i, want);
        same &= memcmp(fake_c2_decoded[i], want, 8) == 0;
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
// The call of m17_rx_call fed in parts: the same call shown and ended, every Codec 2 frame decoded in order
static void rx_parts(void)
{
    m17_call_t c;

    m17_radio_start();
    channel_quiet(1600);
    air_lsf(NULL, "VE3ABC", true, true);
    air_streams(0, 10, false);
    feed_parts();
    check("in parts: in the call, the caller from the LSF", call_now(&c) && (strcmp(c.src, "VE3ABC") == 0));
    air_streams(10, 2, true);
    feed_parts();
    glue_gone(50);
    check("in parts: the last frame ended it", !call_now(&c));
    check_c2("in parts", 0, 24);
}

const scenario_t m17_scenarios[] = {
    {"m17_rx_call", rx_call},
    {"m17_rx_parts", rx_parts},
    {"m17_rx_eot", rx_eot},
    {"m17_rx_timeout", rx_timeout},
    {"m17_rx_late_lich", rx_late_lich},
    {"m17_rx_muted", rx_muted},
    {"m17_rx_late_encrypted", rx_late_encrypted},
    {"m17_rx_late_lich_misread", rx_late_lich_misread},
    {"m17_rx_playback_full", rx_playback_full},
    {"m17_rx_noise", rx_noise},
    {"m17_rx_sms", rx_sms},
    {"m17_rx_stop_start", rx_stop_start},
    {"m17_rx_retune", rx_retune},
    {"m17_tx_call", tx_call},
    {"m17_tx_partial", tx_partial},
    {"m17_tx_dc_block", tx_dc_block},
    {"m17_tx_key_fails", tx_key_fails},
    {"m17_tx_underruns_low", tx_underruns_low},
    {"m17_tx_sms", tx_sms},
    {"m17_tx_sms_stop", tx_sms_stop},
    {"m17_tx_ptt", tx_ptt},
    {"m17_loopback", loopback},
    {NULL, NULL},
};
