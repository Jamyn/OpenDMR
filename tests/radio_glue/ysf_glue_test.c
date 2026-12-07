// src/services/ysf_radio.c, the YSF receiver's glue (its header comment and ysf_radio.h). Receive: calls made with the
// core's own transmitter (ysf_tx_preamble / _hc_tc / _vd2) shaped as C4FM (glue.h) into the firmware's
// demodulator (p25_demod.c with YSF's sync); checked: the call shown (from the header, or late from a V/D frame and the
// caller from the FN 1 frame), its DG-ID, every AMBE frame to the vocoder in order (as the core reads the same frames
// straight from the dibits: V/D mode 2 carries 49 of each frame's 72 bits), the end on the terminator or 350 ms
// without a frame. Transmit: the FIFO's frames, each against the frame the core makes of what the glue should have sent
// (the header, the V/D frames with their numbers, data channel and the encoder's AMBE frames in order, the terminator),
// and read back with the core's receiver; the FIFO never overfilled. Wires-X DTMF: the frames and digits sent.
#include "glue.h"

#include "codeplug.h"
#include "ysf_core.h"
#include "ysf_radio.h"

// ysf_radio.c's settings over the cable (no header has them)
extern volatile uint32_t ysf_tx_dev, ysf_tx_lead, ysf_tx_low_power, ysf_tx_stats[4];

#define ALL "**********"

/* ---- a call on the air, made with the core's transmitter ---- */

static uint8_t sent_dibits[60 * YSF_FRAME_DIBITS]; // what went on the air, for the core to read straight
static int sent_n;
static ysf_fich_t fich;

static void air(const uint8_t *d, int n)
{
    channel_symbols_rrc(d, n);
    if (sent_n + n <= (int)sizeof(sent_dibits)) {
        memcpy(&sent_dibits[sent_n], d, (size_t)n);
        sent_n += n;
    }
}

static void air_header(const char *dst, const char *src, uint8_t dgid, uint8_t dt, bool send)
{
    uint8_t d[YSF_FRAME_DIBITS];

    memset(&fich, 0, sizeof(fich));
    fich.fi = YSF_FI_HC;
    fich.cs = 2;
    fich.ft = 6;
    fich.dt = dt;
    fich.sc = dgid;
    ysf_tx_preamble(d, 192);
    air(d, 192);
    if (send) {
        ysf_tx_hc_tc(&fich, YSF_FI_HC, dst, src, d);
        air(d, YSF_FRAME_DIBITS);
    }
}

static int frame_k; // AMBE frames made so far

static void air_vd2(const char *dst, const char *src, int first_fn, int count)
{
    uint8_t d[YSF_FRAME_DIBITS], dch[10], ambe[5][9];

    for (int k = 0; k < count; k++) {
        int fn = (first_fn + k) % 7;
        for (int j = 0; j < 5; j++, frame_k++) {
            for (int b = 0; b < 9; b++) {
                ambe[j][b] = (uint8_t)((31 * (frame_k + 1)) + (13 * b) + 1);
            }
        }
        fich.fn = (uint8_t)fn;
        ysf_vd2_dch(fn, dst, src, NULL, dch);
        ysf_tx_vd2(&fich, dch, (const uint8_t(*)[9])ambe, d);
        air(d, YSF_FRAME_DIBITS);
    }
}

static void air_tc(const char *dst, const char *src)
{
    uint8_t d[YSF_FRAME_DIBITS];

    ysf_tx_hc_tc(&fich, YSF_FI_TC, dst, src, d);
    air(d, YSF_FRAME_DIBITS);
}

// the AMBE frames the core reads from the same dibits straight (no channel)
static uint8_t want[256][9];
static int want_n;

static void read_straight(void)
{
    static ysf_rx r;

    want_n = 0;
    ysf_rx_init(&r);
    for (int i = 0; i < sent_n; i++) {
        ysf_rx_event_t e = ysf_rx_dibit(&r, sent_dibits[i]);
        bool vd = (r.fich.dt == YSF_DT_VD2) || (r.fich.dt == YSF_DT_VD1);
        if (((e == YSF_RX_VOICE) || ((e == YSF_RX_FRAME) && vd && (r.voices == 5))) && (want_n < 256)) {
            memcpy(want[want_n++], r.voice[(e == YSF_RX_VOICE) ? r.voice_j : 4], 9);
        }
    }
}

// the AMBE frames decoded: as read straight from first, count of them; coast: up to extra more (noise read on)
static void check_voice(const char *what, int first, int count, int extra)
{
    char line[96];

    read_straight();
    check_playback(what, fake_decoded_n);
    snprintf(line, sizeof(line), "%s: AMBE frames decoded", what);
    if (extra) {
        check(line, (fake_decoded_n >= count) && (fake_decoded_n <= count + extra));
    } else {
        check_int(line, fake_decoded_n, count);
    }
    snprintf(line, sizeof(line), "%s: the frames read straight", what);
    check(line, want_n >= first + count);
    bool differ = false;
    for (int i = 0; (i < count) && (i < fake_decoded_n) && (first + i < want_n); i++) {
        differ |= (i > 0) && (memcmp(want[first + i], want[first + i - 1], 9) != 0);
        if (memcmp(fake_decoded[i], want[first + i], 9) != 0) {
            snprintf(line, sizeof(line), "%s: AMBE frame %d as sent", what, i);
            check(line, false);
            return;
        }
    }
    snprintf(line, sizeof(line), "%s: the frames sent not all alike", what);
    check(line, (count < 2) || differ);
}

static bool call_now(ysf_call_t *c)
{
    return ysf_radio_call(c);
}

/* ---- receive ---- */

// A call with its header: shown with the caller, the destination and the DG-ID while on, every AMBE frame decoded in
// order, the terminator ends it at once
static void rx_call(void)
{
    ysf_call_t c;

    ysf_radio_start();
    channel_quiet(1600);
    air_header(ALL, "VE3YSF", 0, YSF_DT_VD2, true);
    air_vd2(ALL, "VE3YSF", 0, 8);
    glue_feed_audio();
    check("in the call", call_now(&c));
    check("the caller, to ALL", (strcmp(c.src, "VE3YSF") == 0) && (strcmp(c.dst, ALL) == 0));
    check("not muted, DG-ID 0", !c.muted && (c.dgid == 0));
    check_int("the speaker made ready once", fake_play_prepares, 1);
    check("heard within 200 ms", ysf_radio_heard_within(200));
    air_tc(ALL, "VE3YSF");
    glue_feed_audio();
    glue_gone(60);
    check("the terminator ended it", !call_now(&c));
    check("the playback told the call ended", fake_play_ends >= 1);
    check_voice("call", 0, 40, 0);
    check_int("one call counted", (long)ysf_radio_stats.calls, 1);
    glue_gone(1500);
    check("not heard within 1 s, 1.5 s on", !ysf_radio_heard_within(1000));
}

// Joined late (the header missed): the call begins on a V/D frame, the caller not known until the FN 1 frame
static void rx_late(void)
{
    ysf_call_t c;

    ysf_radio_start();
    channel_quiet(1600);
    air_header(ALL, "VE3LAT", 0, YSF_DT_VD2, false);
    fich.fi = YSF_FI_CC;
    air_vd2(ALL, "VE3LAT", 3, 3); // FN 3, 4, 5
    glue_feed_audio();
    check("joined late: in the call, the caller not known yet", call_now(&c) && (c.src[0] == '\0'));
    air_vd2(ALL, "VE3LAT", 6, 3); // FN 6, 0, 1
    air_tc(ALL, "VE3LAT");
    glue_feed_audio();
    glue_gone(60);
    check_voice("joined late", 0, 30, 0);
}

// Joined late, the caller learnt: checked while the call is on
static void rx_late_caller(void)
{
    ysf_call_t c;

    ysf_radio_start();
    channel_quiet(1600);
    air_header(ALL, "VE3LAT", 0, YSF_DT_VD2, false);
    fich.fi = YSF_FI_CC;
    air_vd2(ALL, "VE3LAT", 5, 5); // FN 5, 6, 0, 1, 2
    glue_feed_audio();
    check("the caller from the FN 1 frame, the destination from FN 0",
          call_now(&c) && (strcmp(c.src, "VE3LAT") == 0) && (strcmp(c.dst, ALL) == 0));
}

// No terminator: the call ends 350 ms after the last frame (and the frames the demodulator reads on, noise)
static void rx_timeout(void)
{
    ysf_call_t c;

    ysf_radio_start();
    channel_quiet(1600);
    air_header(ALL, "VE3YSF", 0, YSF_DT_VD2, true);
    air_vd2(ALL, "VE3YSF", 0, 4);
    glue_feed_audio();
    glue_gone(250);
    check("250 ms on: still in the call", call_now(&c));
    glue_gone(1000);
    check("1.25 s on: ended", !call_now(&c));
    check_voice("timed out", 0, 20, 15);
}

// Another DG-ID than the channel's: counted, played all the same, the call's DG-ID shown; DG-ID 0 on the channel
// counts none
static void rx_other_dgid(void)
{
    ysf_call_t c;

    ysf_radio_set_dgid(20);
    ysf_radio_start();
    channel_quiet(1600);
    air_header(ALL, "VE3YSF", 33, YSF_DT_VD2, true);
    air_vd2(ALL, "VE3YSF", 0, 3);
    glue_feed_audio();
    check("in the call, its DG-ID 33", call_now(&c) && (c.dgid == 33));
    check("counted", ysf_radio_stats.other_dgid >= 3);
    air_tc(ALL, "VE3YSF");
    glue_feed_audio();
    glue_gone(60);
    check_voice("another DG-ID", 0, 15, 0);
    ysf_radio_set_dgid(0);
    uint32_t other = ysf_radio_stats.other_dgid, frames = ysf_radio_stats.frames;
    air_header(ALL, "VE3YSF", 33, YSF_DT_VD2, true);
    air_vd2(ALL, "VE3YSF", 0, 2);
    glue_feed_audio();
    check("DG-ID 0 on the channel: the frames received", ysf_radio_stats.frames - frames >= 2);
    check_int("DG-ID 0 on the channel: none counted", (long)(ysf_radio_stats.other_dgid - other), 0);
}

// A header of voice full rate (VW, not played here): the call shown, muted
static void rx_muted(void)
{
    ysf_call_t c;

    ysf_radio_start();
    channel_quiet(1600);
    air_header(ALL, "VE3VFR", 0, YSF_DT_VFR, true);
    channel_quiet(800);
    glue_feed_audio();
    check("in the call, muted", call_now(&c) && c.muted && (strcmp(c.src, "VE3VFR") == 0));
}

// The playback full: the newest frames dropped, counted, not decoded
static void rx_playback_full(void)
{
    ysf_radio_start();
    fake_play_full = true;
    channel_quiet(1600);
    air_header(ALL, "VE3YSF", 0, YSF_DT_VD2, true);
    air_vd2(ALL, "VE3YSF", 0, 3);
    air_tc(ALL, "VE3YSF");
    glue_feed_audio();
    glue_gone(60);
    check_int("nothing decoded", fake_decoded_n, 0);
    check_int("the drops counted", (long)ysf_radio_stats.pcm_drops, 15);
}

// Noise at the radio's level, 10 s: no call, nothing decoded
static void rx_noise(void)
{
    ysf_call_t c;

    ysf_radio_start();
    for (int s = 0; s < 10; s++) {
        channel_noise(8000, 4650);
        glue_feed_audio();
        check("noise: no call", !call_now(&c));
    }
    check_int("noise: nothing decoded", fake_decoded_n, 0);
}

// Stopped in a call: no call, shown so; the modem another's: not started; started again: a call taken
static void rx_stop_start(void)
{
    ysf_call_t c;
    int posts;

    ysf_radio_start();
    channel_quiet(1600);
    air_header(ALL, "VE3YSF", 0, YSF_DT_VD2, true);
    air_vd2(ALL, "VE3YSF", 0, 2);
    glue_feed_audio();
    check("in the call", call_now(&c));
    posts = fake_signal_posts;
    ysf_radio_stop();
    check("stopped: no call", !call_now(&c));
    check("stopped: shown", fake_signal_posts > posts);
    ysf_radio_stop();
    fake_modem_busy = true;
    ysf_radio_start();
    check("the modem another's: not started", fake_ops == NULL);
    fake_modem_busy = false;
    ysf_radio_start();
    check("started again", fake_ops != NULL);
    fake_decoded_n = fake_decoded_in_place = fake_play_puts = fake_play_silent = 0;
    sent_n = 0;
    channel_quiet(1600);
    air_header(ALL, "VE3TWO", 0, YSF_DT_VD2, true);
    air_vd2(ALL, "VE3TWO", 0, 2);
    air_tc(ALL, "VE3TWO");
    glue_feed_audio();
    glue_gone(60);
    check_voice("after the restart", 0, 10, 0);
}

/* ---- transmit: the FIFO's frames against the core's ---- */

// the transmission's frames: [lead][HC][V/D ...][TC]; each V/D frame against the core's from what should be in it:
// FN 0 .. 6 again and again, DG-ID dgid, the encoder's frames 5 a frame (from mic half 0, silence after silent_from)
static void check_tx(const char *what, int lead, int frames, uint8_t dgid, int silent_from)
{
    char line[120];
    uint8_t ref[YSF_FRAME_DIBITS], dch[10], ambe[5][9];
    ysf_fich_t f = {.fi = YSF_FI_HC, .cs = 2, .cm = 0, .ft = 6, .dt = YSF_DT_VD2, .sc = dgid};

    snprintf(line, sizeof(line), "%s: the lead, the header, %d V/D frames, the terminator", what, frames);
    check_int(line, fake_tx_n, lead + ((frames + 2) * YSF_FRAME_DIBITS));
    bool lead_ok = true;
    for (int i = 0; i < lead; i++) {
        lead_ok &= fake_tx[i] == ((i & 1) ? 3 : 1);
    }
    snprintf(line, sizeof(line), "%s: the lead +3 -3 ...", what);
    check(line, lead_ok);
    ysf_tx_hc_tc(&f, YSF_FI_HC, ALL, "VE3OWN", ref);
    snprintf(line, sizeof(line), "%s: the header, from VE3OWN to ALL", what);
    check(line, memcmp(&fake_tx[lead], ref, YSF_FRAME_DIBITS) == 0);
    for (int k = 0; k < frames; k++) {
        f.fn = (uint8_t)(k % 7);
        ysf_vd2_dch(k % 7, ALL, "VE3OWN", YSF_RADIO_ID, dch); // Rem4 and DT1 as DMR2YSF sends them (#319)
        for (int j = 0; j < 5; j++) {
            int e = (5 * k) + j; // the encoding: mic halves 2e, 2e + 1
            if (2 * e >= silent_from) {
                fake_ambe_of(0, 0, ambe[j]);
            } else if ((2 * e) + 1 >= silent_from) {
                fake_ambe_of((2 * e) + 1, 0, ambe[j]);
            } else {
                fake_ambe_for(2 * e, ambe[j]);
            }
        }
        ysf_tx_vd2(&f, dch, (const uint8_t(*)[9])ambe, ref);
        if (memcmp(&fake_tx[lead + ((k + 1) * YSF_FRAME_DIBITS)], ref, YSF_FRAME_DIBITS) != 0) {
            snprintf(line, sizeof(line), "%s: V/D frame %d (FN %d, its data channel, its 5 AMBE frames)", what, k,
                     k % 7);
            check(line, false);
            return;
        }
    }
    ysf_tx_hc_tc(&f, YSF_FI_TC, ALL, "VE3OWN", ref);
    snprintf(line, sizeof(line), "%s: the terminator", what);
    check(line, memcmp(&fake_tx[lead + ((frames + 1) * YSF_FRAME_DIBITS)], ref, YSF_FRAME_DIBITS) == 0);
    snprintf(line, sizeof(line), "%s: the FIFO never overfilled", what);
    check_int(line, fake_fifo_overflows, 0);
}

// 2 s held (200 mic halves: 100 encodings, 20 V/D frames) on DG-ID 12: keyed after the lead and the header were put,
// at YSF's deviation; read back by the core: the header's caller and FN 0 .. 6 again and again
static void tx_call(void)
{
    static ysf_rx r;
    char src[11], dst[11];
    int hc = 0, tc = 0, vd = 0;
    bool fn_ok = true;

    ysf_radio_set_dgid(12);
    ysf_radio_start();
    int inits = fake_rx_inits;
    glue_transmit(200);
    check_int("keyed after the lead and the header", fake_tx_puts_before_key, 192 + YSF_FRAME_DIBITS);
    check_int("YSF's deviation", (long)fake_mod_scale, (long)ysf_tx_dev);
    check("finished keyed", (fake_fifo_finishes == 1) && fake_fifo_finish_keyed);
    check_int("receiving again afterwards", fake_rx_inits, inits + 1);
    check_int("20 frames counted", (long)ysf_tx_stats[1], 20);
    check_tx("call", 192, 20, 12, 1 << 30);
    ysf_rx_init(&r);
    for (int i = 0; i < fake_tx_n; i++) {
        if (ysf_rx_dibit(&r, fake_tx[i]) == YSF_RX_FRAME) {
            if (r.fich.fi == YSF_FI_HC) {
                hc++;
                ysf_callsign(r.dch[0], dst);
                ysf_callsign(r.dch[0] + YSF_CALL_LEN, src);
            } else if (r.fich.fi == YSF_FI_TC) {
                tc++;
            } else {
                fn_ok &= (r.fich.fn == vd % 7) && (r.fich.sc == 12);
                vd++;
            }
        }
    }
    check("read back: a header from VE3OWN to ALL", (hc == 1) && (strcmp(src, "VE3OWN") == 0) &&
                                                       (strcmp(dst, ALL) == 0));
    check("read back: 20 V/D frames, FN 0 .. 6 again and again, DG-ID 12", (vd == 20) && fn_ok);
    check_int("read back: a terminator", tc, 1);
}

// Released after 13 mic halves: encodings 0 - 5 from the mic, the 13th half dropped (10 ms), then 4 of silence
static void tx_partial(void)
{
    ysf_radio_start();
    glue_transmit(13);
    check_tx("released mid-frame", 192, 2, 0, 12);
}

// The lead at most 480 dibits whatever is asked over the cable; none asked: none
static void tx_lead(void)
{
    ysf_radio_start();
    ysf_tx_lead = 2000;
    glue_transmit(10);
    check_tx("lead 2000 asked", 480, 1, 0, 1 << 30);
    fake_tx_n = 0;
    ysf_tx_lead = 0;
    glue_transmit(10);
    ysf_tx_lead = 192;
    check_int("no lead: the header first", fake_tx_puts_before_key, YSF_FRAME_DIBITS);
}

// Not keyed: nothing after the header, the mic not read, finished unkeyed, the underruns kept; keyed: taken; 50 mW
static void tx_key_fails(void)
{
    ysf_radio_start();
    ysf_tx_stats[3] = 99;
    fake_fifo_underruns = 5;
    fake_key_fails = true;
    glue_transmit(100);
    check_int("nothing put after the failed key", fake_tx_n, fake_tx_puts_before_key);
    check_int("the mic not read", fake_mic_halves, 0);
    check("finished unkeyed", (fake_fifo_finishes == 1) && !fake_fifo_finish_keyed);
    check_int("the underruns kept", (long)ysf_tx_stats[3], 99);
    fake_key_fails = false;
    ysf_tx_low_power = 1;
    glue_transmit(10);
    ysf_tx_low_power = 0;
    check("50 mW asked", fake_low_power);
    check_int("keyed: the underruns taken", (long)ysf_tx_stats[3], 5);
}

// The DG-ID: above the codeplug's highest, 0
static void tx_dgid_range(void)
{
    ysf_radio_start();
    ysf_radio_set_dgid(CODEPLUG_YSF_DGID_MAX + 1);
    glue_transmit(10);
    check_tx("DG-ID out of range", 192, 1, 0, 1 << 30);
}

/* ---- Wires-X DTMF ---- */

/* YSFGateway's reading of a room command (g4klx/YSFClients YSFGateway/DTMF.cpp CDTMF::decodeVDMode2Slice()), ported
   with its own tables as tests/ysf/test_ysf_dtmf.py has them: only frames whose FICH says V/D mode 2 traffic (the
   gateway's dispatch), their five voice channels as raw bits (no deinterleave, no whitening), a digit taken on its 4th
   slice in a row, the command complete at the end of the transmission (a terminator's FICH) */
static const uint8_t GW_SIG[13] = {0x08, 0x80, 0xC9, 0x10, 0x26, 0xA0, 0xE3, 0x31, 0xE2, 0xE6, 0xD5, 0x08, 0x88};
static const uint8_t GW_MASK[13] = {0xCC, 0xCC, 0xDD, 0xDD, 0xEE, 0xEE, 0xFF, 0xFF, 0xEE, 0xEE, 0xDD, 0x99, 0x98};
static const uint8_t GW_SYM_MASK[11] = {0x33, 0x33, 0x22, 0x22, 0x11, 0x11, 0x11, 0x11, 0x22, 0x66, 0x66};
static const struct {
    char c;
    uint8_t v[11];
} GW_SYM[] = {
    {'0', {0x33, 0x11, 0x22, 0x02, 0x00, 0x00, 0x01, 0x11, 0x00, 0x04, 0x62}},
    {'1', {0x33, 0x10, 0x20, 0x20, 0x00, 0x01, 0x01, 0x10, 0x00, 0x04, 0x62}},
    {'2', {0x22, 0x23, 0x02, 0x02, 0x00, 0x10, 0x01, 0x01, 0x00, 0x04, 0x62}},
    {'3', {0x22, 0x22, 0x00, 0x20, 0x00, 0x11, 0x01, 0x00, 0x00, 0x04, 0x62}},
    {'4', {0x11, 0x11, 0x22, 0x02, 0x01, 0x00, 0x00, 0x11, 0x00, 0x06, 0x44}},
    {'5', {0x11, 0x10, 0x20, 0x20, 0x01, 0x01, 0x00, 0x10, 0x00, 0x06, 0x44}},
    {'6', {0x00, 0x23, 0x02, 0x02, 0x01, 0x10, 0x00, 0x01, 0x00, 0x06, 0x44}},
    {'7', {0x00, 0x22, 0x00, 0x20, 0x01, 0x11, 0x00, 0x00, 0x00, 0x06, 0x44}},
    {'8', {0x33, 0x11, 0x22, 0x02, 0x10, 0x00, 0x11, 0x11, 0x22, 0x60, 0x22}},
    {'9', {0x33, 0x10, 0x20, 0x20, 0x10, 0x01, 0x11, 0x10, 0x22, 0x60, 0x22}},
    {'#', {0x00, 0x22, 0x00, 0x20, 0x11, 0x11, 0x10, 0x00, 0x22, 0x62, 0x04}},
};

static struct {
    char data[16], command[16], last;
    bool pressed;
    int press_count, release_count;
} gw;

static char gw_symbol(const uint8_t s[13])
{
    static const int at[11] = {0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12};

    for (int k = 0; k < 13; k++) {
        if ((s[k] & GW_MASK[k]) != GW_SIG[k]) {
            return ' ';
        }
    }
    for (unsigned c = 0; c < sizeof(GW_SYM) / sizeof(GW_SYM[0]); c++) {
        bool same = true;
        for (int i = 0; i < 11; i++) {
            same &= (s[at[i]] & GW_SYM_MASK[i]) == GW_SYM[c].v[i];
        }
        if (same) {
            return GW_SYM[c].c;
        }
    }
    return '?';
}

// the command's status after a frame's five slices (end: the transmission's end): 0 none, 1 connect, 2 disconnect
static int gw_frame(const uint8_t *frame, bool end)
{
    for (int j = 0; j < 5; j++) {
        uint8_t s[13] = {0};
        for (int k = 0; frame && (k < 13); k++) {
            for (int b = 0; b < 8; b++) {
                int pos = 240 + 40 + (144 * j) + (8 * k) + b;
                s[k] = (uint8_t)(s[k] | (((frame[pos >> 1] >> (1 - (pos & 1))) & 1) << (7 - b)));
            }
        }
        char c = frame ? gw_symbol(s) : ' ';
        if ((c != ' ') && !end) {
            if (c == gw.last) {
                gw.press_count++;
            } else {
                gw.last = c;
                gw.press_count = 0;
            }
            if (!gw.pressed && (gw.press_count >= 3) && (strlen(gw.data) < sizeof(gw.data) - 1)) {
                gw.data[strlen(gw.data)] = c;
                gw.release_count = 0;
                gw.pressed = true;
            }
        } else {
            if ((end || (gw.release_count >= 100)) && gw.data[0]) {
                strcpy(gw.command, gw.data);
                memset(gw.data, 0, sizeof(gw.data));
                gw.release_count = 0;
            }
            gw.pressed = false;
            gw.release_count++;
            gw.press_count = 0;
            gw.last = ' ';
        }
        if (strcmp(gw.command, "#") == 0) {
            return 2;
        }
        if ((strlen(gw.command) == 6) && (gw.command[0] == '#') &&
            (strspn(gw.command + 1, "0123456789") == 5)) {
            return strcmp(gw.command, "#99999") ? 1 : 2;
        }
    }
    return 0;
}

// A room command, #12345 (the codeplug's digits: # is 0x0F; 0xFF after the last): refused when not receiving, empty,
// or while one is pending; sent by the task: the header, 10 frames of silence, each digit 4 frames with a frame of
// silence between them, the terminator; keyed once the FIFO was full enough (the command is longer than the FIFO),
// never overfilled. Read as YSFGateway reads it: nothing done before the terminator, then a connect to room 12345
static void dtmf(void)
{
    static const uint8_t code[] = {0x0F, 1, 2, 3, 4, 5, 0xFF};
    static const uint8_t empty[] = {0xFF};
    uint8_t ref[YSF_FRAME_DIBITS], dch[10];
    static const uint8_t silence[5][9] = {{0}};

    check("not receiving: refused", !ysf_radio_send_dtmf(code));
    ysf_radio_start();
    check("no code: refused", !ysf_radio_send_dtmf(NULL));
    check("empty: refused", !ysf_radio_send_dtmf(empty));
    check("taken", ysf_radio_send_dtmf(code));
    check("one pending: refused", !ysf_radio_send_dtmf(code));
    check("sent by the task", glue_data());
    check("finished keyed", fake_fifo_finish_keyed);
    check_int("the FIFO never overfilled", fake_fifo_overflows, 0);
    int frames = 10 + (6 * 4) + 5; // silence, the digits, the gaps
    check_int("the lead, the header, the frames, the terminator", fake_tx_n,
              192 + ((frames + 2) * YSF_FRAME_DIBITS));
    ysf_fich_t f = {.fi = YSF_FI_HC, .cs = 2, .cm = 0, .ft = 6, .dt = YSF_DT_VD2, .sc = 0};
    ysf_tx_hc_tc(&f, YSF_FI_HC, ALL, "VE3OWN", ref);
    check("the header", memcmp(&fake_tx[192], ref, YSF_FRAME_DIBITS) == 0);
    int k = 0;
    bool same = true;
    for (int i = 0; i < 10; i++, k++) {
        f.fn = (uint8_t)(k % 7);
        ysf_vd2_dch(k % 7, ALL, "VE3OWN", YSF_RADIO_ID, dch);
        ysf_tx_vd2(&f, dch, silence, ref);
        same &= memcmp(&fake_tx[192 + ((k + 1) * YSF_FRAME_DIBITS)], ref, YSF_FRAME_DIBITS) == 0;
    }
    check("10 frames of silence first, FN 0 .. 6 and on", same);
    k += (6 * 4) + 5;
    f.fn = (uint8_t)((k - 1) % 7);
    ysf_tx_hc_tc(&f, YSF_FI_TC, ALL, "VE3OWN", ref);
    bool tc = memcmp(&fake_tx[192 + ((k + 1) * YSF_FRAME_DIBITS)], ref, YSF_FRAME_DIBITS) == 0;
    check("the terminator last", tc);
    // each frame's FICH as the gateway's receiver reads it (the core's receiver over the captured dibits)
    static ysf_rx r;
    static int8_t kind[64]; // 1 V/D mode 2 traffic, 2 its terminator (V/D mode 2 too), 0 other or not decoded
    memset(kind, 0, sizeof(kind));
    ysf_rx_init(&r);
    for (int i = 0; i < fake_tx_n; i++) {
        if ((ysf_rx_dibit(&r, fake_tx[i]) == YSF_RX_FICH) && r.fich_ok) {
            int fr = (i - 192) / YSF_FRAME_DIBITS;
            if ((fr >= 0) && (fr < 64)) {
                kind[fr] = ((r.fich.fi == YSF_FI_CC) && (r.fich.dt == YSF_DT_VD2)) ? 1
                           : ((r.fich.fi == YSF_FI_TC) && (r.fich.dt == YSF_DT_VD2)) ? 2
                                                                                   : 0;
            }
        }
    }
    memset(&gw, 0, sizeof(gw));
    gw.last = ' ';
    int status = 0, vd2 = 0, ended = 0;
    for (int i = 1; (i <= frames + 1) && (i < 64); i++) {
        if (kind[i] == 1) {
            vd2++;
            status |= gw_frame(&fake_tx[192 + (i * YSF_FRAME_DIBITS)], false);
        } else if ((kind[i] == 2) && !ended) {
            check("the gateway: nothing done before the terminator", status == 0);
            ended = i;
            status = gw_frame(NULL, true);
        }
    }
    check_int("the gateway: every frame between the header and the terminator V/D mode 2", vd2, frames);
    check_int("the gateway: the terminator's FICH last", ended, frames + 1);
    check("the gateway at the terminator: connect to room 12345", (status == 1) && (strcmp(gw.command, "#12345") == 0));
    check("the next one taken", ysf_radio_send_dtmf(code));
    fake_key_fails = true;
    fake_tx_n = 0;
    check("not keyed: the task gives up", glue_data());
    check("finished unkeyed", !fake_fifo_finish_keyed);
    check("nothing put after the key failed", fake_tx_n == fake_tx_puts_before_key);
    check("not pending after: taken again", ysf_radio_send_dtmf(code));
}

// A DTMF command still pending when the receiver stops (the channel changed before the task sent it): dropped, so the
// next one is taken
static void dtmf_stop(void)
{
    static const uint8_t code[] = {1, 2, 0xFF};
    ysf_radio_start();
    check("taken", ysf_radio_send_dtmf(code));
    ysf_radio_stop();
    ysf_radio_start();
    check("started again: a new one taken", ysf_radio_send_dtmf(code));
}

// A room command sends the radio name as the sender: none without a callsign in it (an erased name reads as "")
static void dtmf_no_callsign(void)
{
    static const uint8_t code[] = {0x0F, 1, 2, 3, 4, 5, 0xFF};
    bool taken;

    ysf_radio_start();
    fake_radio_name = "";
    taken = ysf_radio_send_dtmf(code);
    check("the name empty: refused", !taken);
    if (taken) {
        glue_data(); // sent all the same: done, for the next one
    }
    fake_radio_name = "   -/.";
    taken = ysf_radio_send_dtmf(code);
    check("no letter or digit in the name: refused", !taken);
    if (taken) {
        glue_data();
    }
    fake_radio_name = "VE3OWN";
    check("a callsign: taken", ysf_radio_send_dtmf(code));
}

// The PTT through ysf_radio_transmit()
static void tx_ptt(void)
{
    ysf_radio_start();
    check("not transmitting", !ysf_radio_transmitting());
    ysf_radio_transmit(true);
    check("held: transmitting", ysf_radio_transmitting());
    check("transmitting: a DTMF command refused", !ysf_radio_send_dtmf((const uint8_t[]){1, 0xFF}));
    ysf_radio_transmit(false);
    check("released: not", !ysf_radio_transmitting());
}

// Smoke: the glue's transmission through the channel into the glue's receiver
static void loopback(void)
{
    ysf_call_t c;
    static uint8_t syms[TX_MAX];

    ysf_radio_start();
    glue_transmit(100);
    int n = fake_tx_n;
    memcpy(syms, fake_tx, (size_t)n);
    ysf_radio_stop();
    ysf_radio_start();
    channel_reset();
    channel_quiet(1600);
    channel_symbols_rrc(syms, n - YSF_FRAME_DIBITS); // all but the terminator
    glue_feed_audio();
    check("received: our call", call_now(&c) && (strcmp(c.src, "VE3OWN") == 0));
    glue_gone(60);
    memcpy(sent_dibits, syms, (size_t)n); // what was sent, for the core to read straight
    sent_n = n;
    check_voice("loopback", 0, 50, 15);
}

const scenario_t ysf_scenarios[] = {
    {"ysf_rx_call", rx_call},
    {"ysf_rx_late", rx_late},
    {"ysf_rx_late_caller", rx_late_caller},
    {"ysf_rx_timeout", rx_timeout},
    {"ysf_rx_other_dgid", rx_other_dgid},
    {"ysf_rx_muted", rx_muted},
    {"ysf_rx_playback_full", rx_playback_full},
    {"ysf_rx_noise", rx_noise},
    {"ysf_rx_stop_start", rx_stop_start},
    {"ysf_tx_call", tx_call},
    {"ysf_tx_partial", tx_partial},
    {"ysf_tx_lead", tx_lead},
    {"ysf_tx_key_fails", tx_key_fails},
    {"ysf_tx_dgid_range", tx_dgid_range},
    {"ysf_dtmf", dtmf},
    {"ysf_dtmf_stop", dtmf_stop},
    {"ysf_dtmf_no_callsign", dtmf_no_callsign},
    {"ysf_tx_ptt", tx_ptt},
    {"ysf_loopback", loopback},
    {NULL, NULL},
};
