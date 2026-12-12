/*
 * NXDN's frame sync word, LICH and PN9 scrambler (src/services/nxdn_core.c), on the PC.
 *
 * Expected, from sources outside the firmware (Codex review #21 of the test plan):
 * - PN9 (TS 1-A 4.6): the 182 payload symbols' inversions equal MMDVMHost's SCRAMBLER table (NXDNControl.cpp,
 *   g4klx/MMDVMHost d2a7d5d6b1): its frame bits 20 + 2k, k = 0 .. 181 (the sign bit of payload symbol k), packed below.
 * - FSW (TS 1-A Table 4.4-2): 0xCDF59 (MMDVMHost NXDN_FSW_BYTES), ten dibits.
 * - LICH (TS 1-A 4.5): 7 bits (RF channel 2, function 2, option 2, direction 1), then even parity over the first 4;
 *   each bit sent as a dibit, 1 -> 11, 0 -> 01 (only the sign carries it), scrambled. Parity values: MMDVMHost's
 *   CNXDNLICH::getParity() for the RDCH values (it knows no others), dsd-fme's 4-bit sum (nxdn_frame.c) for RTCH.
 * - Received through the receiver itself (its FSW search, then frame_decode()): a clean LICH read back with good
 *   parity; one of the four protected bits or the parity bit wrong: parity bad; one of the last three bits wrong:
 *   parity good and that bit changed (TS 1-A protects only the first four). The receiver stays locked for the next
 *   frame. No all-128 sweep: the LICH is decoded inside frame_decode(), not by a function of its own.
 */
#include <stdio.h>
#include "../../src/services/nxdn_core.c"

static int failures;

#define CHECK(cond, ...)                \
    do {                                \
        if (!(cond)) {                  \
            printf("FAIL " __VA_ARGS__); \
            printf("\n");               \
            failures++;                 \
        }                               \
    } while (0)

// MMDVMHost SCRAMBLER, the sign bits of the 182 payload symbols (frame bits 20, 22, ... 382), MSB first
static const uint8_t PN9_MMDVM[23] = {0x27, 0x2a, 0xc3, 0x7a, 0x6e, 0x45, 0x0a, 0xd3, 0xf6, 0x49, 0x6f, 0xc9,
                                      0xa9, 0x98, 0x0c, 0x65, 0x1a, 0x5f, 0xd1, 0x63, 0xac, 0xb3, 0xc4};
static const uint8_t FSW_DIBITS[10] = {3, 0, 3, 1, 3, 3, 1, 1, 2, 1}; // 0xCDF59

static int pn_lit(int k)
{
    return (PN9_MMDVM[k >> 3] >> (7 - (k & 7))) & 1;
}

// LICH (7 bits as nxdn_tx_frame() takes it) and its parity bit, worked out by hand
static const struct {
    uint8_t lich, parity;
    const char *what;
} VECTORS[] = {
    {0x40, 1, "RDCH, SACCH non-superframe, FACCH1 both, inbound"}, // MMDVMHost nibble 0x8: 1
    {0x48, 0, "RDCH, UDCH, FACCH1 both, inbound"},                 // 0x9: 0
    {0x56, 0, "RDCH, SACCH superframe, voice both, inbound"},      // 0xA: 0
    {0x57, 0, "RDCH, SACCH superframe, voice both, outbound"},     // 0xA: 0
    {0x5E, 1, "RDCH, SACCH idle, voice both, inbound"},            // 0xB: 1
    {0x36, 0, "RTCH, SACCH superframe, voice both, inbound"},      // 0 + 1 + 1 + 0
    {0x20, 1, "RTCH, SACCH non-superframe, FACCH1 both, inbound"}, // 0 + 1 + 0 + 0
};
#define N_VECTORS ((int)(sizeof(VECTORS) / sizeof(VECTORS[0])))

/* ---- the channel: as tests/nxdn/loopback_test.c (TS 1-A Table 3.3-1 levels, 2400 symbols/s at 8 kHz) ---- */

#define SCALE 3000
static int16_t audio[10000];
static int n_audio;
static uint32_t noise_state;

static int16_t noise(void)
{
    noise_state = noise_state * 1103515245u + 12345u;
    return (int16_t)((int)((noise_state >> 16) % 301) - 150);
}

static void quiet(int samples)
{
    for (int i = 0; i < samples; i++) {
        audio[n_audio++] = noise();
    }
}

static void modulate(const uint8_t *dibits, int count)
{
    static const int level[4] = {1, 3, -1, -3};
    static int prev[2];
    int samples = (count * 10 + 2) / 3;

    for (int i = 0; i < samples; i++) {
        int sym = (i * 3) / 10;
        int v = level[dibits[(sym < count) ? sym : (count - 1)] & 3] * SCALE;
        audio[n_audio++] = (int16_t)((v + prev[0] + prev[1]) / 3 + noise());
        prev[1] = prev[0];
        prev[0] = v;
    }
}

/* ---- what the receiver delivers ---- */

#define MAX_HEARD 8
static nxdn_frame_t heard[MAX_HEARD];
static int n_heard;

static void on_frame(void *ctx, const nxdn_frame_t *f)
{
    (void)ctx;
    if (n_heard < MAX_HEARD) {
        heard[n_heard] = *f;
    }
    n_heard++;
}

static uint8_t mid[144];  // two FACCH1s of a VCALL
static uint32_t sacch18;

static void frame(uint8_t lich, int flip_symbol, uint8_t out[NXDN_FRAME_SYMS])
{
    nxdn_tx_frame(lich, 0x01, sacch18, mid, out);
    if (flip_symbol >= 0) {
        out[10 + flip_symbol] ^= 2; // the sign: that LICH bit (or the parity) wrong
    }
}

// Two lead frames (the receiver locks on them), the frame under test, a trailer; the frames delivered. The signal
// starts at the preamble: noise before it gives FSW candidates of its own (the correlation is normalised), and the
// receiver's acquisition, not the LICH, is then what is tested (tests/nxdn plan item c6)
static void receive(uint8_t lich, int flip_symbol)
{
    static nxdn_rx rx;
    uint8_t d[NXDN_FRAME_SYMS];

    n_audio = 0;
    n_heard = 0;
    noise_state = 12345u + lich * 16u + (uint32_t)(flip_symbol + 1);
    nxdn_tx_preamble(d);
    modulate(d, NXDN_PREAMBLE_SYMS);
    for (int lead = 0; lead < 2; lead++) {
        frame(NXDN_LICH_FIRST, -1, d);
        modulate(d, NXDN_FRAME_SYMS);
    }
    frame(lich, flip_symbol, d);
    modulate(d, NXDN_FRAME_SYMS);
    frame(NXDN_LICH_FIRST, -1, d);
    modulate(d, NXDN_FRAME_SYMS);
    quiet(800);
    nxdn_rx_init(&rx, on_frame, NULL, false);
    for (int i = 0; i < n_audio; i += 160) {
        nxdn_rx_samples(&rx, &audio[i], (n_audio - i < 160) ? (n_audio - i) : 160);
    }
}

int main(void)
{
    uint8_t msg[10], d[NXDN_FRAME_SYMS];

    nxdn_msg_vcall(msg, 1, 1234, 56);
    nxdn_tx_facch1(msg, mid);
    memcpy(&mid[72], mid, 72);
    sacch18 = 0x2AAAA;

    // PN9: the receiver's table (tables() made it for nxdn_tx_frame()) against the literal one
    tables();
    for (int k = 0; k < PAYLOAD; k++) {
        CHECK(pn[k] == pn_lit(k), "PN9 symbol %d: %d, MMDVMHost %d", k, pn[k], pn_lit(k));
    }

    for (int v = 0; v < N_VECTORS; v++) {
        uint8_t lich = VECTORS[v].lich;
        const char *what = VECTORS[v].what;

        // transmitted: the FSW, then the 8 LICH symbols, then every payload symbol's inversion
        nxdn_tx_frame(lich, 0x01, sacch18, mid, d);
        for (int k = 0; k < 10; k++) {
            CHECK(d[k] == FSW_DIBITS[k], "LICH %02X: FSW symbol %d is %d, expected %d", lich, k, d[k], FSW_DIBITS[k]);
        }
        for (int i = 0; i < 8; i++) {
            int bit = (i < 7) ? ((lich >> (6 - i)) & 1) : VECTORS[v].parity;
            int want = (bit ? 3 : 1) ^ (pn_lit(i) ? 2 : 0);
            CHECK(d[10 + i] == want, "LICH %02X (%s): LICH symbol %d is %d, expected %d", lich, what, i, d[10 + i],
                  want);
        }

        // received: clean, then each LICH symbol wrong in turn
        for (int flip = -1; flip < 8; flip++) {
            receive(lich, flip);
            uint8_t want = (flip >= 0 && flip < 7) ? (uint8_t)(lich ^ (1u << (6 - flip))) : lich;
            bool want_ok = (flip < 0) || (flip >= 4 && flip < 7);
            // the frames sent are the ones with a clean FSW (> 0.95; the noise after them gives one near 0.65): the
            // last three are the second lead frame, the frame under test and the trailer (the first lead frame may go
            // to acquisition)
            int real[MAX_HEARD], n_real = 0;
            for (int i = 0; (i < n_heard) && (i < MAX_HEARD); i++) {
                if (heard[i].fsw_corr > 3900) {
                    real[n_real++] = i;
                }
            }
            int j = (n_real >= 3) ? real[n_real - 2] : -1;
            CHECK((j > 0) && (heard[real[n_real - 3]].lich == NXDN_LICH_FIRST) && heard[real[n_real - 3]].lich_ok,
                  "LICH %02X, symbol %d wrong: no lead frame received before it (%d delivered)", lich, flip, n_heard);
            if (j > 0) {
                CHECK(heard[j].lich == want, "LICH %02X, symbol %d wrong: read %02X, expected %02X", lich, flip,
                      heard[j].lich, want);
                CHECK(heard[j].lich_ok == want_ok, "LICH %02X, symbol %d wrong: parity %s, expected %s", lich, flip,
                      heard[j].lich_ok ? "good" : "bad", want_ok ? "good" : "bad");
                CHECK((heard[j + 1].lich == NXDN_LICH_FIRST) && heard[j + 1].lich_ok,
                      "LICH %02X, symbol %d wrong: the next frame read %02X (%s), expected %02X", lich, flip,
                      heard[j + 1].lich, heard[j + 1].lich_ok ? "good" : "bad", NXDN_LICH_FIRST);
            }
        }
    }

    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("NXDN FSW, LICH and PN9: %d LICH values, all checks passed\n", N_VECTORS);
    return 0;
}
