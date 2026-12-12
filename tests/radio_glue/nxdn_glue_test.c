// src/services/nxdn_radio.c, the NXDN48 receiver's glue (its header comment and nxdn_radio.h). Receive: calls made
// with the core's own transmitter (nxdn_tx_begin / _voice / _end) and the standard's levels at 2400 symbols/s (glue.h);
// checked: the call shown (who, to whom, the RAN, group or individual), last heard (once a call, LAST_HEARD_TS_NXDN, the
// PC flag for a call to us), every voice frame to the vocoder in order and bit for bit, the end on the TX_REL or 320 ms
// without voice, the calls not for us (another unit, another RAN) left alone. Transmit: the dibits put into the FIFO,
// each NXDN48 symbol twice (4800 a second), decoded here with the core's receiver, not the glue's.
#include "glue.h"

#include "last_heard.h"
#include "nxdn_core.h"
#include "nxdn_radio.h"

// nxdn_radio.c's settings over the cable (no header has them)
extern volatile uint32_t nxdn_tx_dev, nxdn_tx_lead, nxdn_tx_low_power, nxdn_tx_stats[4];

#define OWN 77 // our unit (nxdn_radio_set_target()'s src): an individual call to it is ours

/* ---- a call on the air, made with the core's transmitter ---- */

static uint8_t sent[256][9];
static int sent_n;

static void voice_of(int k, uint8_t a[9])
{
    for (int b = 0; b < 9; b++) {
        a[b] = (uint8_t)((37 * (k + 1)) + (11 * k) + (5 * b) + 3);
    }
}

static nxdn_tx air;

// the first frame (preamble, VCALL in FACCH1); first false: not sent (a receiver joining late)
static void air_begin(uint16_t src, uint16_t dst, uint8_t ran, uint8_t type, bool first)
{
    static uint8_t out[NXDN_PREAMBLE_SYMS + NXDN_FRAME_SYMS];
    int n = nxdn_tx_begin(&air, src, dst, ran, type, out);

    if (first) {
        channel_symbols(out, n, 2400);
    }
}

// the first frame as air_begin()'s, its VCALL with a cipher type (TS 1-A 6.4.1.1: octet 7's top 2 bits, key ID 1)
static void air_begin_cipher(uint16_t src, uint16_t dst, uint8_t ran, uint8_t cipher)
{
    static uint8_t out[NXDN_PREAMBLE_SYMS + NXDN_FRAME_SYMS];
    uint8_t mid[144];
    uint32_t part0 = 0;
    nxdn_tx_begin(&air, src, dst, ran, NXDN_CALL_GROUP, out);
    air.vcall[7] = (uint8_t)((cipher << 6) | 1);
    nxdn_tx_preamble(out);
    nxdn_tx_facch1(air.vcall, mid);
    memcpy(&mid[72], mid, 72);
    for (int i = 0; i < 18; i++) { // the single SACCH: the VCALL's first 18 bits
        part0 = (part0 << 1) | ((air.vcall[i >> 3] >> (7 - (i & 7))) & 1u);
    }
    nxdn_tx_frame(NXDN_LICH_FIRST, air.ran, part0, mid, &out[NXDN_PREAMBLE_SYMS]);
    channel_symbols(out, NXDN_PREAMBLE_SYMS + NXDN_FRAME_SYMS, 2400);
}

static void air_voice(int frames)
{
    static uint8_t out[NXDN_FRAME_SYMS];

    for (int s = 0; s < frames; s++) {
        uint8_t a[4][9];
        for (int j = 0; j < 4; j++) {
            voice_of(sent_n, a[j]);
            memcpy(sent[sent_n++], a[j], 9);
        }
        channel_symbols(out, nxdn_tx_voice(&air, (const uint8_t(*)[9])a, out), 2400);
    }
}

static void air_end(void)
{
    static uint8_t out[NXDN_FRAME_SYMS];

    channel_symbols(out, nxdn_tx_end(&air, out), 2400);
}

// a frame of msg in both FACCH1s, its single SACCH of the RAN (as a call's first frame); preamble: the preamble before
// it; bad_sacch: the SACCH's symbols inverted (its CRC fails, the FACCH1s still hold)
static void air_facch(const uint8_t msg[10], uint8_t ran, bool preamble, bool bad_sacch)
{
    static uint8_t out[NXDN_PREAMBLE_SYMS + NXDN_FRAME_SYMS];
    uint8_t mid[144];
    int n = 0;

    if (preamble) {
        nxdn_tx_preamble(out);
        n = NXDN_PREAMBLE_SYMS;
    }
    nxdn_tx_facch1(msg, mid);
    memcpy(&mid[72], mid, 72);
    nxdn_tx_frame(NXDN_LICH_FIRST, ran, 0, mid, &out[n]);
    if (bad_sacch) {
        for (int i = 10 + 8; i < 10 + 8 + 30; i++) { // after the FSW (10) and the LICH (8): the SACCH's 30 symbols
            out[n + i] ^= 2;
        }
    }
    channel_symbols(out, n + NXDN_FRAME_SYMS, 2400);
}

static void start(uint8_t ran)
{
    nxdn_radio_set_target(ran, OWN, 1, false);
    nxdn_radio_start(false);
}

static bool call_now(nxdn_call_t *c)
{
    return nxdn_radio_call(c);
}

// the voice decoded: the frames sent from first, count of them, in order; coast: the signal stopped without a TX_REL,
// so up to 2 more frames (8 voice frames) of what follows decoded too (nxdn_core.c COAST_FRAMES_MAX, nxdn_radio.c
// on_frame(): a frame whose LICH fails, in a call, still gives its voice)
static void check_voice_coast(const char *what, int first, int count, bool coast)
{
    char line[96];

    snprintf(line, sizeof(line), "%s: each frame decoded into the playback", what);
    check_int(line, fake_play_puts - fake_play_silent, fake_decoded_n);
    check_playback(what, fake_decoded_n);
    snprintf(line, sizeof(line), "%s: voice frames decoded", what);
    if (coast) {
        check(line, (fake_decoded_n >= count) && (fake_decoded_n <= count + 8));
    } else {
        check_int(line, fake_decoded_n, count);
    }
    for (int i = 0; (i < count) && (i < fake_decoded_n); i++) {
        if (memcmp(fake_decoded[i], sent[first + i], 9) != 0) {
            snprintf(line, sizeof(line), "%s: voice frame %d as sent", what, i);
            check(line, false);
            return;
        }
    }
}

static void check_voice(const char *what, int first, int count)
{
    check_voice_coast(what, first, count, false);
}

static void check_voice_end(const char *what, int first, int count) // no TX_REL: the signal just stopped
{
    check_voice_coast(what, first, count, true);
}

/* ---- receive ---- */

// An encrypted group call (its VCALL's cipher type DES): shown, its voice not decoded nor played
static void rx_encrypted(void)
{
    nxdn_call_t c;

    start(5);
    channel_quiet(1600);
    air_begin_cipher(1234, 100, 5, 2);
    air_voice(8);
    glue_feed_audio();
    check("encrypted: in the call, the caller and the group", call_now(&c) && (c.src == 1234) && (c.dst == 100));
    air_end();
    channel_quiet(800);
    glue_feed_audio();
    check_int("encrypted: no voice decoded", fake_decoded_n, 0);
}

// A group call: shown with its caller, group and RAN while on; last heard once, named from the DMR IDs; every voice
// frame decoded; the TX_REL ends it at once (well before the 320 ms timeout)
static void rx_group_call(void)
{
    nxdn_call_t c;
    last_heard_entry_t e;

    start(5);
    channel_quiet(1600);
    air_begin(1234, 100, 5, NXDN_CALL_GROUP, true);
    air_voice(8);
    glue_feed_audio();
    check("in the call", call_now(&c));
    check("the caller, the group, the RAN, a group call",
          (c.src == 1234) && (c.dst == 100) && (c.ran == 5) && (c.type == NXDN_CALL_GROUP));
    check("the speaker made ready once", fake_play_prepares == 1);
    check("heard within 200 ms", nxdn_radio_heard_within(200));
    check_int("last heard: one entry", last_heard_count(), 1);
    // NXDN has its own IDs: not looked up in the DMR IDs (#126), so the entry has the ID only (the fake knows 1234)
    check("last heard: the caller to the group, NXDN, by its ID",
          last_heard_get(0, &e) && (e.id == 1234) && (e.tg_or_pc == 100) && (e.timeslot == LAST_HEARD_TS_NXDN) &&
              (e.text[0] == '\0'));
    air_end();
    channel_quiet(800); // 100 ms: under the 320 ms timeout
    glue_feed_audio();
    check("the TX_REL ended it", !call_now(&c));
    check("the playback told the call ended", fake_play_ends >= 1);
    check_voice("group call", 0, 32);
    check_int("last heard: still one entry", last_heard_count(), 1);
    check("the signal shown changed (begin, end)", fake_signal_posts >= 2);
    glue_idle(2000);
    check("not heard within 1 s, 2 s on", !nxdn_radio_heard_within(1000));
}

// No TX_REL: the call stays while voice comes, ends 320 ms after the last
static void rx_timeout(void)
{
    nxdn_call_t c;

    start(5);
    channel_quiet(1600);
    air_begin(1234, 100, 5, NXDN_CALL_GROUP, true);
    air_voice(4);
    channel_quiet(800); // 100 ms: the last frame decoded once samples follow it
    glue_feed_audio();
    glue_idle(200);
    check("200 ms after the voice: still in the call", call_now(&c));
    glue_idle(200);
    check("400 ms after: ended", !call_now(&c));
    check_voice_end("timed out", 0, 16);
}

// An individual call to us: last heard as a private call (the PC flag) to our unit
static void rx_individual_ours(void)
{
    nxdn_call_t c;
    last_heard_entry_t e;

    start(5);
    channel_quiet(1600);
    air_begin(2345, OWN, 5, NXDN_CALL_INDIVIDUAL, true);
    air_voice(4);
    channel_quiet(800); // 100 ms: the last frame decoded once samples follow it
    glue_feed_audio();
    check("in the call, individual", call_now(&c) && (c.type == NXDN_CALL_INDIVIDUAL) && (c.dst == OWN));
    check("last heard: a private call to us",
          last_heard_get(0, &e) && (e.id == 2345) && (e.tg_or_pc == (((uint32_t)LAST_HEARD_PC_FLAG << 24) | OWN)));
    check_int("nxdn_call_tg_or_pc(): the same", (long)nxdn_call_tg_or_pc(&c),
              (long)(((uint32_t)LAST_HEARD_PC_FLAG << 24) | OWN));
    check_voice_end("individual to us", 0, 16);
}

// An individual call to another unit: left alone (no call, no voice, nothing in last heard); a group call after it
// is taken
static void rx_individual_other(void)
{
    nxdn_call_t c;

    start(5);
    channel_quiet(1600);
    air_begin(2345, 88, 5, NXDN_CALL_INDIVIDUAL, true);
    air_voice(8);
    glue_feed_audio();
    check("another unit's call, while on: received (its frames counted)", nxdn_radio_stats.frames >= 8);
    check("another unit's call, while on: not shown", !call_now(&c));
    air_end();
    glue_feed_audio();
    check("another unit's call: not shown", !call_now(&c));
    check_int("its voice not decoded", fake_decoded_n, 0);
    check_int("not in last heard", last_heard_count(), 0);
    glue_idle(500);
    sent_n = 0;
    air_begin(1234, 100, 5, NXDN_CALL_GROUP, true);
    air_voice(4);
    channel_quiet(800); // 100 ms: the last frame decoded once samples follow it
    glue_feed_audio();
    check("the group call after it: taken", call_now(&c) && (c.src == 1234));
    check_voice_end("the group call after", 0, 16);
}

// Another unit's call ended without its TX_REL, then a group call joined late (no VCALL frame to say it is for us):
// once nothing of the first is heard for 320 ms, the second is taken on its own frames
static void rx_ignored_then_late(void)
{
    nxdn_call_t c;

    start(5);
    channel_quiet(1600);
    air_begin(2345, 88, 5, NXDN_CALL_INDIVIDUAL, true);
    air_voice(4);
    glue_feed_audio();
    glue_idle(500);
    check("another unit's call: not shown", !call_now(&c));
    sent_n = 0;
    fake_decoded_n = fake_play_puts = fake_play_silent = fake_decoded_in_place = 0;
    air_begin(1234, 100, 5, NXDN_CALL_GROUP, false);
    air_voice(8);
    channel_quiet(800);
    glue_feed_audio();
    check("the late group call after it: taken", call_now(&c) && (c.src == 1234) && (c.dst == 100));
    check_voice_end("the late group call", 0, 32);
}

// Joined late into another unit's individual call: begun on its frames, then its SACCH superframe's VCALL says it is
// not ours: ended, shown so, nothing in last heard; its later frames left alone
static void rx_late_other_unit(void)
{
    nxdn_call_t c;

    start(5);
    channel_quiet(1600);
    air_begin(2345, 88, 5, NXDN_CALL_INDIVIDUAL, false);
    air_voice(12);
    channel_quiet(800);
    glue_feed_audio();
    check("another unit's call: ended once its VCALL is read", !call_now(&c));
    check_int("not in last heard", last_heard_count(), 0);
    check("at most its first superframe's voice decoded (16)", fake_decoded_n <= 16);
    check("the playback told it ended", fake_play_ends >= 1);
}

// Another RAN than the channel's: left alone; RAN 0 on the channel takes any
static void rx_other_ran(void)
{
    nxdn_call_t c;

    start(5);
    channel_quiet(1600);
    air_begin(1234, 100, 9, NXDN_CALL_GROUP, true);
    air_voice(8);
    glue_feed_audio();
    check("RAN 9, while on: received (its frames counted)", nxdn_radio_stats.frames >= 8);
    check("RAN 9 on a RAN 5 channel, while on: not shown", !call_now(&c));
    air_end();
    glue_feed_audio();
    check("RAN 9 on a RAN 5 channel: not shown", !call_now(&c));
    check_int("its voice not decoded", fake_decoded_n, 0);
    check_int("not in last heard", last_heard_count(), 0);
    nxdn_radio_stop();
    start(0);
    sent_n = 0;
    channel_quiet(1600);
    air_begin(1234, 100, 9, NXDN_CALL_GROUP, true);
    air_voice(4);
    channel_quiet(800); // 100 ms: the last frame decoded once samples follow it
    glue_feed_audio();
    check("RAN 9 on a RAN 0 channel: taken", call_now(&c) && (c.ran == 9));
    check_voice_end("RAN 0 takes any", 0, 16);
}

// audit C-21: another unit's individual call, a FACCH1 of another message in it (a VCALL_IV, 0x03: an encrypted
// call's IV): still not ours, its later frames left alone until its SACCH superframe's VCALL says so again
static void rx_other_unit_facch(void)
{
    nxdn_call_t c;
    uint8_t iv[10] = {0x03};

    start(5);
    channel_quiet(1600);
    air_begin(2345, 88, 5, NXDN_CALL_INDIVIDUAL, true);
    air_voice(4);
    glue_feed_audio();
    int prepares = fake_play_prepares; // its first frame readies the speaker before its VCALL is read (on_frame())
    air_facch(iv, 5, false, false);
    air_voice(2);
    glue_feed_audio();
    check("a FACCH1 of another message in another unit's call: not shown", !call_now(&c));
    air_voice(2);
    channel_quiet(800);
    glue_feed_audio();
    check("a FACCH1 of another message in another unit's call: its voice not decoded", fake_decoded_n == 0);
    check("a FACCH1 of another message in another unit's call: the speaker not readied again", fake_play_prepares == prepares);
    check_int("not in last heard", last_heard_count(), 0);
}

// audit C-21: a call of another RAN whose first frame's SACCH (the RAN) fails, its FACCH1 VCALL holding: left alone;
// a call of the channel's RAN with its first SACCH lost is still taken, from its next frames
static void rx_other_ran_bad_sacch(void)
{
    nxdn_call_t c;

    start(5);
    channel_quiet(1600);
    air_begin(1234, 100, 9, NXDN_CALL_GROUP, false);
    air_facch(air.vcall, 9, true, true);
    air_voice(2);
    glue_feed_audio();
    check("RAN 9 on a RAN 5 channel, its first SACCH lost: not shown", !call_now(&c));
    air_voice(6);
    channel_quiet(800);
    glue_feed_audio();
    check_int("the first frame's SACCH failed, the others held", (long)nxdn_radio_stats.sacch_ok, 8);
    check("RAN 9, its first SACCH lost: the speaker never readied", fake_play_prepares == 0);
    check_int("RAN 9, its first SACCH lost: not in last heard", last_heard_count(), 0);
    glue_idle(500);
    sent_n = 0;
    fake_decoded_n = fake_play_puts = fake_play_silent = fake_decoded_in_place = 0;
    air_begin(1234, 100, 5, NXDN_CALL_GROUP, false);
    air_facch(air.vcall, 5, true, true);
    air_voice(8);
    channel_quiet(800);
    glue_feed_audio();
    check("RAN 5, its first SACCH lost: taken", call_now(&c) && (c.src == 1234) && (c.dst == 100) && (c.ran == 5));
    check_voice_end("RAN 5, its first SACCH lost", 0, 32);
}

// Joining late (the VCALL frame missed): the call begins on two voice frames in step; the first one's voice, held
// until then, decoded first; the caller from the SACCH superframe
static void rx_late_entry(void)
{
    nxdn_call_t c;

    start(5);
    channel_quiet(1600);
    air_begin(1234, 100, 5, NXDN_CALL_GROUP, false);
    air_voice(8);
    channel_quiet(800); // 100 ms: the last frame decoded once samples follow it
    glue_feed_audio();
    check("joined late: in the call", call_now(&c));
    check("the caller from the SACCH superframe", (c.src == 1234) && (c.dst == 100));
    check_voice_end("joined late", 0, 32);
}

// Two calls one after the other: each in last heard, the voice of both in order
static void rx_two_calls(void)
{
    last_heard_entry_t e;

    start(5);
    channel_quiet(1600);
    air_begin(1234, 100, 5, NXDN_CALL_GROUP, true);
    air_voice(4);
    air_end();
    channel_quiet(4000);
    air_begin(4321, 200, 5, NXDN_CALL_GROUP, true);
    air_voice(4);
    air_end();
    channel_quiet(4000);
    glue_feed_audio();
    check_int("last heard: two", last_heard_count(), 2);
    check("the newest first", last_heard_get(0, &e) && (e.id == 4321) && (e.tg_or_pc == 200));
    check("unnamed: no text", e.text[0] == '\0');
    check_voice("two calls", 0, 32);
    check_int("two calls counted", (long)nxdn_radio_stats.calls, 2);
}

// Noise at the radio's level (rms ~4650, nxdn-noise RESULTS.md), 20 s: no call begun, nothing decoded
static void rx_noise(void)
{
    nxdn_call_t c;

    start(0);
    for (int s = 0; s < 20; s++) {
        channel_noise(8000, 4650);
        glue_feed_audio();
        check("noise: no call", !call_now(&c));
    }
    check_int("noise: the speaker never readied", fake_play_prepares, 0);
    check_int("noise: no voice decoded", fake_decoded_n, 0);
}

// The playback full: the newest frames dropped, counted, not decoded
static void rx_playback_full(void)
{
    start(5);
    fake_play_full = true;
    channel_quiet(1600);
    air_begin(1234, 100, 5, NXDN_CALL_GROUP, true);
    air_voice(4);
    channel_quiet(800); // 100 ms: the last frame decoded once samples follow it
    glue_feed_audio();
    check_int("nothing decoded", fake_decoded_n, 0);
    check("the drops counted: the 16 frames, and up to 8 coasted after the signal",
          (nxdn_radio_stats.pcm_drops >= 16) && (nxdn_radio_stats.pcm_drops <= 24));
}

// Stopped in a call: the call over, shown so; started again: a call taken as before
static void rx_stop_start(void)
{
    nxdn_call_t c;
    int posts;

    start(5);
    channel_quiet(1600);
    air_begin(1234, 100, 5, NXDN_CALL_GROUP, true);
    air_voice(4);
    channel_quiet(800); // 100 ms: the last frame decoded once samples follow it
    glue_feed_audio();
    check("in the call", call_now(&c));
    posts = fake_signal_posts;
    nxdn_radio_stop();
    check("stopped: no call", !call_now(&c));
    check("stopped: shown", fake_signal_posts > posts);
    check("stopped: the receiver off", fake_ops == NULL);
    nxdn_radio_stop(); // again: nothing
    fake_modem_busy = true;
    start(5);
    check("the modem another's: not started", fake_ops == NULL);
    fake_modem_busy = false;
    start(5);
    check("started again", fake_ops != NULL);
    sent_n = 0;
    fake_decoded_n = fake_play_puts = fake_play_silent = fake_decoded_in_place = 0;
    channel_quiet(1600);
    air_begin(4321, 200, 5, NXDN_CALL_GROUP, true);
    air_voice(4);
    channel_quiet(800); // 100 ms: the last frame decoded once samples follow it
    glue_feed_audio();
    check("a call taken after the restart", call_now(&c) && (c.src == 4321));
    check_voice_end("after the restart", 0, 16);
}

/* ---- transmit: the FIFO's dibits decoded with the core's receiver ---- */

static struct {
    int vcalls, rels, frames;
    uint8_t type, ran;
    uint16_t src, dst, rel_src, rel_dst;
    uint8_t vox[256][9];
    int n_vox, voice_after_rel;
} got;

static void got_frame(void *ctx, const nxdn_frame_t *f)
{
    uint8_t type;
    uint16_t src, dst;

    (void)ctx;
    got.frames++;
    if (f->sacch_ok) {
        got.ran = f->sacch_sr & 0x3F;
    }
    for (int h = 0; h < 2; h++) {
        if (!(f->halves & (1 << h)) && (f->facch_ok & (1 << h)) && nxdn_msg_call(f->facch[h], 10, &type, &src, &dst)) {
            if ((f->facch[h][0] & 0x3F) == NXDN_MSG_VCALL) {
                got.vcalls++;
                got.type = type;
                got.src = src;
                got.dst = dst;
            } else {
                got.rels++;
                got.rel_src = src;
                got.rel_dst = dst;
            }
        }
    }
    for (int k = 0; k < 4; k++) {
        if (f->halves & (1 << (k / 2))) {
            if (got.rels) {
                got.voice_after_rel++;
            } else if (got.n_vox < 256) {
                memcpy(got.vox[got.n_vox++], f->vch[k], 9);
            }
        }
    }
}

// The FIFO's dibits: each symbol twice (checked), once each through the channel at 2400 and the core's receiver
static void decode_tx(void)
{
    static nxdn_rx rx;
    static uint8_t syms[TX_MAX / 2];
    int n = fake_tx_n / 2, pairs_ok = (fake_tx_n % 2) == 0;

    memset(&got, 0, sizeof(got));
    for (int i = 0; i < n; i++) {
        pairs_ok &= fake_tx[2 * i] == fake_tx[(2 * i) + 1];
        syms[i] = fake_tx[2 * i];
    }
    check("each NXDN48 symbol put twice (4800 a second)", pairs_ok);
    channel_reset();
    channel_quiet(1600);
    channel_symbols(syms, n, 2400);
    channel_quiet(4000);
    nxdn_rx_init(&rx, got_frame, NULL, false);
    for (int i = 0; i < audio_n; i += 160) {
        nxdn_rx_samples(&rx, &audio[i], (audio_n - i < 160) ? (audio_n - i) : 160);
    }
    audio_n = 0;
}

// the encoder's frames expected: the mic's halves two by two from the first, then silent ones
static void check_sent_voice(const char *what, int frames_from_mic, int silent)
{
    char line[96];
    uint8_t want[9];

    snprintf(line, sizeof(line), "%s: voice frames on the air", what);
    check_int(line, got.n_vox, frames_from_mic + silent);
    for (int i = 0; i < got.n_vox; i++) {
        if (i < frames_from_mic) {
            fake_ambe_for(2 * i, want);
        } else {
            fake_ambe_of(0, 0, want); // silence
        }
        if (memcmp(got.vox[i], want, 9) != 0) {
            snprintf(line, sizeof(line), "%s: voice frame %d as encoded", what, i);
            check(line, false);
            return;
        }
    }
}

// A group call of 4 NXDN frames (16 voice frames, 32 mic halves): the lead (+3 -3), the VCALL with our unit, the
// group and the RAN, every voice frame in order, the TX_REL; the transmitter keyed after the first frame was put, at
// NXDN48's deviation; the receiver again afterwards
static void tx_group_call(void)
{
    start(7);
    nxdn_radio_set_target(7, OWN, 300, false);
    int inits = fake_rx_inits, resets = fake_vocoder_resets;
    uint32_t calls = nxdn_tx_stats[0];
    glue_transmit(32);
    check_int("the lead, the preamble and the first frame put before keying", fake_tx_puts_before_key,
              2 * (144 + NXDN_PREAMBLE_SYMS + NXDN_FRAME_SYMS));
    bool lead = true;
    for (int i = 0; i < 144; i++) {
        lead &= fake_tx[2 * i] == ((i & 1) ? 3 : 1);
    }
    check("the lead: +3, -3 ... (dibits 01, 11)", lead);
    check_int("NXDN48's deviation", (long)fake_mod_scale, (long)nxdn_tx_dev);
    check("full power", !fake_low_power);
    check("the vocoder reset first", fake_vocoder_resets > resets);
    check("finished keyed", (fake_fifo_finishes == 1) && fake_fifo_finish_keyed);
    check_int("the receiver again afterwards", fake_rx_inits, inits + 1);
    check_int("a call counted", (long)(nxdn_tx_stats[0] - calls), 1);
    check_int("4 frames counted", (long)nxdn_tx_stats[1], 4);
    check_int("16 frames encoded", (long)nxdn_tx_stats[2], 16);
    decode_tx();
    check("the VCALL: a group call from our unit to the group",
          (got.vcalls >= 1) && (got.type == NXDN_CALL_GROUP) && (got.src == OWN) && (got.dst == 300));
    check_int("the RAN", got.ran, 7);
    check_sent_voice("group call", 16, 0);
    check("the TX_REL, same caller and group", (got.rels >= 1) && (got.rel_src == OWN) && (got.rel_dst == 300));
    check_int("no voice after the TX_REL", got.voice_after_rel, 0);
}

// Released after 5 mic halves: 2 frames from the mic (the 5th half dropped), the frame of 4 filled with silence,
// then the TX_REL
static void tx_partial(void)
{
    start(7);
    nxdn_radio_set_target(7, OWN, 300, false);
    glue_transmit(5);
    decode_tx();
    check_sent_voice("released mid-frame", 2, 2);
    check("then the TX_REL", got.rels >= 1);
}

// An individual call at 50 mW
static void tx_individual_low(void)
{
    start(7);
    nxdn_radio_set_target(7, OWN, 4242, true);
    nxdn_tx_low_power = 1;
    glue_transmit(8);
    nxdn_tx_low_power = 0;
    check("50 mW asked", fake_low_power);
    decode_tx();
    check("the VCALL: individual to 4242", (got.vcalls >= 1) && (got.type == NXDN_CALL_INDIVIDUAL) &&
                                               (got.dst == 4242) && (got.src == OWN));
    check_sent_voice("individual", 4, 0);
}

// The transmitter not keyed: nothing after the first put, the mic not read, finished unkeyed, no underruns taken
static void tx_key_fails(void)
{
    start(7);
    nxdn_tx_stats[3] = 99;
    fake_key_fails = true;
    glue_transmit(32);
    check_int("nothing put after the failed key", fake_tx_n, fake_tx_puts_before_key);
    check_int("the mic not read", fake_mic_halves, 0);
    check("finished unkeyed", (fake_fifo_finishes == 1) && !fake_fifo_finish_keyed);
    check_int("the underruns of the last call kept", (long)nxdn_tx_stats[3], 99);
    check("the receiver again", fake_ops != NULL);
}

// The lead at most 240 symbols (100 ms) whatever is asked over the cable
static void tx_lead_clamp(void)
{
    start(7);
    nxdn_tx_lead = 1000;
    glue_transmit(8);
    nxdn_tx_lead = 144;
    check_int("the lead clamped: 240 symbols, then the preamble and the first frame", fake_tx_puts_before_key,
              2 * (240 + NXDN_PREAMBLE_SYMS + NXDN_FRAME_SYMS));
}

// The PTT through nxdn_radio_transmit(): transmitting while held
static void tx_ptt(void)
{
    start(7);
    check("not transmitting", !nxdn_radio_transmitting());
    nxdn_radio_transmit(true);
    check("the PTT held: transmitting", nxdn_radio_transmitting());
    nxdn_radio_transmit(false);
    check("released: not", !nxdn_radio_transmitting());
}

// Smoke: the glue's transmission into the glue's receiver (another radio's, RAN 7)
static void loopback(void)
{
    nxdn_call_t c;
    static uint8_t syms[TX_MAX / 2];

    start(7);
    nxdn_radio_set_target(7, OWN, 300, false);
    glue_transmit(32);
    int n = fake_tx_n / 2;
    for (int i = 0; i < n; i++) {
        syms[i] = fake_tx[2 * i];
    }
    nxdn_radio_stop();
    start(7);
    nxdn_radio_set_target(7, 99, 300, false);
    channel_reset();
    channel_quiet(1600);
    channel_symbols(syms, n - NXDN_FRAME_SYMS, 2400); // all but the TX_REL frame
    channel_quiet(800);
    glue_feed_audio();
    check("received: our call to the group", call_now(&c) && (c.src == OWN) && (c.dst == 300));
    check("its voice: 16 frames (and up to 8 coasted)", (fake_decoded_n >= 16) && (fake_decoded_n <= 24));
    bool same = true;
    for (int i = 0; i < 16; i++) {
        uint8_t want[9];
        fake_ambe_for(2 * i, want);
        same &= memcmp(fake_decoded[i], want, 9) == 0;
    }
    check("its voice as encoded", same);
    check_int("each frame decoded into the playback", fake_play_puts - fake_play_silent, fake_decoded_n);
    check_playback("loopback", fake_decoded_n);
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
// The group call of nx_rx_group_call fed in parts: the same call shown and ended, every voice frame decoded in order
static void rx_parts(void)
{
    nxdn_call_t c;

    start(5);
    channel_quiet(1600);
    air_begin(1234, 100, 5, NXDN_CALL_GROUP, true);
    air_voice(8);
    feed_parts();
    check("in parts: in the call, 1234 to the group 100", call_now(&c) && (c.src == 1234) && (c.dst == 100));
    air_end();
    channel_quiet(800);
    feed_parts();
    check("in parts: the TX_REL ended it", !call_now(&c));
    check_voice("in parts", 0, 32);
}

const scenario_t nxdn_scenarios[] = {
    {"nx_rx_group_call", rx_group_call},
    {"nx_rx_parts", rx_parts},
    {"nx_rx_encrypted", rx_encrypted},
    {"nx_rx_timeout", rx_timeout},
    {"nx_rx_individual_ours", rx_individual_ours},
    {"nx_rx_individual_other", rx_individual_other},
    {"nx_rx_other_ran", rx_other_ran},
    {"nx_rx_ignored_then_late", rx_ignored_then_late},
    {"nx_rx_late_other_unit", rx_late_other_unit},
    {"nx_rx_late_entry", rx_late_entry},
    {"nx_rx_other_unit_facch", rx_other_unit_facch},
    {"nx_rx_other_ran_bad_sacch", rx_other_ran_bad_sacch},
    {"nx_rx_two_calls", rx_two_calls},
    {"nx_rx_noise", rx_noise},
    {"nx_rx_playback_full", rx_playback_full},
    {"nx_rx_stop_start", rx_stop_start},
    {"nx_tx_group_call", tx_group_call},
    {"nx_tx_partial", tx_partial},
    {"nx_tx_individual_low", tx_individual_low},
    {"nx_tx_key_fails", tx_key_fails},
    {"nx_tx_lead_clamp", tx_lead_clamp},
    {"nx_tx_ptt", tx_ptt},
    {"nx_loopback", loopback},
    {NULL, NULL},
};
