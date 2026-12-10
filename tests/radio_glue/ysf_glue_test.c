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
#include "last_heard.h"
#include "ysf_core.h"
#include "ysf_gps.h"
#include "ysf_radio.h"

// ysf_radio.c's settings over the cable (no header has them)
extern volatile uint32_t ysf_tx_dev, ysf_tx_lead, ysf_tx_low_power, ysf_tx_stats[4];

#define ALL "**********"

/* ---- a call on the air, made with the core's transmitter ---- */

static uint8_t sent_dibits[60 * YSF_FRAME_DIBITS]; // what went on the air, for the core to read straight
static int sent_n;
static ysf_fich_t fich;
static int air_ft = 6; // the call's frames' FT: 7 when DT2 (FN 7) is sent too (#483)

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
    fich.ft = (uint8_t)air_ft;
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

// V/D mode 2 frames from FN first_fn on, FN 0 .. air_ft again and again, DT1 (FN 6) and DT2 (FN 7) the 20 octets of
// dt (NULL: none), the AMBE frames as air_vd2()'s
static void air_vd2_dt(const char *dst, const char *src, int first_fn, int count, const uint8_t *dt)
{
    uint8_t d[YSF_FRAME_DIBITS], dch[10], ambe[5][9];

    for (int k = 0; k < count; k++) {
        int fn = (first_fn + k) % (air_ft + 1);
        for (int j = 0; j < 5; j++, frame_k++) {
            for (int b = 0; b < 9; b++) {
                ambe[j][b] = (uint8_t)((31 * (frame_k + 1)) + (13 * b) + 1);
            }
        }
        fich.fn = (uint8_t)fn;
        ysf_vd2_dch_data(fn, dst, src, NULL, dt, dt ? dt + 10 : NULL, dch);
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
// dt (#483): the 20 octets of our position, FT 7 and FN 0 .. 7, DT1 in FN 6 and DT2 in FN 7; NULL: none, FT 6
static void check_tx_dt(const char *what, int lead, int frames, uint8_t dgid, int silent_from, const uint8_t *dt)
{
    char line[120];
    uint8_t ref[YSF_FRAME_DIBITS], dch[10], ambe[5][9];
    int cycle = dt ? 8 : 7;
    ysf_fich_t f = {.fi = YSF_FI_HC, .cs = 2, .cm = 0, .ft = (uint8_t)(cycle - 1), .dt = YSF_DT_VD2, .sc = dgid};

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
        f.fn = (uint8_t)(k % cycle);
        if (dt) {
            ysf_vd2_dch_data(k % cycle, ALL, "VE3OWN", YSF_RADIO_ID, dt, dt + 10, dch);
        } else {
            ysf_vd2_dch(k % 7, ALL, "VE3OWN", YSF_RADIO_ID, dch); // Rem4 and DT1 as DMR2YSF sends them (#319)
        }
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
                     k % cycle);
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

static void check_tx(const char *what, int lead, int frames, uint8_t dgid, int silent_from)
{
    check_tx_dt(what, lead, frames, dgid, silent_from, NULL);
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

/* ---- #483: the GPS position in the DT fields (ysf_gps.c), as ysf/facts.md lays it out ---- */

// ysf/facts.md's real captures: 40.5375 N 105.1198 W (40 32.25' N, 105 07.19' W) and 0,0 (a station without a fix)
static const uint8_t CAPTURE[20] = {0x1D, 0x22, 0x62, 0x5F, 0x29, 0x54, 0x30, 0x53, 0x52, 0x52,
                                    0x55, 0x71, 0x5F, 0x2F, 0x6C, 0x21, 0x52, 0x20, 0x03, 0xFA};
static const uint8_t CAPTURE_ZERO[20] = {0x7E, 0x22, 0x62, 0x5F, 0x29, 0x50, 0x30, 0x50, 0x50, 0x50,
                                         0x30, 0x76, 0x58, 0x1C, 0x6C, 0x20, 0x1C, 0x20, 0x03, 0xDF};
#define CAPTURE_LAT 4053750L   // 40 + 32.25 / 60
#define CAPTURE_LON -10511983L // 105 + 7.19 / 60, to the nearest 1/100000

// A position in hundredths of a minute, to the nearest (the format's resolution, facts.md: 0.01 minute)
static uint32_t hundredths(int32_t e5)
{
    int64_t a = (e5 < 0) ? -(int64_t)e5 : e5;

    return (uint32_t)((a * 6000 + 50000) / 100000);
}

// What a packet of that position decodes to: the hundredths back in 1/100000 degree, to the nearest
static int32_t from_hundredths(uint32_t h, bool negative)
{
    int32_t e5 = (int32_t)(((int64_t)h * 100000 + 3000) / 6000);

    return negative ? -e5 : e5;
}

// The packet facts.md's table gives for a position (the opaque octets 0, 3, 4 and 14 .. 17 as an FTM-100D's)
static void model_packet(int32_t lat_e5, int32_t lon_e5, uint8_t out[20])
{
    uint32_t lat = hundredths(lat_e5), lon = hundredths(lon_e5);
    unsigned lat_deg = lat / 6000, lat_min = (lat / 100) % 60, lat_frac = lat % 100;
    unsigned lon_deg = lon / 6000, lon_min = (lon / 100) % 60, lon_frac = lon % 100;
    uint8_t sum = 0;

    out[0] = 0x19;
    out[1] = 0x22;
    out[2] = 0x62;
    out[3] = 0x5F;
    out[4] = 0x29;
    out[5] = (uint8_t)(0x50 | (lat_deg / 10));
    out[6] = (uint8_t)(0x30 | (lat_deg % 10));
    out[7] = (uint8_t)(0x50 | (lat_min / 10));
    out[8] = (uint8_t)(((lat_e5 < 0) ? 0x30 : 0x50) | (lat_min % 10));
    out[9] = (uint8_t)((((lon_deg <= 9) || (lon_deg >= 100)) ? 0x50 : 0x30) | (lat_frac / 10));
    out[10] = (uint8_t)(((lon_e5 < 0) ? 0x50 : 0x30) | (lat_frac % 10));
    out[11] = (uint8_t)((lon_deg <= 9) ? 0x76 + lon_deg : (lon_deg <= 99) ? 0x26 + (lon_deg - 10)
                                                      : (lon_deg <= 109) ? 0x6C + (lon_deg - 100)
                                                                         : 0x26 + (lon_deg - 110));
    out[12] = (uint8_t)((lon_min <= 9) ? 0x58 + lon_min : 0x26 + (lon_min - 10));
    out[13] = (uint8_t)(0x1C + lon_frac);
    out[14] = 0x6C;
    out[15] = 0x20;
    out[16] = 0x1C;
    out[17] = 0x20;
    out[18] = 0x03;
    for (int i = 0; i < 19; i++) {
        sum = (uint8_t)(sum + out[i]);
    }
    out[19] = sum;
}

static void resum(uint8_t p[20])
{
    uint8_t sum = 0;

    for (int i = 0; i < 19; i++) {
        sum = (uint8_t)(sum + p[i]);
    }
    p[19] = sum;
}

// decoded from a buffer of exactly len octets (a read past it: the sanitizer's)
static bool decode_exact(const uint8_t *p, unsigned len, int32_t *lat, int32_t *lon)
{
    uint8_t *copy = malloc(len ? len : 1);
    bool ok;

    memcpy(copy, p, len);
    ok = ysf_gps_decode(copy, len, lat, lon);
    free(copy);
    return ok;
}

// The captures decode to their positions; the first one's position encodes to its octets 1 .. 13 (0 and 14 .. 17
// are the radio's own, facts.md), its end marker, and a sum of its own
static void gps_captures(void)
{
    int32_t lat = 1, lon = 1;
    uint8_t enc[YSF_GPS_DT_LEN];

    check("the capture decodes", decode_exact(CAPTURE, 20, &lat, &lon));
    check_int("the capture: latitude 40 32.25' N", lat, CAPTURE_LAT);
    check_int("the capture: longitude 105 07.19' W", lon, CAPTURE_LON);
    check("the 0,0 capture decodes", decode_exact(CAPTURE_ZERO, 20, &lat, &lon));
    check("the 0,0 capture: 0, 0", (lat == 0) && (lon == 0));
    check("the capture's position encodes", ysf_gps_encode(CAPTURE_LAT, CAPTURE_LON, enc));
    check("the capture's position: its octets 1 .. 13", memcmp(&enc[1], &CAPTURE[1], 13) == 0);
    uint8_t sum = 0;
    for (int i = 0; i < 19; i++) {
        sum = (uint8_t)(sum + enc[i]);
    }
    check("the capture's position: the end marker 03, then the sum of octets 0 .. 18", (enc[18] == 0x03) &&
                                                                                          (enc[19] == sum));
    check("0, 0 encodes", ysf_gps_encode(0, 0, enc));
    check("0, 0: the 0,0 capture's octets 1 .. 13", memcmp(&enc[1], &CAPTURE_ZERO[1], 13) == 0);
}

// Every longitude band's edges (0 - 9, 10 - 99, 100 - 109, 110 - 179: octet 11 shared by two bands, octet 9's group
// tells them apart), minutes 0, 9, 10 and 59, the four quadrants (N / S in octet 8, E / W in octet 10, E 3 and W 5):
// the encoder's packet facts.md's, and facts.md's packet decoded to the position
static void gps_layout(void)
{
    static const int lon_deg[] = {0, 9, 10, 99, 100, 109, 110, 179};
    static const int lat_deg[] = {0, 1, 45, 89};
    static const int minutes[] = {0, 999, 1000, 5999}; // hundredths
    char line[160];
    int wrong = 0, cases = 0;

    for (int q = 0; q < 4; q++) {
        for (size_t a = 0; a < sizeof(lat_deg) / sizeof(lat_deg[0]); a++) {
            for (size_t o = 0; o < sizeof(lon_deg) / sizeof(lon_deg[0]); o++) {
                for (size_t m = 0; m < sizeof(minutes) / sizeof(minutes[0]); m++) {
                    uint32_t hlat = (uint32_t)(lat_deg[a] * 6000 + minutes[(m + a) % 4]);
                    uint32_t hlon = (uint32_t)(lon_deg[o] * 6000 + minutes[m]);
                    int32_t lat_e5 = from_hundredths(hlat, q & 1), lon_e5 = from_hundredths(hlon, q & 2);
                    uint8_t want[20], enc[YSF_GPS_DT_LEN];
                    int32_t lat = 0, lon = 0;

                    if ((lat_e5 == 0) && (q & 1)) {
                        continue; // -0: the sign is lost before the encoder
                    }
                    if ((lon_e5 == 0) && (q & 2)) {
                        continue;
                    }
                    cases++;
                    model_packet(lat_e5, lon_e5, want);
                    bool ok = ysf_gps_encode(lat_e5, lon_e5, enc) && (memcmp(&enc[1], &want[1], 13) == 0) &&
                              (enc[18] == 0x03);
                    ok = ok && decode_exact(want, 20, &lat, &lon) && (lat == lat_e5) && (lon == lon_e5);
                    if (!ok && (wrong++ < 5)) {
                        snprintf(line, sizeof(line), "%ld %ld: encoded as facts.md lays it out, its packet decoded "
                                 "back (%ld %ld)", (long)lat_e5, (long)lon_e5, (long)lat, (long)lon);
                        check(line, false);
                    }
                }
            }
        }
    }
    check("every band's edges in every quadrant as facts.md lays them out", wrong == 0);
    check("the cases all run", cases > 400);
}

// Positions all over the earth: the encoder's packet facts.md's, decoded back to the nearest hundredth of a minute
static void gps_round_trip(void)
{
    uint32_t seed = 483;
    char line[160];
    int wrong = 0;

    for (int i = 0; i < 20000; i++) {
        seed = seed * 1103515245u + 12345u;
        int32_t lat_e5 = (int32_t)((seed >> 4) % 17999983u) - 8999991;
        seed = seed * 1103515245u + 12345u;
        int32_t lon_e5 = (int32_t)((seed >> 3) % 35999983u) - 17999991;
        uint8_t want[20], enc[YSF_GPS_DT_LEN];
        int32_t lat = 0, lon = 0;

        model_packet(lat_e5, lon_e5, want);
        bool ok = ysf_gps_encode(lat_e5, lon_e5, enc) && (memcmp(&enc[1], &want[1], 13) == 0) &&
                  ysf_gps_decode(enc, sizeof(enc), &lat, &lon) &&
                  (lat == from_hundredths(hundredths(lat_e5), lat_e5 < 0)) &&
                  (lon == from_hundredths(hundredths(lon_e5), lon_e5 < 0)) && (labs((long)(lat - lat_e5)) <= 9) &&
                  (labs((long)(lon - lon_e5)) <= 9);
        if (!ok && (wrong++ < 5)) {
            snprintf(line, sizeof(line), "%ld %ld: decoded back as %ld %ld", (long)lat_e5, (long)lon_e5, (long)lat,
                     (long)lon);
            check(line, false);
        }
    }
    check("20000 positions: decoded back to within half a hundredth of a minute", wrong == 0);
}

// The ends: 90 and 180 degrees are not in the format (facts.md: latitude up to 89, longitude up to 179), nor what
// rounds to them; 89 59.99' and 179 59.99' are
static void gps_limits(void)
{
    uint8_t enc[YSF_GPS_DT_LEN], want[20];
    int32_t lat = 0, lon = 0;

    check("90 N refused", !ysf_gps_encode(9000000, 0, enc));
    check("90 S refused", !ysf_gps_encode(-9000000, 0, enc));
    check("180 E refused", !ysf_gps_encode(0, 18000000, enc));
    check("180 W refused", !ysf_gps_encode(0, -18000000, enc));
    check("the largest numbers refused", !ysf_gps_encode(INT32_MAX, INT32_MAX, enc) &&
                                             !ysf_gps_encode(INT32_MIN, INT32_MIN, enc));
    check("89.99992 N (90 00.00' to the hundredth) refused", !ysf_gps_encode(8999992, 0, enc));
    check("179.99992 W (180 00.00') refused", !ysf_gps_encode(0, -17999992, enc));
    check("89.99991 N 179.99991 W taken", ysf_gps_encode(8999991, -17999991, enc));
    model_packet(8999991, -17999991, want);
    check("89 59.99' N 179 59.99' W: as facts.md lays it out", memcmp(&enc[1], &want[1], 13) == 0);
    check("89 59.99' N 179 59.99' W decoded", ysf_gps_decode(enc, sizeof(enc), &lat, &lon) &&
                                                   (lat == from_hundredths(539999, false)) &&
                                                   (lon == from_hundredths(1079999, true)));
    check("89 59.99' S 179 59.99' E taken", ysf_gps_encode(-8999991, 17999991, enc) &&
                                                 ysf_gps_decode(enc, sizeof(enc), &lat, &lon) &&
                                                 (lat == from_hundredths(539999, true)) &&
                                                 (lon == from_hundredths(1079999, false)));
}

// What is not a position packet, refused; the long signature (47 64) taken; every octet's every bit flipped and every
// cut of the capture: refused, or a position within the ends (never read past the octets given)
static void gps_refused(void)
{
    uint8_t p[20];
    int32_t lat = 7, lon = 7;

#define BAD(what, octet, value)                                                                                        \
    do {                                                                                                               \
        memcpy(p, CAPTURE, 20);                                                                                        \
        p[octet] = (value);                                                                                            \
        resum(p);                                                                                                      \
        check(what, !decode_exact(p, 20, &lat, &lon));                                                                 \
    } while (0)

    memcpy(p, CAPTURE, 20);
    p[19] ^= 0x01;
    check("a wrong sum refused", !decode_exact(p, 20, &lat, &lon));
    memcpy(p, CAPTURE, 20);
    p[18] = 0x04;
    resum(p);
    check("no end marker refused", !decode_exact(p, 20, &lat, &lon));
    BAD("another signature (22 61, an FTM-400D's DT1 without a position) refused", 2, 0x61);
    BAD("latitude tens not 3_ or 5_ refused", 5, 0x44);
    BAD("latitude degrees 90 refused", 5, 0x59);
    BAD("latitude degrees with a digit over 9 refused", 6, 0x3A);
    BAD("latitude minutes 60 refused", 7, 0x56);
    BAD("latitude minutes with a digit over 9 refused", 8, 0x5A);
    BAD("latitude hundredths with a digit over 9 refused", 10, 0x5B);
    BAD("longitude degrees below every band refused", 11, 0x25);
    BAD("longitude degrees above every band refused", 11, 0x80);
    BAD("longitude minutes below their range refused", 12, 0x25);
    BAD("longitude minutes above their range refused", 12, 0x62);
    BAD("longitude hundredths below their range refused", 13, 0x1B);
    BAD("longitude hundredths above their range refused", 13, 0x80);
    check("fewer than 14 octets refused", !decode_exact(CAPTURE, 13, &lat, &lon));
    check("no packet refused", !ysf_gps_decode(NULL, 20, &lat, &lon));
    check("refused: the position untouched", (lat == 7) && (lon == 7));
    memcpy(p, CAPTURE, 20);
    p[1] = 0x47;
    p[2] = 0x64;
    resum(p);
    check("the long signature (47 64) taken", decode_exact(p, 20, &lat, &lon) && (lat == CAPTURE_LAT) &&
                                                   (lon == CAPTURE_LON));

    int past = 0;
    for (int i = 0; i < 20 * 8; i++) {
        memcpy(p, CAPTURE, 20);
        p[i / 8] ^= (uint8_t)(1u << (i % 8));
        if (decode_exact(p, 20, &lat, &lon)) {
            past += (labs((long)lat) >= 9000000) || (labs((long)lon) >= 18000000);
        }
    }
    for (unsigned n = 0; n < 20; n++) {
        if (decode_exact(CAPTURE, n, &lat, &lon)) {
            past += (labs((long)lat) >= 9000000) || (labs((long)lon) >= 18000000);
        }
    }
    check_int("a bit flipped or the packet cut: no position past a pole or the date line", past, 0);
#undef BAD
}

// A call's packet put together: DN's DT1 (FN 6) and DT2 (FN 7, FT 7); V/D mode 1's DT1 .. DTn (FN 3 .. FT, 20 octets
// each, decoded at FN == FT)
static void gps_reassembly(void)
{
    int32_t lat = 0, lon = 0;
    uint8_t bad[20], vd1[20];

    ysf_gps_reset();
    check("DN: DT1 alone, no position", !ysf_gps_add_vd2(6, 7, CAPTURE, &lat, &lon));
    check("DN: DT2 after it, the position", ysf_gps_add_vd2(7, 7, CAPTURE + 10, &lat, &lon) &&
                                                (lat == CAPTURE_LAT) && (lon == CAPTURE_LON));
    check("DN: DT2 again without a DT1, none", !ysf_gps_add_vd2(7, 7, CAPTURE + 10, &lat, &lon));
    ysf_gps_add_vd2(6, 7, CAPTURE, &lat, &lon);
    check("DN: the frame after DT1 not FN 7 (FT 6), none", !ysf_gps_add_vd2(7, 6, CAPTURE + 10, &lat, &lon));
    ysf_gps_add_vd2(6, 7, CAPTURE, &lat, &lon);
    ysf_gps_reset();
    check("DN: a new call between DT1 and DT2, none", !ysf_gps_add_vd2(7, 7, CAPTURE + 10, &lat, &lon));
    memcpy(bad, CAPTURE, 20);
    bad[15] ^= 0x10;
    ysf_gps_add_vd2(6, 7, bad, &lat, &lon);
    check("DN: DT2 damaged, none", !ysf_gps_add_vd2(7, 7, bad + 10, &lat, &lon));

    ysf_gps_reset();
    lat = lon = 0;
    check("V/D mode 1: FT 3, the packet in FN 3", ysf_gps_add_vd1(3, 3, CAPTURE, &lat, &lon) &&
                                                      (lat == CAPTURE_LAT) && (lon == CAPTURE_LON));
    memset(vd1, 0x20, sizeof(vd1));
    ysf_gps_reset();
    lat = lon = 0;
    check("V/D mode 1: FT 4, FN 3 not yet", !ysf_gps_add_vd1(3, 4, CAPTURE, &lat, &lon));
    check("V/D mode 1: FT 4, at FN 4", ysf_gps_add_vd1(4, 4, vd1, &lat, &lon) && (lat == CAPTURE_LAT) &&
                                           (lon == CAPTURE_LON));
    check("V/D mode 1: FN 2 refused", !ysf_gps_add_vd1(2, 2, CAPTURE, &lat, &lon));
    check("V/D mode 1: FN past FT refused", !ysf_gps_add_vd1(5, 4, CAPTURE, &lat, &lon));
    check("V/D mode 1: FT 8 refused", !ysf_gps_add_vd1(8, 8, CAPTURE, &lat, &lon));
}

/* ---- a YSF call with GPS data: its position shown and in last heard; ours in our calls ---- */

static bool heard_at(const char *callsign, last_heard_entry_t *e)
{
    int at = last_heard_find(0, LAST_HEARD_TS_YSF, callsign);

    return (at >= 0) && last_heard_get(at, e);
}

// A DN call with GPS data (FT 7, the capture's packet in DT1 / DT2): no position until FN 7, then the capture's,
// in last heard with the caller; kept after the call ends; the next call starts without it
static void rx_gps(void)
{
    ysf_call_t c;
    last_heard_entry_t e;

    ysf_radio_start();
    channel_quiet(1600);
    air_ft = 7;
    air_header(ALL, "VE3GPS", 0, YSF_DT_VD2, true);
    air_vd2_dt(ALL, "VE3GPS", 0, 7, CAPTURE); // FN 0 .. 6
    glue_feed_audio();
    check("FN 0 .. 6: in the call, from VE3GPS", call_now(&c) && (strcmp(c.src, "VE3GPS") == 0));
    check("DT1 alone: no position yet", !c.has_location);
    air_vd2_dt(ALL, "VE3GPS", 7, 1, CAPTURE); // FN 7
    air_vd2_dt(ALL, "VE3GPS", 0, 1, CAPTURE);
    glue_feed_audio();
    check("DT2: the position", call_now(&c) && c.has_location);
    check_int("the call's latitude: 40 32.25' N", c.latitude_e5, CAPTURE_LAT);
    check_int("the call's longitude: 105 07.19' W", c.longitude_e5, CAPTURE_LON);
    check("last heard: VE3GPS with the position", heard_at("VE3GPS", &e) && e.has_location &&
                                                      (e.latitude_e5 == CAPTURE_LAT) &&
                                                      (e.longitude_e5 == CAPTURE_LON));
    air_tc(ALL, "VE3GPS");
    glue_feed_audio();
    glue_gone(60);
    check("the call over: its position kept", !call_now(&c) && c.has_location && (c.latitude_e5 == CAPTURE_LAT));
    check_voice("a call with GPS data", 0, 45, 0); // 9 frames of 5

    air_ft = 6;
    channel_quiet(1600);
    air_header(ALL, "VE3TWO", 0, YSF_DT_VD2, true);
    air_vd2(ALL, "VE3TWO", 0, 3);
    glue_feed_audio();
    check("the next call: no position of the last one", call_now(&c) && (strcmp(c.src, "VE3TWO") == 0) &&
                                                             !c.has_location);
}

// No position from: the 0,0 capture (a station without a fix), a packet with a wrong sum, a call of FT 6 (DT1 only),
// one joined at FN 7 (its DT1 missed)
static void rx_gps_none(void)
{
    static const struct {
        const char *what;
        int ft, first_fn, frames;
        bool zero, damaged;
    } CALLS[] = {
        {"the 0,0 capture", 7, 0, 10, true, false},
        {"a wrong sum", 7, 0, 10, false, true},
        {"FT 6: DT1 only", 6, 0, 10, false, false},
        {"joined at FN 7", 7, 7, 6, false, false},
    };
    uint8_t dt[20];
    char line[120];

    ysf_radio_start();
    for (size_t i = 0; i < sizeof(CALLS) / sizeof(CALLS[0]); i++) {
        ysf_call_t c;
        last_heard_entry_t e;

        memcpy(dt, CALLS[i].zero ? CAPTURE_ZERO : CAPTURE, 20);
        if (CALLS[i].damaged) {
            dt[19] ^= 0x01;
        }
        air_ft = CALLS[i].ft;
        channel_quiet(1600);
        air_header(ALL, "VE3NOP", 0, YSF_DT_VD2, CALLS[i].first_fn == 0);
        if (CALLS[i].first_fn != 0) {
            fich.fi = YSF_FI_CC;
        }
        air_vd2_dt(ALL, "VE3NOP", CALLS[i].first_fn, CALLS[i].frames, dt);
        glue_feed_audio();
        snprintf(line, sizeof(line), "%s: in the call, no position", CALLS[i].what);
        check(line, call_now(&c) && !c.has_location);
        snprintf(line, sizeof(line), "%s: last heard without a position", CALLS[i].what);
        check(line, !heard_at("VE3NOP", &e) || !e.has_location);
        air_tc(ALL, "VE3NOP");
        glue_feed_audio();
        glue_gone(400);
    }
    air_ft = 6;
}

// Joined at FN 6: the position (FN 6, 7) before the caller (FN 1); in last heard once the caller is known
static void rx_gps_late(void)
{
    ysf_call_t c;
    last_heard_entry_t e;

    ysf_radio_start();
    channel_quiet(1600);
    air_ft = 7;
    air_header(ALL, "VE3LAT", 0, YSF_DT_VD2, false);
    fich.fi = YSF_FI_CC;
    air_vd2_dt(ALL, "VE3LAT", 6, 3, CAPTURE); // FN 6, 7, 0
    glue_feed_audio();
    check("FN 6, 7: the position, the caller not known yet", call_now(&c) && c.has_location && (c.src[0] == '\0') &&
                                                                 (c.latitude_e5 == CAPTURE_LAT));
    air_vd2_dt(ALL, "VE3LAT", 1, 2, CAPTURE); // FN 1, 2
    glue_feed_audio();
    check("FN 1: the caller", call_now(&c) && (strcmp(c.src, "VE3LAT") == 0));
    check("last heard: the caller with the position heard before it",
          heard_at("VE3LAT", &e) && e.has_location && (e.latitude_e5 == CAPTURE_LAT) &&
              (e.longitude_e5 == CAPTURE_LON));
    air_ft = 6;
}

// The dibits' FN 6 and 7 DCHs of a transmission, as the core reads them: the 20 octets of the position it carries
static bool tx_dt(uint8_t out[20])
{
    static ysf_rx r;
    bool dt1 = false, dt2 = false;

    ysf_rx_init(&r);
    for (int i = 0; i < fake_tx_n; i++) {
        if ((ysf_rx_dibit(&r, fake_tx[i]) == YSF_RX_FRAME) && (r.fich.fi == YSF_FI_CC) && r.dch_ok[0]) {
            if (r.fich.fn == 6) {
                memcpy(out, r.dch[0], 10);
                dt1 = true;
            } else if ((r.fich.fn == 7) && dt1) {
                memcpy(out + 10, r.dch[0], 10);
                dt2 = true;
            }
        }
    }
    return dt2;
}

// ysf_radio_set_gps(true) with our position known (position_own()): FT 7, FN 0 .. 7, DT1 / DT2 the position as
// facts.md lays it out, read at each transmission; through the channel our receiver shows it
static void tx_gps(void)
{
    uint8_t want[20], got[20];
    ysf_call_t c;
    static uint8_t syms[TX_MAX];

    ysf_radio_start();
    ysf_radio_set_gps(true);
    fake_own_position = true;
    fake_own_lat = -3386880; // 33 52.13' S
    fake_own_lon = 15120930; // 151 12.56' E
    glue_transmit(200);
    model_packet(fake_own_lat, fake_own_lon, want);
    uint8_t enc[YSF_GPS_DT_LEN];
    check("our position encodes", ysf_gps_encode(fake_own_lat, fake_own_lon, enc));
    check_tx_dt("a call with our position", 192, 20, 0, 1 << 30, enc);
    check("read back: DT1 / DT2 our position as facts.md lays it out",
          tx_dt(got) && (memcmp(&got[1], &want[1], 13) == 0) && (got[18] == 0x03));
    int n = fake_tx_n;
    memcpy(syms, fake_tx, (size_t)n);

    fake_own_lat = 4053750; // moved: the next transmission carries where we are then
    fake_own_lon = -10511983;
    fake_tx_n = 0;
    glue_transmit(100);
    model_packet(fake_own_lat, fake_own_lon, want);
    check("the next call: our new position", tx_dt(got) && (memcmp(&got[1], &want[1], 13) == 0));

    ysf_radio_stop();
    ysf_radio_start();
    channel_reset();
    channel_quiet(1600);
    channel_symbols_rrc(syms, n);
    glue_feed_audio();
    glue_gone(60);
    ysf_radio_call(&c);
    check("through the channel: our call with our position",
          (strcmp(c.src, "VE3OWN") == 0) && c.has_location &&
              (c.latitude_e5 == from_hundredths(hundredths(-3386880), true)) &&
              (c.longitude_e5 == from_hundredths(hundredths(15120930), false)));
}

// No position in our calls (FT 6, as before #483): the option off, our position not known, 0,0 (no fix), or one the
// format cannot carry
static void tx_gps_off(void)
{
    ysf_radio_start();
    fake_own_position = true;
    fake_own_lat = 4053750;
    fake_own_lon = -10511983;
    ysf_radio_set_gps(false);
    glue_transmit(10);
    check_tx("the option off", 192, 1, 0, 1 << 30);
    ysf_radio_set_gps(true);
    fake_own_position = false;
    fake_tx_n = 0;
    glue_transmit(10);
    check_tx("our position not known", 192, 1, 0, 1 << 30);
    fake_own_position = true;
    fake_own_lat = fake_own_lon = 0;
    fake_tx_n = 0;
    glue_transmit(10);
    check_tx("our position 0,0", 192, 1, 0, 1 << 30);
    fake_own_lat = 9000000;
    fake_tx_n = 0;
    glue_transmit(10);
    check_tx("90 N", 192, 1, 0, 1 << 30);
}

// A position beacon (ysf_radio_send_gps_position()): its refusals; busy until the task sent the lead, the header, FN
// 0 .. 7 twice in silence with the position in FN 6 / 7 and the terminator, then ok; not ok when not keyed or the PTT
// was held first; dropped when the receiver stops
static void gps_beacon(void)
{
    static const uint8_t code[] = {1, 2, 0xFF};
    static const uint8_t silence[5][9] = {{0}};
    uint8_t enc[YSF_GPS_DT_LEN], ref[YSF_FRAME_DIBITS], dch[10];

    check("not receiving: refused", !ysf_radio_send_gps_position(CAPTURE_LAT, CAPTURE_LON));
    ysf_radio_start();
    ysf_radio_transmit(true);
    check("transmitting: refused", !ysf_radio_send_gps_position(CAPTURE_LAT, CAPTURE_LON));
    ysf_radio_transmit(false);
    fake_radio_name = "";
    check("no callsign in the radio name: refused", !ysf_radio_send_gps_position(CAPTURE_LAT, CAPTURE_LON));
    fake_radio_name = "VE3OWN";
    check("0,0: refused", !ysf_radio_send_gps_position(0, 0));
    check("90 N: refused", !ysf_radio_send_gps_position(9000000, 0));
    check("nothing pending: not busy", !ysf_radio_gps_busy());
    check("taken", ysf_radio_send_gps_position(CAPTURE_LAT, CAPTURE_LON));
    check("pending: busy, not ok yet", ysf_radio_gps_busy() && !ysf_radio_gps_ok());
    check("one pending: another refused", !ysf_radio_send_gps_position(100000, 100000));
    check("one pending: a DTMF command refused", !ysf_radio_send_dtmf(code));
    check("sent by the task", glue_data());
    check("sent: not busy, ok", !ysf_radio_gps_busy() && ysf_radio_gps_ok());
    check("finished keyed", fake_fifo_finish_keyed);
    check_int("the FIFO never overfilled", fake_fifo_overflows, 0);
    check_int("the lead, the header, 16 frames, the terminator", fake_tx_n, 192 + (18 * YSF_FRAME_DIBITS));
    ysf_gps_encode(CAPTURE_LAT, CAPTURE_LON, enc);
    check("the position as the capture's octets 1 .. 13", memcmp(&enc[1], &CAPTURE[1], 13) == 0);
    ysf_fich_t f = {.fi = YSF_FI_HC, .cs = 2, .cm = 0, .ft = 7, .dt = YSF_DT_VD2, .sc = 0};
    ysf_tx_hc_tc(&f, YSF_FI_HC, ALL, "VE3OWN", ref);
    check("the header, FT 7", memcmp(&fake_tx[192], ref, YSF_FRAME_DIBITS) == 0);
    bool same = true;
    for (int k = 0; k < 16; k++) {
        f.fn = (uint8_t)(k % 8);
        ysf_vd2_dch_data(k % 8, ALL, "VE3OWN", YSF_RADIO_ID, (k % 8 == 6) ? enc : NULL, (k % 8 == 7) ? enc + 10 : NULL,
                         dch);
        ysf_tx_vd2(&f, dch, silence, ref);
        same &= memcmp(&fake_tx[192 + ((k + 1) * YSF_FRAME_DIBITS)], ref, YSF_FRAME_DIBITS) == 0;
    }
    check("FN 0 .. 7 twice, silence, the position in FN 6 / 7", same);
    ysf_tx_hc_tc(&f, YSF_FI_TC, ALL, "VE3OWN", ref);
    check("the terminator last", memcmp(&fake_tx[192 + (17 * YSF_FRAME_DIBITS)], ref, YSF_FRAME_DIBITS) == 0);
    uint8_t got[20];
    check("read back: the position packet", tx_dt(got) && (memcmp(got, enc, 20) == 0));

    check("the next one taken", ysf_radio_send_gps_position(CAPTURE_LAT, CAPTURE_LON));
    fake_key_fails = true;
    fake_tx_n = 0;
    check("not keyed: the task gives up", glue_data());
    fake_key_fails = false;
    check("not keyed: not busy, not ok", !ysf_radio_gps_busy() && !ysf_radio_gps_ok());

    check("taken again", ysf_radio_send_gps_position(CAPTURE_LAT, CAPTURE_LON));
    afrx_ptt(true); // the operator's PTT before the task sends it
    fake_tx_n = 0;
    check("the PTT held: the task runs", glue_data());
    afrx_ptt(false);
    check("the PTT held: nothing put, not busy, not ok", (fake_tx_n == 0) && !ysf_radio_gps_busy() &&
                                                             !ysf_radio_gps_ok());

    check("taken before a stop", ysf_radio_send_gps_position(CAPTURE_LAT, CAPTURE_LON));
    ysf_radio_stop();
    check("stopped: dropped, not busy", !ysf_radio_gps_busy());
    ysf_radio_start();
    check("started again: a new one taken", ysf_radio_send_gps_position(CAPTURE_LAT, CAPTURE_LON));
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
    {"ysf_gps_captures", gps_captures},
    {"ysf_gps_layout", gps_layout},
    {"ysf_gps_round_trip", gps_round_trip},
    {"ysf_gps_limits", gps_limits},
    {"ysf_gps_refused", gps_refused},
    {"ysf_gps_reassembly", gps_reassembly},
    {"ysf_rx_gps", rx_gps},
    {"ysf_rx_gps_none", rx_gps_none},
    {"ysf_rx_gps_late", rx_gps_late},
    {"ysf_tx_gps", tx_gps},
    {"ysf_tx_gps_off", tx_gps_off},
    {"ysf_gps_beacon", gps_beacon},
    {NULL, NULL},
};
