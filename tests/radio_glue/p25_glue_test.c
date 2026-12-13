// src/services/p25_radio.c, the P25 Phase 1 receiver's glue (its header comment and p25_radio.h). Receive: data units
// made with p25-core's own transmitter (p25_tx_hdu / _ldu / _tdu / _tdulc; TSDUs from TSBKs coded here as
// p25/c/test/p25_frame_test.c does) shaped as C4FM (glue.h) into the firmware's demodulator (p25_demod.c); checked:
// the call shown (talk group, caller, unit to unit, encrypted), every IMBE frame to the decoder in order as sent, the
// end on a TDU / TDULC or 400 ms without an LDU, the channel's NAC; trunk following (a control channel's grants by the
// DMR filter, lockouts and encryption; the voice channel, back to the control channel). Transmit: the FIFO's dibits
// read back with p25-core's receiver (HDU, LDU1 / LDU2 in turn with the encoder's frames in order, an LDU2 last, a TDU).
#include "glue.h"

#include <math.h>

#include "codeplug.h"
#include "dmr_compat.h"
#include "imbe.h"
#include "last_heard.h"
#include "modem.h"
#include "p25_fec.h"
#include "p25_frame.h"
#include "p25_phy.h"
#include "p25_radio.h"
#include "radio.h"
#include "radio_hooks.h"
#include "settings.h"

// p25_radio.c's settings over the cable (p25_radio.h has p25_tx_source and p25_tx_stats)
extern volatile uint32_t p25_tx_lead, p25_tx_rf_after, p25_tx_low_power, p25_tx_fn0;

#define NAC     0x293   // CODEPLUG_P25_NAC_DEFAULT
#define CONTROL 45112500 // the control channel, 451.125 MHz (10 Hz)
#define VOICE   45125000 // channel 1-100 of the band plan below: 450 MHz + 100 x 12.5 kHz
#define OUR_ID  3021234  // the radio's DMR ID (the codeplug's: 8 digits, above 24 bits; fake_dmr_id)

/* ---- the layers below p25_radio.c (the others: fakes.c) ---- */

settings_t settings;

static uint32_t fake_dmr_id = OUR_ID + (1u << 24);
uint32_t codeplug_get_dmr_id(void) { return fake_dmr_id; }

// codeplug.c's bands (RADIO_HARDWARE_FREQUENCY_BANDS), 10 Hz
bool codeplug_frequency_is_valid(uint32_t f)
{
    return ((f >= 10800000) && (f <= 13699750)) || ((f >= 13700000) && (f <= 18000000)) ||
           ((f >= 20000000) && (f <= 27997500)) || ((f >= 28000000) && (f <= 52000000));
}

// the channel's RX group list 1: contacts 1 (group 300), 2 (private 400), 3 (group 70000: not 16 bits), 4 (group 0)
static uint8_t fake_rx_group_list;
bool radio_get_channel(codeplug_channel_t *channel)
{
    memset(channel, 0, sizeof(*channel));
    channel->rx_group_list = fake_rx_group_list;
    return true;
}
bool codeplug_get_rx_group(int number, codeplug_rx_group_t *group)
{
    memset(group, 0, sizeof(*group));
    if (number != 1) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        group->contacts[i] = (uint16_t)(i + 1);
    }
    group->contact_count = 4;
    return true;
}
bool codeplug_get_contact(int index, codeplug_contact_t *contact)
{
    static const struct {
        uint32_t id;
        uint8_t type;
    } contacts[] = {{300, CODEPLUG_CALL_GROUP}, {400, CODEPLUG_CALL_PRIVATE}, {70000, CODEPLUG_CALL_GROUP},
                    {0, CODEPLUG_CALL_GROUP}};
    if ((index < 1) || (index > 4)) {
        return false;
    }
    memset(contact, 0, sizeof(*contact));
    contact->id = contacts[index - 1].id;
    contact->call_type = contacts[index - 1].type;
    contact->index = index;
    return true;
}

static uint16_t fake_locked_tg;
bool p25_lockouts_has(uint16_t tg) { return (tg != 0) && (tg == fake_locked_tg); }

// radio.c: the channel's frequency, trunk following allowed (a P25 control channel, not scanning), the retune to
// follow (radio.c tunes, then p25_radio_rx_retuned())
static uint32_t fake_rx_freq = CONTROL;
static bool fake_follow_allowed;
static bool fake_follow_refused;
static uint32_t follows[16]; // the retunes accepted
static int follows_n;
static uint32_t asked[16];   // every one asked, accepted or not
static int asked_n;
static int eco_activity;
uint32_t radio_rx_frequency(void) { return fake_rx_freq; }
bool radio_p25_follow_allowed(void) { return fake_follow_allowed; }
// (radio.c tunes in its task, then calls p25_radio_rx_retuned(); here at once)
bool radio_p25_follow_frequency(uint32_t frequency)
{
    if (asked_n < 16) {
        asked[asked_n++] = frequency;
    }
    if (fake_follow_refused || !codeplug_frequency_is_valid(frequency)) {
        return false;
    }
    if (follows_n < 16) {
        follows[follows_n++] = frequency;
    }
    p25_radio_rx_retuned();
    return true;
}
void radio_eco_activity(void) { eco_activity++; }

/* the IMBE decoder: keeps the frames, writes a frame of them (never 0); the kind it returns */
static uint8_t dec_frames[VOX_MAX][18];
static int dec_n, dec_inits;
static int fake_dec_kind = 'V';
void imbe_dec_init(imbe_decoder *d)
{
    (void)d;
    dec_inits++;
}
int imbe_dec_frame(imbe_decoder *d, const uint8_t in18[18], int16_t out[IMBE_N])
{
    (void)d;
    fake_decoded_in_place += fake_is_play_frame(out);
    if (dec_n < VOX_MAX) {
        memcpy(dec_frames[dec_n++], in18, 18);
    }
    for (int i = 0; i < IMBE_N; i++) {
        out[i] = (int16_t)(in18[i % 18] | 1);
    }
    return fake_dec_kind;
}

/* the IMBE encoder: the parameters of a frame from its samples 0 and 80, IMBE_ENC_DELAY frames late as the real one
   (nothing for the first); each input's peak and zero crossings kept */
#define ENC_MAX 512
static int enc_inits, enc_calls;
static int16_t enc_prev[2];
static int enc_peak[ENC_MAX], enc_cross[ENC_MAX];
static int16_t enc_in[10][IMBE_N]; // the first 10 inputs

static void u_of(int a, int b, uint8_t u[88])
{
    uint32_t h = ((uint32_t)(uint16_t)a * 2654435761u) ^ ((uint32_t)(uint16_t)b * 40503u) ^ 0x5A5A5A5Au;
    for (int i = 0; i < 88; i++) {
        u[i] = (i < 16) ? (uint8_t)((a >> i) & 1)
             : (i < 32) ? (uint8_t)((b >> (i - 16)) & 1)
                        : (uint8_t)((h >> (i % 32)) & 1);
    }
}

static void frame_of(int a, int b, uint8_t out[18])
{
    uint8_t u[88];
    u_of(a, b, u);
    imbe_encode_frame(u, out);
}

void imbe_enc_init(imbe_encoder *e)
{
    (void)e;
    enc_inits++;
    enc_calls = 0;
}
int imbe_enc_frame(imbe_encoder *e, const int16_t in[IMBE_N], uint8_t u88[88])
{
    (void)e;
    int peak = 0, cross = 0;
    for (int i = 0; i < IMBE_N; i++) {
        int v = (in[i] < 0) ? -in[i] : in[i];
        peak = (v > peak) ? v : peak;
        cross += (i > 0) && ((in[i] < 0) != (in[i - 1] < 0));
    }
    int n = enc_calls++;
    if (n < 10) {
        memcpy(enc_in[n], in, sizeof(enc_in[n]));
    }
    if (n < ENC_MAX) {
        enc_peak[n] = peak;
        enc_cross[n] = cross;
    }
    int16_t a = enc_prev[0], b = enc_prev[1];
    enc_prev[0] = in[0];
    enc_prev[1] = in[80];
    if (n < IMBE_ENC_DELAY) {
        return 0;
    }
    u_of(a, b, u88);
    return 1;
}

// p25_phy.c's test frames: frame n's parameters
static void test_u(uint32_t n, uint8_t u[88])
{
    for (int i = 0; i < 88; i++) {
        u[i] = (uint8_t)(((n >> (i % 24)) ^ (i / 24)) & 1);
    }
}
void p25_phy_tx_frame(uint32_t n, uint8_t u88[88]) { test_u(n, u88); }

/* ---- data units on the air, made with p25-core's transmitter ---- */

static uint8_t sent_dibits[40000]; // what went on the air
static int sent_n;
static uint8_t sent_imbe[VOX_MAX][18]; // the IMBE frames sent, in order
static int sent_imbe_n;

static void air(const uint8_t *d, int n)
{
    channel_symbols_rrc(d, n);
    if (sent_n + n <= (int)sizeof(sent_dibits)) {
        memcpy(&sent_dibits[sent_n], d, (size_t)n);
        sent_n += n;
    }
}

static p25_es es_of(uint8_t algid)
{
    p25_es es;
    memset(&es, 0, sizeof(es));
    es.algid = algid;
    es.kid = (algid == P25_ALGID_CLEAR) ? 0 : 1;
    return es;
}

static p25_lc lc_group(uint16_t tg, uint32_t src)
{
    p25_lc lc;
    memset(&lc, 0, sizeof(lc));
    lc.lco = 0x00;
    lc.tgid = tg;
    lc.src = src;
    p25_lc_pack(&lc);
    return lc;
}

static void air_hdu(uint16_t nac, uint16_t tg, uint8_t algid)
{
    uint8_t d[P25_FRAME_MAX];
    p25_es es = es_of(algid);
    air(d, p25_tx_hdu(d, nac, &es, 0, tg, 2));
}

static int ldu_k; // LDUs made so far: LDU1, LDU2 in turn

// the next LDU with 9 new IMBE frames
static void make_ldu(uint8_t *d, int *n, uint16_t nac, const p25_lc *lc, uint8_t algid)
{
    uint8_t imbe[9][18], lsd[2] = {0, 0};
    p25_es es = es_of(algid);
    for (int j = 0; j < 9; j++) {
        int k = sent_imbe_n + j;
        frame_of(1000 + k, 7 * k + 3, imbe[j]);
    }
    *n = p25_tx_ldu(d, nac, (ldu_k & 1) ? P25_DUID_LDU2 : P25_DUID_LDU1, (const uint8_t(*)[18])imbe, lc, &es, lsd, 2);
    for (int j = 0; j < 9; j++) {
        if (sent_imbe_n < VOX_MAX) {
            memcpy(sent_imbe[sent_imbe_n++], imbe[j], 18);
        }
    }
    ldu_k++;
}

static void air_ldus(uint16_t nac, const p25_lc *lc, uint8_t algid, int count)
{
    uint8_t d[P25_FRAME_MAX];
    int n;
    for (int i = 0; i < count; i++) {
        make_ldu(d, &n, nac, lc, algid);
        air(d, n);
    }
}

static void air_tdu(uint16_t nac)
{
    uint8_t d[P25_FRAME_MAX];
    air(d, p25_tx_tdu(d, nac, 2));
}

// a group call: an HDU, LDUs, a TDU (when asked)
static void air_call(uint16_t nac, uint16_t tg, uint32_t src, uint8_t algid, int ldus, bool tdu)
{
    p25_lc lc = lc_group(tg, src);
    air_hdu(nac, tg, algid);
    air_ldus(nac, &lc, algid, ldus);
    if (tdu) {
        air_tdu(nac);
    }
}

/* ---- TSDUs: TSBKs coded as p25/c/test/p25_frame_test.c codes them (TIA-102.AABB: rate 1/2 trellis, interleave) ---- */

// CRC-CCITT over the ten bytes, complemented (TIA-102.AABB 6.2)
static uint16_t tsbk_crc(const uint8_t *b, int n)
{
    uint16_t crc = 0;
    for (int i = 0; i < n; i++) {
        crc ^= (uint16_t)(b[i] << 8);
        for (int k = 0; k < 8; k++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return (uint16_t)~crc;
}

static void tsbk_code(const uint8_t bytes[P25_TSBK_BYTES], uint8_t channel[P25_TSBK_DIBITS])
{
    static const uint8_t states[4][4] = {{0, 15, 12, 3}, {4, 11, 8, 7}, {13, 2, 1, 14}, {9, 6, 5, 10}};
    static const uint8_t pairs[16][2] = {{0, 2}, {2, 2}, {1, 3}, {3, 3}, {3, 2}, {1, 2}, {2, 3}, {0, 3},
                                         {3, 1}, {1, 1}, {2, 0}, {0, 0}, {0, 1}, {2, 1}, {1, 0}, {3, 0}};
    static const uint8_t interleave[P25_TSBK_DIBITS] = {
        0, 1, 8, 9, 16, 17, 24, 25, 32, 33, 40, 41, 48, 49, 56, 57, 64, 65, 72, 73, 80, 81, 88, 89, 96, 97,
        2, 3, 10, 11, 18, 19, 26, 27, 34, 35, 42, 43, 50, 51, 58, 59, 66, 67, 74, 75, 82, 83, 90, 91,
        4, 5, 12, 13, 20, 21, 28, 29, 36, 37, 44, 45, 52, 53, 60, 61, 68, 69, 76, 77, 84, 85, 92, 93,
        6, 7, 14, 15, 22, 23, 30, 31, 38, 39, 46, 47, 54, 55, 62, 63, 70, 71, 78, 79, 86, 87, 94, 95,
    };
    uint8_t coded[P25_TSBK_DIBITS];
    int state = 0;
    for (int i = 0; i < 49; i++) {
        int input = (i == 48) ? 0 : (bytes[i / 4] >> (6 - 2 * (i % 4))) & 3;
        int pair = states[state][input];
        coded[i * 2] = pairs[pair][0];
        coded[i * 2 + 1] = pairs[pair][1];
        state = input;
    }
    for (int i = 0; i < P25_TSBK_DIBITS; i++) {
        channel[i] = coded[interleave[i]];
    }
}

typedef struct {
    uint8_t opcode;
    uint8_t p[8];
} tsbk_t;

// IDEN_UP_VU (0x34): channel id 1, 12.5 kHz wide, transmit +5 MHz, 12.5 kHz steps from 450 MHz (in 5 Hz)
static const tsbk_t IDEN = {0x34, {0x15, 0x86, 0x40, 0x64, 0x05, 0x5D, 0x4A, 0x80}};
// IDEN_UP (0x3D): channel id 3, 12.5 kHz wide, transmit -45 MHz, 12.5 kHz steps from 800 MHz (the radio can't
// receive there)
static const tsbk_t IDEN_800 = {0x3D, {0x33, 0x22, 0xD0, 0x64, 0x09, 0x89, 0x68, 0x00}};
// a filler the following leaves alone (NET_STS_BCST, its fields 0)
static const tsbk_t FILLER = {0x3B, {0}};

static tsbk_t grant(uint8_t svc, uint8_t channel_id, uint16_t number, uint16_t tg, uint32_t src)
{
    uint16_t ch = (uint16_t)((channel_id << 12) | number);
    tsbk_t t = {0x00, {svc, (uint8_t)(ch >> 8), (uint8_t)ch, (uint8_t)(tg >> 8), (uint8_t)tg, (uint8_t)(src >> 16),
                       (uint8_t)(src >> 8), (uint8_t)src}};
    return t;
}

// GRP_V_CH_GRANT_UPDT (0x02): two groups on channels of id 1 (no service options)
static tsbk_t grant_update(uint16_t n_a, uint16_t tg_a, uint16_t n_b, uint16_t tg_b)
{
    uint16_t a = (uint16_t)((1 << 12) | n_a), b = (uint16_t)((1 << 12) | n_b);
    tsbk_t t = {0x02, {(uint8_t)(a >> 8), (uint8_t)a, (uint8_t)(tg_a >> 8), (uint8_t)tg_a, (uint8_t)(b >> 8),
                       (uint8_t)b, (uint8_t)(tg_b >> 8), (uint8_t)tg_b}};
    return t;
}

static void tsbk_bytes(const tsbk_t *t, bool last, uint8_t b[P25_TSBK_BYTES])
{
    b[0] = (uint8_t)((last ? 0x80 : 0) | (t->opcode & 0x3F));
    b[1] = 0; // MFID: standard
    memcpy(&b[2], t->p, 8);
    uint16_t crc = tsbk_crc(b, 10);
    b[10] = (uint8_t)(crc >> 8);
    b[11] = (uint8_t)crc;
}

// a TSDU of three TSBKs (the last with LB): sync, NID, the blocks, a status dibit after every 35 others (10; the
// last 11, the outbound slot's end)
static void air_tsdu(uint16_t nac, tsbk_t a, tsbk_t b, tsbk_t c)
{
    const tsbk_t *blocks[3] = {&a, &b, &c};
    uint8_t plain[32 + P25_TSDU_TSBK_COUNT * P25_TSBK_DIBITS], d[360], bytes[P25_TSBK_BYTES];
    uint64_t nid = p25_bch63_encode((uint16_t)((nac << 4) | P25_DUID_TSDU)) << 1;

    for (int i = 0; i < 32; i++) {
        plain[i] = (uint8_t)((nid >> (2 * (31 - i))) & 3);
    }
    for (int i = 0; i < 3; i++) {
        tsbk_bytes(blocks[i], i == 2, bytes);
        tsbk_code(bytes, &plain[32 + i * P25_TSBK_DIBITS]);
    }
    for (int i = 0; i < 24; i++) {
        d[i] = (uint8_t)((P25_SYNC >> (2 * (23 - i))) & 3);
    }
    int next = 0;
    for (int pos = 24; pos < 360; pos++) {
        d[pos] = (pos % 36 == 35) ? ((pos == 359) ? 3 : 2) : plain[next++];
    }
    air(d, 360);
}

// the control channel goes on (a TSDU of fillers after): the TSDUs so far complete, the demodulator's time line kept
// (locked, p25_demod.c hunts again only HUNT_SYMS after the last sync: a burst after a short gap out of its phase is
// missed)
static void control_feed(void)
{
    air_tsdu(NAC, FILLER, FILLER, FILLER);
    glue_feed_audio();
}

/* ---- checks ---- */

// the IMBE frames decoded: the ones sent from first, count of them, in order
static void check_voice(const char *what, int first, int count)
{
    char line[96];

    check_playback(what, dec_n);
    snprintf(line, sizeof(line), "%s: IMBE frames decoded", what);
    check_int(line, dec_n, count);
    for (int i = 0; (i < count) && (i < dec_n); i++) {
        if ((first + i >= sent_imbe_n) || (memcmp(dec_frames[i], sent_imbe[first + i], 18) != 0)) {
            snprintf(line, sizeof(line), "%s: IMBE frame %d as sent", what, i);
            check(line, false);
            return;
        }
    }
}

static bool call_now(p25_call_t *c)
{
    return p25_radio_call(c);
}

static void start(void)
{
    p25_radio_set_target(NAC, 100);
    p25_radio_start();
    channel_quiet(1600);
}

/* ---- receive ---- */

// A group call with its HDU: shown with its talk group, caller and NAC while on, the caller into last heard (its text
// from the DMR IDs), the speaker made ready once; every IMBE frame decoded in order; the TDU ends it at once, the call
// logged; the tap's last block a piece of what was on the air
static void rx_call(void)
{
    p25_call_t c;
    last_heard_entry_t e;

    start();
    int inits = dec_inits;
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 4, false);
    glue_feed_audio();
    check("in the call", call_now(&c));
    check_int("the decoder from scratch for the call", dec_inits, inits + 1);
    check("talk group 100 from 1234, NAC 0x293, in clear",
          (c.tgid == 100) && (c.src == 1234) && (c.nac == NAC) && (c.lco == 0) && !c.encrypted);
    check_int("talk group as last heard has it", (long)p25_call_tg_or_pc(&c), 100);
    check_int("the speaker made ready once", fake_play_prepares, 1);
    check("heard within 200 ms", p25_radio_heard_within(200));
    check("the receive power saving told", eco_activity > 0);
    check("the screens told", fake_signal_posts > 0);
    check_int("last heard: one entry", last_heard_count(), 1);
    check("last heard: 1234 on 100, its text",
          last_heard_get(0, &e) && (e.id == 1234) && (e.tg_or_pc == 100) && (e.timeslot == LAST_HEARD_TS_UNKNOWN) &&
              (strcmp(e.text, "VE3NXD Nadia") == 0));
    check_int("tap: every block counted", (long)p25_tap_head, (long)p25_radio_stats.blocks);
    bool found = false;
    uint8_t block[144];
    for (int i = 0; i < 36; i++) {
        for (int j = 0; j < 4; j++) {
            block[4 * i + j] = (uint8_t)((p25_tap[(p25_tap_head - 1) % P25_TAP_BLOCKS].data[i] >> (6 - 2 * j)) & 3);
        }
    }
    // the last block: within the last two blocks' dibits sent (the channel and demodulator hold a few back)
    for (int at = sent_n - 288; !found && (at >= 0) && (at + 144 <= sent_n); at++) {
        found = memcmp(&sent_dibits[at], block, 144) == 0;
    }
    check("tap: the last block as on the air, in its order", found && (p25_tap_head > 0));
    uint32_t log0 = p25_call_log_head;
    air_tdu(NAC);
    glue_feed_audio();
    glue_gone(60);
    check("the TDU ended it", !call_now(&c));
    check_int("the playback told the call ended", fake_play_ends, 1);
    check_voice("call", 0, 36);
    check_int("4 LDUs counted", (long)p25_radio_stats.ldus, 4);
    const p25_call_log_t *l = &p25_call_log[log0 % P25_CALL_LOG];
    check("the call logged: NAC, talk group, caller, 4 LDUs, 36 frames",
          (p25_call_log_head == log0 + 1) && (l->nac == NAC) && (l->tgid == 100) && (l->src == 1234) &&
              (l->ldus == 4) && (l->imbe_frames == 36) && (l->imbe_repeat == 0) && (l->end_ms >= l->start_ms));
    glue_gone(1500);
    check("not heard within 1 s, 1.5 s on", !p25_radio_heard_within(1000));
}

// Joined late (the HDU missed), after another's call: the call begins on an LDU's voice, its caller from the first
// LDU1; last heard not given a caller 0 meanwhile
static void rx_late(void)
{
    p25_call_t c;
    p25_lc lc = lc_group(100, 1234);

    start();
    air_call(NAC, 200, 5678, P25_ALGID_CLEAR, 1, true);
    ldu_k = 1; // an LDU2 first
    air_ldus(NAC, &lc, P25_ALGID_CLEAR, 1);
    glue_feed_audio();
    check("joined late: in the call, the caller not known yet", call_now(&c) && (c.src == 0));
    air_ldus(NAC, &lc, P25_ALGID_CLEAR, 2);
    glue_feed_audio();
    check("the caller from the LDU1", call_now(&c) && (c.src == 1234) && (c.tgid == 100));
    last_heard_entry_t e;
    check("last heard: 1234, 5678 (no caller 0 while not known)",
          (last_heard_count() == 2) && last_heard_get(0, &e) && (e.id == 1234) && last_heard_get(1, &e) &&
              (e.id == 5678));
    air_tdu(NAC);
    glue_feed_audio();
    glue_gone(60);
    check_voice("joined late", 0, 36);
}

// Each voice frame decoded as it comes, not with its whole LDU: half an LDU in, its first frames decoded already;
// the rest of it then, none twice
static void rx_frames_early(void)
{
    uint8_t d[P25_FRAME_MAX];
    int n;
    p25_lc lc = lc_group(100, 1234);

    start();
    air_hdu(NAC, 100, P25_ALGID_CLEAR);
    make_ldu(d, &n, NAC, &lc, P25_ALGID_CLEAR);
    air(d, n / 2);
    glue_feed_audio();
    check("half an LDU in: some of its frames decoded", (dec_n >= 3) && (dec_n < 9));
    check_int("no LDU complete yet", (long)p25_radio_stats.ldus, 0);
    air(d + n / 2, n - n / 2);
    air_tdu(NAC);
    glue_feed_audio();
    glue_gone(60);
    check_voice("decoded as they came", 0, 9);
}

// No TDU: the call ends 400 ms after the last LDU (poll()); the noise after it no voice
static void rx_timeout(void)
{
    p25_call_t c;

    start();
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 2, false);
    glue_feed_audio();
    glue_gone(330);
    check("330 ms on: still in the call", call_now(&c));
    glue_gone(130);
    check("460 ms on: ended", !call_now(&c));
    check_int("the playback told the call ended", fake_play_ends, 1);
    check_voice("timed out", 0, 18);
}

// Two calls 50 ms apart (another transmitter after the first's TDU): the second received, its talk group and caller
// shown and in last heard, its frames decoded in order (the demodulator finds it at a sync; its first ones may be lost)
static void rx_short_gap(void)
{
    p25_call_t c;
    last_heard_entry_t e;

    start();
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 2, true);
    channel_quiet(400);
    int first = sent_imbe_n;
    air_call(NAC, 200, 5678, P25_ALGID_CLEAR, 4, false);
    glue_feed_audio();
    check("the second call: 200 from 5678", call_now(&c) && (c.tgid == 200) && (c.src == 5678));
    check("last heard: 5678 on 200", last_heard_get(0, &e) && (e.id == 5678) && (e.tg_or_pc == 200));
    air_tdu(NAC);
    glue_feed_audio();
    glue_gone(60);
    int got = dec_n - 18;
    bool ok = (first == 18) && (got >= 18) && (got <= 36);
    check("the first call's 18 frames, at least the second's last 2 LDUs decoded", ok);
    for (int i = 0; ok && (i < 18); i++) {
        ok = memcmp(dec_frames[i], sent_imbe[i], 18) == 0;
    }
    check("the first call's frames in order", ok);
    for (int i = 0; ok && (i < got); i++) {
        ok = memcmp(dec_frames[18 + i], sent_imbe[first + 36 - got + i], 18) == 0;
    }
    check("the second's: its last ones, in order", ok);
}

// A call whose TDU was lost, the next one's HDU right after it: the new call shown with its own caller, never the last
// one's on its talk group (last heard); its LDU1 then: its caller
static void rx_no_tdu(void)
{
    p25_call_t c;
    last_heard_entry_t e;
    uint8_t d[P25_FRAME_MAX];
    int n;

    start();
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 2, false);
    p25_lc lc = lc_group(200, 5678);
    make_ldu(d, &n, NAC, &lc, P25_ALGID_CLEAR); // made now: its frames sent after the first call's
    sent_imbe_n -= 9;
    ldu_k = 0;
    glue_feed_audio();
    check("the first call: 1234 on 100", call_now(&c) && (c.tgid == 100) && (c.src == 1234) &&
                                             last_heard_get(0, &e) && (e.id == 1234) && (e.tg_or_pc == 100));
    air_hdu(NAC, 200, P25_ALGID_CLEAR);
    air(d, n / 2);
    glue_feed_audio();
    check("the new call's HDU: talk group 200", call_now(&c) && (c.tgid == 200));
    check("not 1234's", c.src != 1234);
    bool wrong = false;
    for (int i = 0; last_heard_get(i, &e); i++) {
        wrong |= (e.id == 1234) && (e.tg_or_pc == 200);
    }
    check("last heard: 1234 never on 200", !wrong);
    air(d + n / 2, n - n / 2);
    air_tdu(NAC);
    channel_quiet(400);
    glue_feed_audio();
    check("its LDU1: 5678 on 200 shown and last heard",
          (p25_call_log[(p25_call_log_head - 1) % P25_CALL_LOG].src == 5678) && last_heard_get(0, &e) &&
              (e.id == 5678) && (e.tg_or_pc == 200));
}

// A TDULC (a TDU with link control) ends the call as the TDU does
static void rx_tdulc(void)
{
    p25_call_t c;
    uint8_t d[P25_FRAME_MAX];
    p25_lc lc = lc_group(100, 1234);

    start();
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 2, false);
    air(d, p25_tx_tdulc(d, NAC, &lc, 2));
    glue_feed_audio();
    glue_gone(60);
    check("the TDULC ended it", !call_now(&c) && (fake_play_ends == 1));
    check_voice("ended by a TDULC", 0, 18);
}

// Another NAC than the channel's: its data units counted, no call, nothing decoded; the channel at "any" (0xF7E) or
// the repeater's 0xF7F: taken
static void rx_other_nac(void)
{
    p25_call_t c;

    p25_radio_set_target(0x123, 100);
    p25_radio_start();
    channel_quiet(1600);
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 2, true);
    glue_feed_audio();
    check("data units received", p25_radio_stats.units >= 3);
    check_int("all of another NAC", (long)p25_radio_stats.nac_other, (long)p25_radio_stats.units);
    check("no call", !call_now(&c));
    check_int("nothing decoded", dec_n, 0);
    check("not heard", !p25_radio_heard_within(1000));
    p25_radio_set_target(CODEPLUG_P25_NAC_RX_ANY, 100);
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 1, false);
    glue_feed_audio();
    check("any NAC: the call", call_now(&c) && (c.nac == NAC));
    air_tdu(NAC);
    glue_feed_audio();
    p25_radio_set_target(0xF7F, 100);
    air_call(0x456, 200, 1234, P25_ALGID_CLEAR, 1, false);
    glue_feed_audio();
    check("0xF7F: the call", call_now(&c) && (c.nac == 0x456) && (c.tgid == 200));
    air_tdu(0x456);
    p25_radio_set_target(0x1293, 100); // 12 bits: 0x293
    air_call(NAC, 300, 1234, P25_ALGID_CLEAR, 1, false);
    glue_feed_audio();
    check("0x1293 set: a call with 0x293 taken", call_now(&c) && (c.tgid == 300));
}

// Encrypted (the HDU's ALGID not clear): shown encrypted, its frames decoded and not played
static void rx_encrypted(void)
{
    p25_call_t c;

    start();
    air_call(NAC, 100, 1234, 0x84, 2, false);
    glue_feed_audio();
    check("in the call, encrypted", call_now(&c) && c.encrypted);
    air_tdu(NAC);
    glue_feed_audio();
    glue_gone(60);
    check_int("its frames decoded", dec_n, 18);
    check_int("none played", fake_play_puts, 0);
    check("the call logged encrypted", p25_call_log[(p25_call_log_head - 1) % P25_CALL_LOG].encrypted);
}

// Joined late (no HDU) an encrypted call: encrypted once an LDU2's encryption sync says so, nothing played after it
// (the first LDU1 / LDU2's frames come before it)
static void rx_late_encrypted(void)
{
    p25_call_t c;
    p25_lc lc = lc_group(100, 1234);

    uint8_t d[P25_FRAME_MAX];
    int n;

    start();
    air_ldus(NAC, &lc, 0x84, 2);
    make_ldu(d, &n, NAC, &lc, 0x84);
    air(d, 48); // the LDU2 complete
    glue_feed_audio();
    check("the first LDU2 in: encrypted", call_now(&c) && c.encrypted && (dec_n == 18));
    int played = fake_play_puts;
    check("at most its first 18 frames played", played <= 18);
    air(d + 48, n - 48);
    air_ldus(NAC, &lc, 0x84, 1);
    air_tdu(NAC);
    glue_feed_audio();
    glue_gone(60);
    check_int("its frames decoded", dec_n, 36);
    check("logged encrypted", p25_call_log[(p25_call_log_head - 1) % P25_CALL_LOG].encrypted && !call_now(&c));
    check_int("none played after the first LDU2", fake_play_puts, played);
}

// Joined late on an encrypted call's LDU1, its link control's service options saying encrypted (0x40): encrypted
// from that LDU1's end, nothing played after it (its own 9 frames come before it)
static void rx_late_encrypted_lc(void)
{
    p25_call_t c;
    p25_lc lc = lc_group(100, 1234);
    uint8_t d[P25_FRAME_MAX];
    int n;

    lc.svc = 0x40;
    p25_lc_pack(&lc);
    start();
    air_ldus(NAC, &lc, 0x84, 1);
    make_ldu(d, &n, NAC, &lc, 0x84);
    air(d, 48); // the LDU1 complete
    glue_feed_audio();
    check("the first LDU1 in: encrypted", call_now(&c) && c.encrypted && (dec_n == 9));
    int played = fake_play_puts;
    air(d + 48, n - 48);
    air_ldus(NAC, &lc, 0x84, 2);
    air_tdu(NAC);
    glue_feed_audio();
    glue_gone(60);
    check_int("its frames decoded", dec_n, 36);
    check_int("none played after the first LDU1", fake_play_puts, played);
}

// A radio that sets the link control's encrypted option (0x40) but sends a clear ALGID (0x80) in its encryption
// syncs: the HDU's says clear, its LDU2s' too; every frame played, not those of each LDU2 muted after its LDU1
static void rx_lc_encrypted_clear_algid(void)
{
    p25_call_t c;
    p25_lc lc = lc_group(100, 1234);

    lc.svc = 0x40;
    p25_lc_pack(&lc);
    start();
    air_hdu(NAC, 100, P25_ALGID_CLEAR);
    air_ldus(NAC, &lc, P25_ALGID_CLEAR, 4);
    glue_feed_audio();
    check("in the call, not encrypted", call_now(&c) && !c.encrypted);
    air_tdu(NAC);
    glue_feed_audio();
    glue_gone(60);
    check_int("its frames decoded", dec_n, 36);
    check_int("LC encrypted, ALGID clear: all played", fake_play_puts, 36);
}

// Unit to unit (LCO 3): its called unit shown, last heard as a private call
static void rx_unit_call(void)
{
    p25_call_t c;
    last_heard_entry_t e;
    p25_lc lc;

    memset(&lc, 0, sizeof(lc));
    lc.lco = P25_LCO_UNIT;
    lc.dst = 5678;
    lc.src = 1234;
    p25_lc_pack(&lc);
    start();
    air_hdu(NAC, 0, P25_ALGID_CLEAR);
    air_ldus(NAC, &lc, P25_ALGID_CLEAR, 2);
    glue_feed_audio();
    uint32_t pc = ((uint32_t)LAST_HEARD_PC_FLAG << 24) | 5678;
    check("unit to unit: 1234 to 5678", call_now(&c) && (c.lco == P25_LCO_UNIT) && (c.dst == 5678) && (c.src == 1234));
    check_int("as a private call", (long)p25_call_tg_or_pc(&c), (long)pc);
    check("last heard: a private call to 5678", last_heard_get(0, &e) && (e.id == 1234) && (e.tg_or_pc == pc));
}

// An LDU1 whose link control doesn't decode: counted, the caller not taken; one with the P bit (encrypted LC): not
// taken, not counted
static void rx_lc_bad(void)
{
    p25_call_t c;
    uint8_t a[P25_FRAME_MAX], b[P25_FRAME_MAX];
    int n;
    p25_lc lc1 = lc_group(100, 1234), lc2 = lc_group(0x5555, 0xAAAAAA);

    start();
    air_hdu(NAC, 100, P25_ALGID_CLEAR);
    // the LC's dibits: where two LDU1s of other link controls differ (the same voice frames); garbled
    int keep = sent_imbe_n, k = ldu_k;
    make_ldu(a, &n, NAC, &lc1, P25_ALGID_CLEAR);
    sent_imbe_n = keep;
    ldu_k = k;
    make_ldu(b, &n, NAC, &lc2, P25_ALGID_CLEAR);
    int garbled = 0;
    for (int i = 0; i < n; i++) {
        if (a[i] != b[i]) {
            a[i] = (uint8_t)((a[i] + 1 + (i % 3)) & 3);
            garbled++;
        }
    }
    check("the LC's dibits found", garbled > 20);
    air(a, n);
    air_ldus(NAC, &lc1, P25_ALGID_CLEAR, 1); // an LDU2
    channel_quiet(400);
    glue_feed_audio();
    check("an LC not decoded: counted", p25_radio_stats.lc_bad == 1);
    check("the caller not taken", call_now(&c) && (c.src == 0) && (c.tgid == 100));
    check_int("its voice decoded all the same", dec_n, 18);
    p25_lc lcp = lc1;
    lcp.protect = 1;
    p25_lc_pack(&lcp);
    uint32_t ldus = p25_radio_stats.ldus;
    air_ldus(NAC, &lcp, P25_ALGID_CLEAR, 1);
    channel_quiet(400);
    glue_feed_audio();
    check("the P bit's LDU1 received", (p25_radio_stats.ldus == ldus + 1) && (dec_n == 27));
    check("the P bit: not taken, not counted bad", call_now(&c) && (c.src == 0) && (p25_radio_stats.lc_bad == 1));
}

// The decoder repeats a frame (its errors): counted, played
static void rx_repeat(void)
{
    start();
    fake_dec_kind = 'R';
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 1, true);
    glue_feed_audio();
    glue_gone(60);
    check_int("repeats counted", (long)p25_radio_stats.imbe_repeat, 9);
    check("logged", p25_call_log[(p25_call_log_head - 1) % P25_CALL_LOG].imbe_repeat == 9);
    check_voice("repeated", 0, 9);
}

// The playback full: the newest frames dropped, counted, not decoded
static void rx_playback_full(void)
{
    start();
    fake_play_full = true;
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 2, true);
    glue_feed_audio();
    glue_gone(60);
    check_int("nothing decoded", dec_n, 0);
    check_int("18 dropped", (long)p25_radio_stats.pcm_drops, 18);
}

// Retuned (radio.c, the dual watch): the receiver from scratch at the next samples, the LDU coming in lost; the next
// one decoded
static void rx_retune(void)
{
    uint8_t d[P25_FRAME_MAX];
    int n;
    p25_lc lc = lc_group(100, 1234);

    start();
    air_hdu(NAC, 100, P25_ALGID_CLEAR);
    make_ldu(d, &n, NAC, &lc, P25_ALGID_CLEAR);
    air(d, n / 2);
    glue_feed_audio();
    int before = dec_n;
    int inits = dec_inits;
    check("half an LDU in: some decoded", before > 0);
    p25_radio_rx_retuned();
    air(d + n / 2, n - n / 2);
    air_ldus(NAC, &lc, P25_ALGID_CLEAR, 1);
    air_tdu(NAC);
    glue_feed_audio();
    glue_gone(60);
    check("the decoder from scratch", dec_inits > inits);
    check_int("the rest of that LDU lost, the next decoded", dec_n, before + 9);
    for (int i = 0; i < 9; i++) {
        if (memcmp(dec_frames[before + i], sent_imbe[9 + i], 18) != 0) {
            check("the next LDU's frames as sent", false);
            break;
        }
    }
}

// Stopped mid-call: the call over (the screens told); started again: a call received; stopped twice: nothing more
static void rx_stop_start(void)
{
    p25_call_t c;

    start();
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 2, false);
    glue_feed_audio();
    check("in the call", call_now(&c));
    int posts = fake_signal_posts;
    p25_radio_stop();
    check("stopped: no call", !call_now(&c));
    check("stopped: the screens told", fake_signal_posts > posts);
    check("stopped: the playback stopped", fake_play_stops >= 1);
    int stops = fake_play_stops;
    p25_radio_stop();
    check_int("stopped again: nothing", fake_play_stops, stops);
    fake_modem_busy = true;
    p25_radio_start();
    check("the modem another's: not started", fake_ops == NULL);
    fake_modem_busy = false;
    p25_radio_start();
    channel_reset();
    channel_quiet(1600);
    int before = dec_n;
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 1, true);
    glue_feed_audio();
    glue_gone(60);
    check("started again: the call received", (dec_n - before == 9) && (fake_play_ends >= 1));
}

/* ---- trunk following ---- */

static void trunk_start(uint8_t filter)
{
    settings.dmr_destination_filter = filter;
    fake_follow_allowed = true;
    start();
}

// A control channel's grant of talk group 100 (DMR filter None): the voice channel followed (the band plan's), the
// call shown with the grant's caller and frequency while the voice comes, "CC" shown; the TDU: back to the control
// channel. While following, the control channel's grants left alone
static void trunk_follow(void)
{
    p25_call_t c;

    // the CRC as the standard's: an on-air TSBK (Mt Anakie, as p25/c/test/p25_frame_test.c has it)
    static const uint8_t onair[12] = {0x34, 0x00, 0xE5, 0x05, 0xC0, 0x64, 0x01, 0xEE, 0x89, 0x90, 0x7F, 0xA6};
    check_int("the TSBK CRC as on the air", tsbk_crc(onair, 10), 0x7FA6);

    trunk_start(DMR_DESTINATION_FILTER_NONE);
    int posts = fake_signal_posts;
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 100, 1234), FILLER);
    channel_quiet(400);
    glue_feed_audio();
    check_int("followed once", follows_n, 1);
    check_int("to 451.25 MHz", (long)follows[0], VOICE);
    check("following", p25_radio_following());
    check("no call until the voice", !call_now(&c) && (p25_radio_followed_group() == 0));
    check("the control channel heard", p25_radio_control_heard());
    check("the screens told (CC)", fake_signal_posts > posts);
    air_tsdu(NAC, IDEN, grant(0, 1, 200, 101, 1234), FILLER); // still the control channel's: not taken now
    air_hdu(NAC, 100, P25_ALGID_CLEAR);
    uint8_t d[P25_FRAME_MAX];
    int n;
    p25_lc lc = lc_group(100, 4321);
    make_ldu(d, &n, NAC, &lc, P25_ALGID_CLEAR);
    air(d, n / 2);
    glue_feed_audio();
    check_int("another grant while following: left alone", follows_n, 1);
    check("the call from its HDU: the grant's talk group, caller and frequency",
          call_now(&c) && (c.tgid == 100) && (c.src == 1234) && (c.voice_freq == VOICE));
    check_int("the group followed", p25_radio_followed_group(), 100);
    uint32_t log0 = p25_call_log_head;
    air(d + n / 2, n - n / 2);
    air_tdu(NAC);
    channel_quiet(400);
    glue_feed_audio();
    check_int("back to the control channel", follows_n, 2);
    check_int("to 451.125 MHz", (long)follows[1], CONTROL);
    check("not following", !p25_radio_following() && (p25_radio_followed_group() == 0));
    check("logged: the caller then the LC's", (p25_call_log_head == log0 + 1) && (p25_call_log[log0 % P25_CALL_LOG].src == 4321));
    check_voice("followed", 0, 9);
}

// Followed, no voice in 400 ms: back to the control channel, no call shown
static void trunk_no_voice(void)
{
    p25_call_t c;

    trunk_start(DMR_DESTINATION_FILTER_NONE);
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 100, 1234), FILLER);
    channel_quiet(400);
    glue_feed_audio();
    check("following", p25_radio_following() && (follows_n == 1));
    uint32_t log0 = p25_call_log_head;
    glue_idle(300);
    check("300 ms: still waiting", p25_radio_following() && (follows_n == 1));
    glue_idle(200);
    check("500 ms: back to the control channel", !p25_radio_following() && (follows_n == 2) && (follows[1] == CONTROL));
    check("no call shown or logged", !call_now(&c) && (p25_call_log_head == log0) && (fake_play_ends == 0));
}

// #498: the voice channel hang (Radio options, 2 s here): after a followed call's TDU the radio stays on its voice
// channel, a reply there followed and played as a call of its own with its own hang after it, back to the control
// channel when the hang passes with nothing; a call whose voice just stops hangs as well; its talk group locked out
// in the hang: back at once. At the default 0.4 s (trunk_follow) nothing hangs
static void trunk_hang(void)
{
    p25_call_t c;

    fake_p25_hang_ms = 2000;
    trunk_start(DMR_DESTINATION_FILTER_NONE);
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 100, 1234), FILLER);
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 2, true);
    channel_quiet(400);
    glue_feed_audio();
    check("the TDU: the call ended", !call_now(&c));
    check("the TDU: on the voice channel for the hang", p25_radio_following() && (follows_n == 1));
    glue_idle(1000);
    check("1 s into the hang: still on the voice channel", p25_radio_following() && (follows_n == 1));

    uint32_t log0 = p25_call_log_head;
    int ends = fake_play_ends;
    air_call(NAC, 100, 5678, P25_ALGID_CLEAR, 2, false); // the reply, on the voice channel
    glue_feed_audio();
    check("the reply: a call of its own, its caller", call_now(&c) && (c.tgid == 100) && (c.src == 5678));
    check_int("the reply followed where it was: not tuned again", follows_n, 1);
    air_tdu(NAC);
    channel_quiet(400);
    glue_feed_audio();
    check("the reply ended, logged", !call_now(&c) && (p25_call_log_head == log0 + 1) && (fake_play_ends > ends));
    glue_idle(1500);
    check("the reply's own hang: 1.5 s on, still on the voice channel", p25_radio_following() && (follows_n == 1));
    glue_idle(700);
    check("the hang over: back to the control channel", !p25_radio_following() && (follows_n == 2) &&
                                                         (follows[1] == CONTROL));

    // the voice gone without a TDU (CALL_TIMEOUT): hangs too
    channel_reset();
    channel_quiet(1600);
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 100, 1234), FILLER);
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 2, false);
    glue_feed_audio();
    check("followed again", call_now(&c) && (follows_n == 3));
    glue_idle(600);
    check("the voice gone 600 ms: the call ended, hanging", !call_now(&c) && p25_radio_following() &&
                                                            (follows_n == 3));
    // its talk group locked out in the hang: back at once
    p25_radio_drop_group(100);
    glue_poll(8);
    check("locked out in the hang: back to the control channel", !p25_radio_following() && (follows_n == 4) &&
                                                                 (follows[3] == CONTROL));
}

// The followed call's talk group locked out meanwhile (p25_radio_drop_group()): back at the next poll; another
// group's: nothing
static void trunk_drop(void)
{
    p25_call_t c;

    trunk_start(DMR_DESTINATION_FILTER_NONE);
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 100, 1234), FILLER);
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 1, false);
    glue_feed_audio();
    check("in the followed call", call_now(&c) && p25_radio_following());
    p25_radio_drop_group(555);
    glue_poll(8);
    check("another group dropped: still in it", call_now(&c) && (follows_n == 1));
    p25_radio_drop_group(100);
    glue_poll(8);
    check("dropped: back to the control channel", !call_now(&c) && (follows_n == 2) && (follows[1] == CONTROL));
    check("not following", !p25_radio_following());
}

// Trunk following off (not a control channel): TSDUs left alone, no "CC"; on: "CC" while TSDUs come, gone a second
// after the last (the screens told each time)
static void trunk_off(void)
{
    settings.dmr_destination_filter = DMR_DESTINATION_FILTER_NONE;
    start();
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 100, 1234), FILLER);
    channel_quiet(400);
    glue_feed_audio();
    check("off: data units received", p25_radio_stats.units >= 1);
    check("off: not followed, no CC", (follows_n == 0) && !p25_radio_control_heard() && !p25_radio_following());
    p25_radio_stop();
    fake_follow_allowed = true;
    p25_radio_start();
    channel_reset();
    channel_quiet(1600);
    air_tsdu(NAC, IDEN, FILLER, FILLER);
    channel_quiet(400);
    int posts = fake_signal_posts;
    glue_feed_audio();
    check("on: CC", p25_radio_control_heard());
    check("on: the screens told", fake_signal_posts > posts);
    posts = fake_signal_posts;
    glue_idle(1100);
    check("a second on: no CC", !p25_radio_control_heard());
    check("the screens told again", fake_signal_posts > posts);
}

// A locked out talk group's grant: not followed
static void trunk_lockout(void)
{
    trunk_start(DMR_DESTINATION_FILTER_NONE);
    fake_locked_tg = 100;
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 100, 1234), FILLER);
    control_feed();
    check("locked out: not followed", (follows_n == 0) && !p25_radio_following());
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 101, 1234), FILLER);
    channel_quiet(400);
    glue_feed_audio();
    check("another group: followed", (follows_n == 1) && p25_radio_following());
}

// DMR filter None: an encrypted grant not followed, nor that group's updates (no service options) later; granted in
// clear again: followed. The groups heard encrypted kept 8 at most, the oldest forgotten
static void trunk_encrypted(void)
{
    trunk_start(DMR_DESTINATION_FILTER_NONE);
    air_tsdu(NAC, IDEN, grant(0x40, 1, 100, 100, 1234), grant_update(101, 100, 0, 0));
    control_feed();
    check("encrypted, then its update: not followed", (follows_n == 0) && !p25_radio_following());
    air_tsdu(NAC, grant(0, 1, 100, 100, 1234), FILLER, FILLER);
    channel_quiet(400);
    glue_feed_audio();
    check("granted in clear: followed", (follows_n == 1) && p25_radio_following());

    p25_radio_stop();
    follows_n = 0;
    p25_radio_start();
    channel_reset();
    channel_quiet(1600);
    // groups 1 .. 9 heard encrypted: 1 forgotten
    air_tsdu(NAC, IDEN, grant(0x40, 1, 100, 1, 1234), grant(0x40, 1, 100, 2, 1234));
    air_tsdu(NAC, grant(0x40, 1, 100, 3, 1234), grant(0x40, 1, 100, 4, 1234), grant(0x40, 1, 100, 5, 1234));
    air_tsdu(NAC, grant(0x40, 1, 100, 6, 1234), grant(0x40, 1, 100, 7, 1234), grant(0x40, 1, 100, 8, 1234));
    air_tsdu(NAC, grant(0x40, 1, 100, 9, 1234), grant_update(100, 9, 101, 2), FILLER);
    control_feed();
    check("9 encrypted, updates of 9 and 2: not followed", follows_n == 0);
    air_tsdu(NAC, grant_update(100, 1, 0, 0), FILLER, FILLER);
    channel_quiet(400);
    glue_feed_audio();
    check("the 9th pushed out the 1st: its update followed", (follows_n == 1) && (follows[0] == VOICE));
}

// The followed call found encrypted on the voice channel (its HDU): played muted; its group's updates not followed
// later; with DMR filter TG an encrypted grant of the selected group followed all the same
static void trunk_voice_encrypted(void)
{
    p25_call_t c;

    trunk_start(DMR_DESTINATION_FILTER_NONE);
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 100, 1234), FILLER);
    channel_quiet(400); // the retune
    air_call(NAC, 100, 1234, 0x84, 1, true);
    channel_quiet(400);
    glue_feed_audio();
    check("followed and back", follows_n == 2);
    check_int("none played", fake_play_puts, 0);
    air_tsdu(NAC, grant_update(100, 100, 0, 0), FILLER, FILLER);
    control_feed();
    check("its update: not followed", follows_n == 2);

    settings.dmr_destination_filter = DMR_DESTINATION_FILTER_TG;
    air_tsdu(NAC, grant(0x40, 1, 100, 100, 1234), FILLER, FILLER);
    channel_quiet(400); // the retune
    air_hdu(NAC, 100, 0x84);
    channel_quiet(400);
    glue_feed_audio();
    check("TG, the selected group's encrypted grant: followed", follows_n == 3);
    check("shown encrypted", call_now(&c) && c.encrypted);
}

// DMR filter TG (and Ct): the selected talk group's grants only
static void trunk_filter_tg(void)
{
    trunk_start(DMR_DESTINATION_FILTER_TG);
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 300, 1234), FILLER);
    control_feed();
    check("another group: not followed", follows_n == 0);
    air_tsdu(NAC, grant(0, 1, 100, 100, 1234), FILLER, FILLER);
    channel_quiet(400);
    glue_feed_audio();
    check("the selected group: followed", follows_n == 1);
    p25_radio_stop();
    p25_radio_start();
    channel_reset();
    channel_quiet(1600);
    air_tsdu(NAC, IDEN, grant_update(110, 300, 101, 100), FILLER);
    channel_quiet(400);
    glue_feed_audio();
    check("an update: the second group's followed, to its channel", (follows_n == 2) && (follows[1] == VOICE + 1250));
}

// DMR filter TGL: the channel's RX group list's group calls (16 bits, not 0) and the selected talk group
static void trunk_filter_rxg(void)
{
    fake_rx_group_list = 1;
    trunk_start(DMR_DESTINATION_FILTER_RXG);
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 400, 1234), grant(0, 1, 100, (uint16_t)70000, 1234));
    control_feed();
    check("a private contact's ID, a group above 16 bits: not followed", follows_n == 0);
    air_tsdu(NAC, grant(0, 1, 100, 300, 1234), FILLER, FILLER);
    channel_quiet(400);
    glue_feed_audio();
    check("the list's group: followed", follows_n == 1);
    p25_radio_stop();
    p25_radio_start();
    channel_reset();
    channel_quiet(1600);
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 100, 1234), FILLER);
    channel_quiet(400);
    glue_feed_audio();
    check("the selected group: followed", follows_n == 2);
    p25_radio_stop();
    fake_rx_group_list = 0;
    p25_radio_start();
    channel_reset();
    channel_quiet(1600);
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 300, 1234), FILLER);
    channel_quiet(400);
    glue_feed_audio();
    check("no RX group list: not followed", follows_n == 2);
}

// Grants not followed: a channel id without its band plan, a frequency the radio can't receive, the control channel's
// own, the retune refused (radio.c: a channel change waiting, transmitting)
static void trunk_refused(void)
{
    trunk_start(DMR_DESTINATION_FILTER_NONE);
    air_tsdu(NAC, grant(0, 1, 100, 100, 1234), FILLER, FILLER);
    control_feed();
    check("no band plan yet: not asked", asked_n == 0);
    air_tsdu(NAC, IDEN, IDEN_800, grant(0, 2, 100, 100, 1234));
    air_tsdu(NAC, grant(0, 3, 100, 100, 1234), grant(0, 1, 90, 100, 1234), FILLER);
    control_feed();
    check("channel id 2 unknown, 801.25 MHz, the control channel: not asked", asked_n == 0);
    fake_follow_refused = true;
    air_tsdu(NAC, grant(0, 1, 100, 100, 1234), FILLER, FILLER);
    control_feed();
    check("the retune refused: not following", (asked_n == 1) && (follows_n == 0) && !p25_radio_following());
    fake_follow_refused = false;
    air_tsdu(NAC, grant(0, 1, 100, 100, 1234), FILLER, FILLER);
    channel_quiet(400);
    glue_feed_audio();
    check("then: followed", (follows_n == 1) && p25_radio_following());
}

// The way back to the control channel refused at the call's end (radio.c: a channel change waiting ...): asked, the
// following over
static void trunk_return_refused(void)
{
    trunk_start(DMR_DESTINATION_FILTER_NONE);
    air_tsdu(NAC, IDEN, grant(0, 1, 100, 100, 1234), FILLER);
    channel_quiet(400);
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 1, false);
    glue_feed_audio();
    check("in the followed call", p25_radio_following() && (p25_radio_followed_group() == 100));
    fake_follow_refused = true;
    air_tdu(NAC);
    channel_quiet(400);
    glue_feed_audio();
    check("the control channel asked for", (asked_n == 2) && (asked[1] == CONTROL) && (follows_n == 1));
    check("the following over", !p25_radio_following());
}

/* ---- transmit ---- */

// the FIFO read back with p25-core's receiver
typedef struct {
    int duids[64];
    int n;
    uint8_t frames[VOX_MAX][18];
    int frames_n;
    bool nac_ok, status_ok;
    p25_lc lc;  // the first LDU1's
    int lc_n;   // LDU1s with that LC
    p25_es es;  // the HDU's
    uint16_t hdu_tgid;
    bool ldu2_clear;
} readback_t;

static readback_t rb;

static void read_back(uint16_t nac)
{
    static p25_rx r;

    memset(&rb, 0, sizeof(rb));
    rb.nac_ok = rb.status_ok = rb.ldu2_clear = true;
    p25_rx_init(&r, P25_NAC_ANY);
    for (int i = 0; i < fake_tx_n; i++) {
        int duid = p25_rx_dibit(&r, fake_tx[i]);
        if (duid < 0) {
            continue;
        }
        const p25_frame *f = &r.frame;
        if (rb.n < 64) {
            rb.duids[rb.n++] = duid;
        }
        rb.nac_ok &= f->nac == nac;
        for (int s = 0; s < f->nstatus; s++) {
            rb.status_ok &= f->status[s] == 2;
        }
        if (duid == P25_DUID_HDU) {
            rb.es = f->es;
            rb.hdu_tgid = f->tgid;
        }
        if ((duid == P25_DUID_LDU1) || (duid == P25_DUID_LDU2)) {
            for (int j = 0; (j < 9) && (rb.frames_n < VOX_MAX); j++) {
                memcpy(rb.frames[rb.frames_n++], f->imbe[j], 18);
            }
        }
        if (duid == P25_DUID_LDU1) {
            if (rb.lc_n == 0) {
                rb.lc = f->lc;
            }
            rb.lc_n += f->lc.ok && (memcmp(f->lc.bytes, rb.lc.bytes, 9) == 0);
        }
        if (duid == P25_DUID_LDU2) {
            rb.ldu2_clear &= f->es.ok && (f->es.algid == P25_ALGID_CLEAR);
        }
    }
}

// read back: an HDU, LDU1 / LDU2 in turn (ldus, an LDU2 last), a TDU; NAC, status dibits, HDU and LC as sent
static void check_units(const char *what, uint16_t nac, uint16_t tg, int ldus)
{
    char line[120];

    read_back(nac);
    bool order = (rb.n == ldus + 2) && (rb.duids[0] == P25_DUID_HDU) && (rb.duids[rb.n - 1] == P25_DUID_TDU);
    for (int i = 0; order && (i < ldus); i++) {
        order = rb.duids[1 + i] == ((i & 1) ? P25_DUID_LDU2 : P25_DUID_LDU1);
    }
    snprintf(line, sizeof(line), "%s: HDU, %d LDUs (LDU1 / LDU2 in turn), TDU", what, ldus);
    check(line, order);
    snprintf(line, sizeof(line), "%s: the NAC %03X, status dibits 10", what, nac);
    check(line, rb.nac_ok && rb.status_ok);
    snprintf(line, sizeof(line), "%s: the HDU: talk group %u, in clear", what, tg);
    check(line, (rb.hdu_tgid == tg) && rb.es.ok && (rb.es.algid == P25_ALGID_CLEAR) && rb.ldu2_clear);
    snprintf(line, sizeof(line), "%s: the LC: group voice, talk group %u, from %u", what, tg, OUR_ID);
    check(line, rb.lc.ok && (rb.lc.lco == 0) && (rb.lc.tgid == tg) && (rb.lc.src == OUR_ID) && !rb.lc.protect &&
                    (rb.lc_n == (ldus + 1) / 2));
    snprintf(line, sizeof(line), "%s: the FIFO never overfilled", what);
    check_int(line, fake_fifo_overflows, 0);
}

// the frames read back: the mic's frames (frame i: halves 2i, 2i + 1) as the encoder made them, then silence
static void check_frames(const char *what, int mic_frames, int total)
{
    char line[96];
    uint8_t want[18];

    snprintf(line, sizeof(line), "%s: IMBE frames", what);
    check_int(line, rb.frames_n, total);
    for (int i = 0; (i < total) && (i < rb.frames_n); i++) {
        if (i < mic_frames) {
            frame_of(2 * i + 1, 2 * i + 2, want);
        } else {
            frame_of(0, 0, want);
        }
        if (memcmp(rb.frames[i], want, 18) != 0) {
            snprintf(line, sizeof(line), "%s: IMBE frame %d as encoded", what, i);
            check(line, false);
            return;
        }
    }
}

// 1.8 s held (180 mic halves: 90 frames, 10 LDUs): keyed after the HDU, at P25's deviation; read back by the core;
// the counters
static void tx_call(void)
{
    p25_radio_set_target(NAC, 100);
    p25_radio_start();
    int inits = fake_rx_inits;
    glue_transmit(180);
    check_int("P25's deviation", (long)fake_mod_scale, MODEM_MOD_SCALE_ONE);
    check_int("keyed after the HDU", fake_tx_puts_before_key, 396);
    check("full power", !fake_low_power);
    check("finished keyed", (fake_fifo_finishes == 1) && fake_fifo_finish_keyed);
    check_int("receiving again afterwards", fake_rx_inits, inits + 1);
    check_int("the encoder from scratch", enc_inits, 1);
    check_units("call", NAC, 100, 10);
    check_frames("call", 90, 90);
    check("counted: a call, 10 LDUs, 90 frames, 180 mic halves",
          (p25_tx_stats[0] == 1) && (p25_tx_stats[1] == 10) && (p25_tx_stats[2] == 90) && (p25_tx_stats[3] == 180));
}

// Released after 13 mic halves: frames 0 - 5 from the mic, the 13th half dropped (10 ms), the LDU1 finished with
// silence and an LDU2 of it last
static void tx_partial(void)
{
    p25_radio_set_target(NAC, 100);
    p25_radio_start();
    glue_transmit(13);
    check_units("released early", NAC, 100, 2);
    check_frames("released early", 6, 18);
}

// RF on after 4 frames (p25_tx_rf_after): the HDU and the first LDU's dibits as far as 4 frames fix them put first;
// released before the first frame: nothing keyed, no TDU
static void tx_rf_after(void)
{
    p25_radio_set_target(NAC, 100);
    p25_radio_start();
    p25_tx_rf_after = 4;
    glue_transmit(40);
    check_int("keyed after the HDU and 4 frames' dibits", fake_tx_puts_before_key, 396 + p25_tx_ldu_ready(4));
    check_units("RF after 4 frames", NAC, 100, 4);
    check_frames("RF after 4 frames", 20, 36);
    fake_tx_n = 0;
    int keys = fake_fifo_keys;
    glue_transmit(1);
    check_int("released at once: not keyed", fake_fifo_keys, keys);
    check("released at once: finished unkeyed", (fake_fifo_finishes == 2) && !fake_fifo_finish_keyed);
    check_int("released at once: the HDU only", fake_tx_n, 396);
}

// The preamble (p25_tx_lead blocks of +3, -3 ...) before the HDU
static void tx_lead(void)
{
    p25_radio_set_target(NAC, 100);
    p25_radio_start();
    p25_tx_lead = 2;
    glue_transmit(18);
    int lead = 2 * P25_PHY_BLOCK_BYTES * 4;
    check_int("keyed after the lead and the HDU", fake_tx_puts_before_key, lead + 396);
    bool alt = true;
    for (int i = 0; i < lead; i++) {
        alt &= fake_tx[i] == ((i & 1) ? 3 : 1);
    }
    check("the lead: +3, -3 in turn", alt);
    check_units("with a lead", NAC, 100, 2);
}

// The FIFO near full when keyed (14 lead blocks, the HDU, an LDU's dibits before the RF on: 3276 of 4096): the silence
// after the release put only as the FIFO has room for it, never over what is not sent yet
static void tx_fifo_full(void)
{
    p25_radio_set_target(NAC, 100);
    p25_radio_start();
    p25_tx_lead = 14;
    p25_tx_rf_after = 9;
    glue_transmit(20);
    check_int("keyed with 3276 dibits in", fake_tx_puts_before_key, 14 * P25_PHY_BLOCK_BYTES * 4 + 396 + 864);
    p25_tx_lead = 0;
    if (fake_tx_n < 14 * P25_PHY_BLOCK_BYTES * 4) {
        check("the lead sent", false);
        return;
    }
    memmove(fake_tx, fake_tx + 14 * P25_PHY_BLOCK_BYTES * 4, (size_t)(fake_tx_n - 14 * P25_PHY_BLOCK_BYTES * 4));
    fake_tx_n -= 14 * P25_PHY_BLOCK_BYTES * 4;
    check_units("a full FIFO", NAC, 100, 2);
    check_frames("a full FIFO", 10, 18);
}

// Not keyed: nothing after the HDU, the mic not read, no TDU, finished unkeyed; keyed later (p25_tx_rf_after) and
// failing: the frames so far, no TDU; 50 mW
static void tx_key_fails(void)
{
    p25_radio_set_target(NAC, 100);
    p25_radio_start();
    fake_key_fails = true;
    glue_transmit(100);
    check_int("nothing put after the failed key", fake_tx_n, 396);
    check_int("the mic not read", fake_mic_halves, 0);
    check("finished unkeyed", (fake_fifo_finishes == 1) && !fake_fifo_finish_keyed);
    fake_tx_n = 0;
    p25_tx_rf_after = 2;
    glue_transmit(100);
    check_int("keyed after 2 frames, failing: no more", fake_tx_n, 396 + p25_tx_ldu_ready(2));
    check_int("keyed after 2 frames, failing: 3 frames' mic", fake_mic_halves, 6);
    check("finished unkeyed again", (fake_fifo_finishes == 2) && !fake_fifo_finish_keyed);
    fake_key_fails = false;
    p25_tx_rf_after = 0;
    p25_tx_low_power = 1;
    glue_transmit(10);
    check("50 mW asked", fake_low_power);
}

// The test frames (p25_tx_source 1, over the cable): p25_phy_tx_frame()'s from p25_tx_fn0 on, paced by the mic, no
// encoder look-ahead; released in the 2nd LDU: it finished, a TDU
static void tx_test_frames(void)
{
    uint8_t u[88], want[18];

    p25_radio_set_target(NAC, 100);
    p25_radio_start();
    p25_tx_source = 1;
    p25_tx_fn0 = 500;
    glue_transmit(34);
    check_units("test frames", NAC, 100, 2);
    bool same = rb.frames_n == 18;
    for (int i = 0; same && (i < 18); i++) {
        test_u(500u + (uint32_t)i, u);
        imbe_encode_frame(u, want);
        same = memcmp(rb.frames[i], want, 18) == 0;
    }
    check("frames 500 .. 517 in order", same);
    check_int("the encoder not used", enc_calls, 0);
}

// The test tone (p25_tx_source 2): 1011 Hz into the encoder while held (8192 peak, about 40 zero crossings a frame),
// silence after
static void tx_tone(void)
{
    p25_radio_set_target(NAC, 100);
    p25_radio_start();
    p25_tx_source = 2;
    glue_transmit(20); // 10 frames
    // 8192 cos(2 pi 1011 n / 8000) from the first sample on (the Q12 cosine's steps: 16 at most)
    int worst = 0;
    for (int i = 0; (i < 10 * IMBE_N) && (enc_calls >= 10); i++) {
        double want = 8192.0 * cos(2.0 * 3.14159265358979 * 1011.0 * i / 8000.0);
        int err = abs(enc_in[i / IMBE_N][i % IMBE_N] - (int)lround(want));
        worst = (err > worst) ? err : worst;
    }
    check("10 frames of 1011 Hz into the encoder, one tone throughout", (enc_calls >= 18) && (worst <= 16));
    bool silent = true;
    for (int i = 10; i < enc_calls; i++) {
        silent &= enc_peak[i] == 0;
    }
    check("then silence", silent);
}

// The target: the NAC 12 bits; talk group 0: 1
static void tx_target(void)
{
    p25_radio_set_target(0x1ABC, 0);
    p25_radio_start();
    glue_transmit(18);
    check_units("NAC 0x1ABC, talk group 0 asked", 0xABC, 1, 2);
}

// The PTT through p25_radio_transmit()
static void tx_ptt(void)
{
    p25_radio_start();
    check("not transmitting", !p25_radio_transmitting());
    p25_radio_transmit(true);
    check("held: transmitting", p25_radio_transmitting());
    p25_radio_transmit(false);
    check("released: not", !p25_radio_transmitting());
}

// Smoke: the glue's transmission through the channel into the glue's receiver
static void loopback(void)
{
    p25_call_t c;
    static uint8_t syms[TX_MAX];

    p25_radio_set_target(NAC, 100);
    p25_radio_start();
    glue_transmit(100);
    int n = fake_tx_n;
    memcpy(syms, fake_tx, (size_t)n);
    read_back(NAC);
    memcpy(sent_imbe, rb.frames, sizeof(rb.frames));
    sent_imbe_n = rb.frames_n;
    p25_radio_stop();
    p25_radio_start();
    channel_reset();
    channel_quiet(1600);
    channel_symbols_rrc(syms, n - 72); // all but the TDU
    glue_feed_audio();
    check("received: our call", call_now(&c) && (c.src == OUR_ID) && (c.tgid == 100));
    channel_symbols_rrc(syms + n - 72, 72);
    channel_quiet(400);
    glue_feed_audio();
    check("ended by our TDU", !call_now(&c));
    check_voice("loopback", 0, sent_imbe_n);
    check_int("6 LDUs", sent_imbe_n, 54);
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
// The group call of p25_rx_call fed in parts: the same call shown and ended, every IMBE frame decoded in order
static void rx_parts(void)
{
    p25_call_t c;

    start();
    air_call(NAC, 100, 1234, P25_ALGID_CLEAR, 4, false);
    feed_parts();
    check("in parts: in the call, talk group 100 from 1234", call_now(&c) && (c.tgid == 100) && (c.src == 1234));
    air_tdu(NAC);
    feed_parts();
    glue_gone(60);
    check("in parts: the TDU ended it", !call_now(&c));
    check_voice("in parts", 0, 36);
}

const scenario_t p25_scenarios[] = {
    {"p25_rx_call", rx_call},
    {"p25_rx_parts", rx_parts},
    {"p25_rx_late", rx_late},
    {"p25_rx_frames_early", rx_frames_early},
    {"p25_rx_timeout", rx_timeout},
    {"p25_rx_short_gap", rx_short_gap},
    {"p25_rx_no_tdu", rx_no_tdu},
    {"p25_rx_tdulc", rx_tdulc},
    {"p25_rx_other_nac", rx_other_nac},
    {"p25_rx_encrypted", rx_encrypted},
    {"p25_rx_late_encrypted", rx_late_encrypted},
    {"p25_rx_late_encrypted_lc", rx_late_encrypted_lc},
    {"p25_rx_lc_encrypted_clear_algid", rx_lc_encrypted_clear_algid},
    {"p25_rx_unit_call", rx_unit_call},
    {"p25_rx_lc_bad", rx_lc_bad},
    {"p25_rx_repeat", rx_repeat},
    {"p25_rx_playback_full", rx_playback_full},
    {"p25_rx_retune", rx_retune},
    {"p25_rx_stop_start", rx_stop_start},
    {"p25_trunk_follow", trunk_follow},
    {"p25_trunk_no_voice", trunk_no_voice},
    {"p25_trunk_drop", trunk_drop},
    {"p25_trunk_hang", trunk_hang}, // #498
    {"p25_trunk_off", trunk_off},
    {"p25_trunk_lockout", trunk_lockout},
    {"p25_trunk_encrypted", trunk_encrypted},
    {"p25_trunk_voice_encrypted", trunk_voice_encrypted},
    {"p25_trunk_filter_tg", trunk_filter_tg},
    {"p25_trunk_filter_rxg", trunk_filter_rxg},
    {"p25_trunk_refused", trunk_refused},
    {"p25_trunk_return_refused", trunk_return_refused},
    {"p25_tx_call", tx_call},
    {"p25_tx_partial", tx_partial},
    {"p25_tx_rf_after", tx_rf_after},
    {"p25_tx_lead", tx_lead},
    {"p25_tx_fifo_full", tx_fifo_full},
    {"p25_tx_key_fails", tx_key_fails},
    {"p25_tx_test_frames", tx_test_frames},
    {"p25_tx_tone", tx_tone},
    {"p25_tx_target", tx_target},
    {"p25_tx_ptt", tx_ptt},
    {"p25_loopback", loopback},
    {NULL, NULL},
};
