// DMR layer 2 (src/services/dmr_l2.c) beyond the Full LC of tests/dmr/lc_test.c: the SYNC patterns, the EMB, the TACT,
// the voice burst layout, the embedded LC with its checksum, CRC-CCITT with the CSBK and data header masks, the
// message CRC-32, and the decoders' limits. The vectors come from tests/tx_core/make_l2_vectors.py (ETSI TS 102 361-1,
// without the firmware).
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "dmr_l2.h"

static int failures;

static void check(bool ok, const char *fmt, ...)
{
    va_list ap;

    if (ok) {
        return;
    }
    va_start(ap, fmt);
    printf("FAIL ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    failures++;
}

static int get_bit(const uint8_t *b, int i)
{
    return (b[i >> 3] >> (7 - (i & 7))) & 1;
}

static void flip(uint8_t *b, int i)
{
    b[i >> 3] ^= (uint8_t)(0x80 >> (i & 7));
}

static uint32_t bits_of(const uint8_t *b, int from, int n)
{
    uint32_t v = 0;

    for (int i = 0; i < n; i++) {
        v = (v << 1) | (uint32_t)get_bit(b, from + i);
    }
    return v;
}

static void frag_bytes(uint32_t f, uint8_t out[4])
{
    out[0] = (uint8_t)(f >> 24), out[1] = (uint8_t)(f >> 16), out[2] = (uint8_t)(f >> 8), out[3] = (uint8_t)f;
}

static uint32_t lcg = 12345;
static uint32_t rnd(void)
{
    lcg = lcg * 1103515245u + 12345u;
    return lcg >> 8;
}

/* The SYNC patterns (Table 9.2) */

static const uint64_t SYNC[9] = {0,
                                 0x755FD7DF75F7ULL, 0xDFF57D75DF5DULL, 0x7F7D5DD57DFDULL, 0xD5D7F77FD757ULL,
                                 0x5D577F7757FFULL, 0xF7FDD5DDFD55ULL, 0x7DFFD5F55D5FULL, 0xD7557F5FF7F5ULL};

static void sync(void)
{
    for (int k = 1; k < DMR_SYNC_KINDS; k++) {
        check(dmr_sync_word[k] == SYNC[k], "SYNC %d is %04x%08x", k, (unsigned)(dmr_sync_word[k] >> 32),
              (unsigned)dmr_sync_word[k]);
        check(dmr_sync_kind(SYNC[k], 0) == k, "SYNC %d not found exactly", k);
        // voice and data are each other's symbol-wise complement: +3 (01) and -3 (11) swapped in each dibit
        if (k & 1) {
            check((SYNC[k] ^ SYNC[k + 1]) == 0xAAAAAAAAAAAAULL, "SYNC %d and %d not complements", k, k + 1);
        }
        uint64_t w = SYNC[k];
        for (int e = 0; e < 5; e++) {
            w ^= 1ULL << ((e * 11 + k) % 48);
        }
        check(dmr_sync_kind(w, 5) == k && dmr_sync_kind(w, 4) == DMR_SYNC_NONE, "SYNC %d with 5 errors", k);
        check(DMR_SYNC_IS_VOICE(k) == (k & 1) && DMR_SYNC_IS_DATA(k) == !(k & 1), "SYNC %d voice / data", k);
    }
    check(dmr_sync_kind(0, 10) == DMR_SYNC_NONE && dmr_sync_kind(0x555555555555ULL, 3) == DMR_SYNC_NONE,
          "noise taken for a SYNC");
    // the middle 48 bits of a burst are bits 108 - 155
    uint8_t b[DMR_BURST_BYTES];
    memset(b, 0, sizeof(b));
    for (int i = 108; i < 156; i++) {
        if ((SYNC[DMR_SYNC_MS_DATA] >> (155 - i)) & 1) {
            flip(b, i);
        }
    }
    check(dmr_burst_middle(b) == SYNC[DMR_SYNC_MS_DATA], "the burst's middle not bits 108 - 155");
}

/* EMB: QR (16,7,6) */

static const struct {
    uint8_t cc, pi, lcss;
    uint16_t word;
} EMBS[] = {{0, 0, 0, 0x0000}, {1, 0, 1, 0x1391}, {15, 1, 3, 0xFE5B}, {7, 0, 2, 0x75AE}, {10, 1, 0, 0xA831}};

static void emb(void)
{
    uint8_t ambe[3][DMR_AMBE_BYTES], b[DMR_BURST_BYTES], frag[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    uint8_t cc, pi, lcss;

    memset(ambe, 0x5A, sizeof(ambe));
    for (size_t i = 0; i < sizeof(EMBS) / sizeof(EMBS[0]); i++) {
        dmr_burst_voice_emb(b, ambe, EMBS[i].cc, EMBS[i].pi, EMBS[i].lcss, frag);
        uint32_t w = (bits_of(b, 108, 8) << 8) | bits_of(b, 148, 8);
        check(w == EMBS[i].word, "EMB %u/%u/%u sent as %04x, expected %04x", EMBS[i].cc, EMBS[i].pi, EMBS[i].lcss,
              (unsigned)w, EMBS[i].word);
        check(dmr_emb(b, &cc, &pi, &lcss) && cc == EMBS[i].cc && pi == EMBS[i].pi && lcss == EMBS[i].lcss,
              "EMB %04x decoded wrong", EMBS[i].word);
    }
    // every EMB: up to 2 bit errors corrected, 3 refused (distance 6)
    for (int v = 0; v < 128; v++) {
        dmr_burst_voice_emb(b, ambe, (uint8_t)(v >> 3), (uint8_t)((v >> 2) & 1), (uint8_t)(v & 3), frag);
        static const int pos[16] = {108, 109, 110, 111, 112, 113, 114, 115, 148, 149, 150, 151, 152, 153, 154, 155};
        for (int i = 0; i < 16; i++) {
            for (int j = i; j < 16; j++) {
                uint8_t e[DMR_BURST_BYTES];

                memcpy(e, b, sizeof(e));
                flip(e, pos[i]);
                if (j != i) {
                    flip(e, pos[j]);
                }
                bool ok = dmr_emb(e, &cc, &pi, &lcss);
                if (!ok || (((cc << 3) | (pi << 2) | lcss) != v)) {
                    check(false, "EMB %d with errors at %d, %d not corrected", v, pos[i], pos[j]);
                    return;
                }
                for (int k = j + 1; (k < 16) && (j != i); k++) {
                    flip(e, pos[k]);
                    if (dmr_emb(e, &cc, &pi, &lcss)) {
                        check(false, "EMB %d with 3 errors (%d, %d, %d) accepted", v, pos[i], pos[j], pos[k]);
                        return;
                    }
                    flip(e, pos[k]);
                }
            }
        }
    }
}

/* Slot Type: Golay (20,8): up to 3 errors corrected */

static void slot_type(void)
{
    uint8_t info[12] = {0}, b[DMR_BURST_BYTES];
    static const int pos[20] = {98, 99, 100, 101, 102, 103, 104, 105, 106, 107,
                                156, 157, 158, 159, 160, 161, 162, 163, 164, 165};
    uint8_t cc, dt;

    for (int v = 0; v < 256; v += 17) {
        dmr_burst_data(b, info, (uint8_t)(v >> 4), (uint8_t)(v & 15), DMR_SYNC_BS_DATA);
        for (int i = 0; i < 20; i++) {
            for (int j = i + 1; j < 20; j++) {
                for (int k = j + 1; k < 20; k++) {
                    uint8_t e[DMR_BURST_BYTES];

                    memcpy(e, b, sizeof(e));
                    flip(e, pos[i]), flip(e, pos[j]), flip(e, pos[k]);
                    if (!dmr_slot_type(e, &cc, &dt) || (((cc << 4) | dt) != v)) {
                        check(false, "Slot Type %02x with errors at %d %d %d not corrected", v, pos[i], pos[j], pos[k]);
                        return;
                    }
                    // a fourth: past what it corrects, so never "corrected" back (distance 7: it may land on another)
                    for (int l = k + 1; l < 20; l += 3) {
                        flip(e, pos[l]);
                        if (dmr_slot_type(e, &cc, &dt) && (((cc << 4) | dt) == v)) {
                            check(false, "Slot Type %02x with 4 errors taken as good", v);
                            return;
                        }
                        flip(e, pos[l]);
                    }
                }
            }
        }
    }
}

/* TACT: Hamming (7,4,3) in the CACH */

static const uint32_t CACHS[16] = {0x000000, 0x000822, 0x008220, 0x008A02, 0x080222, 0x080A00, 0x088002, 0x088820,
                                   0x800202, 0x800A20, 0x808022, 0x808800, 0x880020, 0x880802, 0x888200, 0x888A22};

static void tact(void)
{
    static const int tact_bits[7] = {23, 19, 15, 11, 9, 5, 1};
    uint8_t at, tc, lcss;

    for (int v = 0; v < 16; v++) {
        // the 17 payload bits don't matter
        uint32_t c = CACHS[v] | (0x5A5A5A & ~0x888A22u);
        check(dmr_tact(c, &at, &tc, &lcss) && ((at << 3) | (tc << 2) | lcss) == v, "TACT %d from %06x", v,
              (unsigned)c);
        for (int i = 0; i < 7; i++) {
            check(dmr_tact(c ^ (1u << tact_bits[i]), &at, &tc, &lcss) && ((at << 3) | (tc << 2) | lcss) == v,
                  "TACT %d with bit %d wrong not corrected", v, tact_bits[i]);
        }
    }
}

/* The voice burst: frames 1 and 2 (to bit 107), the middle 48 bits, frames 2 and 3 */

static void voice(void)
{
    uint8_t ambe[3][DMR_AMBE_BYTES], out[3][DMR_AMBE_BYTES], b[DMR_BURST_BYTES], frag[4] = {0x12, 0x34, 0x56, 0x78};

    for (int f = 0; f < 3; f++) {
        for (int i = 0; i < DMR_AMBE_BYTES; i++) {
            ambe[f][i] = (uint8_t)rnd();
        }
    }
    dmr_burst_voice_sync(b, ambe, DMR_SYNC_MS_VOICE);
    for (int i = 0; i < 216; i++) {
        int at = (i < 108) ? i : (i + 48);
        check(get_bit(b, at) == get_bit(ambe[i / 72], i % 72), "AMBE bit %d not at burst bit %d", i, at);
    }
    check(dmr_burst_middle(b) == SYNC[DMR_SYNC_MS_VOICE], "the voice SYNC not in the middle");
    dmr_voice_frames(b, out);
    check(memcmp(out, ambe, sizeof(out)) == 0, "the frames not read back");

    dmr_burst_voice_emb(b, ambe, 3, 0, DMR_LCSS_CONT, frag);
    uint8_t got[4];
    dmr_embedded(b, got);
    check(memcmp(got, frag, 4) == 0 && bits_of(b, 116, 32) == 0x12345678u, "the embedded bits not at 116 - 147");
    dmr_voice_frames(b, out);
    check(memcmp(out, ambe, sizeof(out)) == 0, "the frames of an EMB burst not read back");
}

/* The embedded LC */

static const struct {
    uint8_t lc[9];
    uint32_t frags[4];
} EMB_LCS[] = {
    {{0x00, 0x00, 0x00, 0x00, 0x00, 0x5B, 0x2F, 0x52, 0x32}, {0x060C0C05, 0x0A0F0005, 0x0A112D03, 0x14352433}},
    {{0x03, 0x00, 0x20, 0x2F, 0x52, 0x32, 0x23, 0xDB, 0xB1}, {0x0A1B0614, 0x2E06B1E4, 0x2D2233CC, 0x99CF5F87}},
    {{0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}, {0x1E1E3F3F, 0x3F3F3F3F, 0x3F3F173F, 0x1E171736}},
    {{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, {0x00000000, 0x00000000, 0x00000000, 0x00000000}},
};
// the first, its checksum one more (a valid matrix, a wrong checksum)
static const uint32_t BAD_CHECKSUM[4] = {0x060C0C05, 0x0A0F0005, 0x0A112E03, 0x14362730};

static bool feed(dmr_emb_lc *e, uint8_t frags[4][4], uint8_t lc[9])
{
    static const uint8_t order[4] = {DMR_LCSS_FIRST, DMR_LCSS_CONT, DMR_LCSS_CONT, DMR_LCSS_LAST};
    bool done = false;

    for (int i = 0; i < 4; i++) {
        bool r = dmr_emb_lc_add(e, order[i], frags[i], lc);
        check(i == 3 || !r, "an LC given after %d fragments", i + 1);
        done = r;
    }
    return done;
}

static void emb_lc(void)
{
    uint8_t frags[4][4], lc[9];
    dmr_emb_lc e;

    dmr_emb_lc_reset(&e);
    for (size_t v = 0; v < sizeof(EMB_LCS) / sizeof(EMB_LCS[0]); v++) {
        dmr_emb_lc_make(EMB_LCS[v].lc, frags);
        for (int i = 0; i < 4; i++) {
            uint8_t want[4];

            frag_bytes(EMB_LCS[v].frags[i], want);
            check(memcmp(frags[i], want, 4) == 0, "LC %u fragment %d sent as %02x%02x%02x%02x, expected %08x",
                  (unsigned)v, i, frags[i][0], frags[i][1], frags[i][2], frags[i][3], (unsigned)EMB_LCS[v].frags[i]);
            frag_bytes(EMB_LCS[v].frags[i], frags[i]);
        }
        memset(lc, 0xEE, sizeof(lc));
        check(feed(&e, frags, lc) && memcmp(lc, EMB_LCS[v].lc, 9) == 0, "LC %u not received", (unsigned)v);
    }
    dmr_lc_t p;
    dmr_lc_parse(EMB_LCS[1].lc, &p);
    check(p.flco == DMR_FLCO_UNIT && p.fid == 0 && p.options == 0x20 && p.dst == 3101234 && p.src == 2350001,
          "LC fields %u %u %02x %u %u", p.flco, p.fid, p.options, (unsigned)p.dst, (unsigned)p.src);

    // a valid matrix with a wrong checksum: refused
    for (int i = 0; i < 4; i++) {
        frag_bytes(BAD_CHECKSUM[i], frags[i]);
    }
    check(!feed(&e, frags, lc), "an LC with a wrong checksum accepted");

    // one wrong bit in rows 0 - 6 corrected; in the parity row (7) refused; two in a row refused
    for (int t = 0; t < 128; t++) {
        for (int i = 0; i < 4; i++) {
            frag_bytes(EMB_LCS[0].frags[i], frags[i]);
        }
        flip(frags[t / 32], t % 32);
        bool ok = feed(&e, frags, lc);
        if ((t % 8) == 7) {
            check(!ok, "a wrong column parity bit (%d) accepted", t);
        } else {
            check(ok && memcmp(lc, EMB_LCS[0].lc, 9) == 0, "one wrong bit (%d) not corrected", t);
        }
        int u = t + 8; // the same row, the next column
        if ((t % 8) != 7 && u < 128) {
            flip(frags[u / 32], u % 32);
            check(!feed(&e, frags, lc), "two wrong bits in a row (%d, %d) accepted", t, u);
        }
    }

    // the order of the fragments: a first, two continuations, a last
    for (int i = 0; i < 4; i++) {
        frag_bytes(EMB_LCS[0].frags[i], frags[i]);
    }
    dmr_emb_lc_reset(&e);
    check(!dmr_emb_lc_add(&e, DMR_LCSS_CONT, frags[1], lc) && !dmr_emb_lc_add(&e, DMR_LCSS_LAST, frags[3], lc),
          "fragments without a first accepted");
    check(!dmr_emb_lc_add(&e, DMR_LCSS_FIRST, frags[0], lc) && !dmr_emb_lc_add(&e, DMR_LCSS_LAST, frags[3], lc),
          "a last as the second fragment accepted");
    check(!dmr_emb_lc_add(&e, DMR_LCSS_CONT, frags[2], lc), "a continuation after a refused LC accepted");
    // the right fragments, the second flagged last (a burst lost): not one LC
    dmr_emb_lc_add(&e, DMR_LCSS_FIRST, frags[0], lc);
    dmr_emb_lc_add(&e, DMR_LCSS_LAST, frags[1], lc);
    dmr_emb_lc_add(&e, DMR_LCSS_CONT, frags[2], lc);
    check(!dmr_emb_lc_add(&e, DMR_LCSS_LAST, frags[3], lc), "an LC with a last as its second fragment accepted");
    dmr_emb_lc_add(&e, DMR_LCSS_FIRST, frags[0], lc);
    dmr_emb_lc_add(&e, DMR_LCSS_CONT, frags[1], lc);
    dmr_emb_lc_add(&e, DMR_LCSS_CONT, frags[2], lc);
    check(!dmr_emb_lc_add(&e, DMR_LCSS_CONT, frags[3], lc), "a fourth fragment not last accepted");
    check(!dmr_emb_lc_add(&e, DMR_LCSS_LAST, frags[3], lc), "a last after a refused fourth accepted");
    dmr_emb_lc_add(&e, DMR_LCSS_FIRST, frags[0], lc);
    dmr_emb_lc_add(&e, DMR_LCSS_CONT, frags[1], lc);
    check(!dmr_emb_lc_add(&e, DMR_LCSS_SINGLE, frags[2], lc), "a single fragment taken into an LC");
    check(!dmr_emb_lc_add(&e, DMR_LCSS_LAST, frags[3], lc), "an LC broken by a single fragment completed");
    // a first in the middle starts over
    dmr_emb_lc_add(&e, DMR_LCSS_FIRST, frags[1], lc);
    dmr_emb_lc_add(&e, DMR_LCSS_CONT, frags[2], lc);
    check(feed(&e, frags, lc) && memcmp(lc, EMB_LCS[0].lc, 9) == 0, "a new first didn't start the LC over");
}

/* CRC-CCITT and CRC-32 */

static const struct {
    uint8_t d[10];
    uint16_t csbk, header;
} CCITT[] = {
    {{0xBD, 0x00, 0x80, 0x00, 0x2F, 0x51, 0x32, 0x00, 0x00, 0x5B}, 0x0338, 0x6A51},
    {{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, 0x5A5A, 0x3333},
    {{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}, 0x1D82, 0x74EB},
};

static const struct {
    int n;
    uint8_t d[8];
    uint32_t crc;
} CRC32S[] = {
    {8, {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08}, 0x1DF925E2},
    {5, {0x48, 0x65, 0x6C, 0x6C, 0x6F}, 0xE6FAB82E},
    {1, {0x5A}, 0x571D7DD1},
    {3, {0xFF, 0x00, 0x7E}, 0x6B16A490},
};

static void crc(void)
{
    uint8_t out[12];

    for (size_t i = 0; i < sizeof(CCITT) / sizeof(CCITT[0]); i++) {
        dmr_crc_ccitt_make(CCITT[i].d, DMR_MASK_CSBK, out);
        check(memcmp(out, CCITT[i].d, 10) == 0 && out[10] == (CCITT[i].csbk >> 8) && out[11] == (uint8_t)CCITT[i].csbk,
              "CSBK %u: CRC %02x%02x, expected %04x", (unsigned)i, out[10], out[11], CCITT[i].csbk);
        check(dmr_crc_ccitt_check(out, DMR_MASK_CSBK) && !dmr_crc_ccitt_check(out, DMR_MASK_DATA_HEADER),
              "CSBK %u: its mask not told apart", (unsigned)i);
        for (int b = 0; b < 96; b++) {
            flip(out, b);
            check(!dmr_crc_ccitt_check(out, DMR_MASK_CSBK), "CSBK %u with bit %d wrong accepted", (unsigned)i, b);
            flip(out, b);
        }
        dmr_crc_ccitt_make(CCITT[i].d, DMR_MASK_DATA_HEADER, out);
        check(out[10] == (CCITT[i].header >> 8) && out[11] == (uint8_t)CCITT[i].header, "data header %u: CRC %02x%02x",
              (unsigned)i, out[10], out[11]);
        check(dmr_crc_ccitt_check(out, DMR_MASK_DATA_HEADER), "data header %u refused", (unsigned)i);
    }
    for (size_t i = 0; i < sizeof(CRC32S) / sizeof(CRC32S[0]); i++) {
        uint32_t got = dmr_crc32(CRC32S[i].d, CRC32S[i].n);
        check(got == CRC32S[i].crc, "CRC-32 %u: %08x, expected %08x", (unsigned)i, (unsigned)got,
              (unsigned)CRC32S[i].crc);
    }
}

/* The decoders' limits: BPTC (196,96) and RS (12,9) */

// Where burst bit i (0 - 195 without the middle) sits in the BPTC matrix: encoded bit m goes to (m * 181) mod 196, m 1
// .. 195 the 13 rows of 15 after R(3)
static void matrix_place(int i, int *row, int *col)
{
    for (int m = 1; m < 196; m++) {
        if (((m * 181) % 196) == i) {
            *row = (m - 1) / 15;
            *col = (m - 1) % 15;
            return;
        }
    }
    *row = *col = -1; // R(3): no row nor column
}

static void limits(void)
{
    uint8_t info[12], b[DMR_BURST_BYTES], out[12], lc9[9], lc12[12];
    int refused = 0, wrong = 0;

    for (int i = 0; i < 12; i++) {
        info[i] = (uint8_t)(i * 37 + 5);
    }
    dmr_burst_data(b, info, 1, DMR_DT_CSBK, DMR_SYNC_BS_DATA);
    check(dmr_bptc196(b, out) && memcmp(out, info, 12) == 0, "a clean burst not decoded");
    // heavy noise: never a wrong block given as good... too much to ask of BPTC alone (the CRC is there for that), but
    // most are refused and it ends
    for (int trial = 0; trial < 400; trial++) {
        uint8_t e[DMR_BURST_BYTES];

        memcpy(e, b, sizeof(e));
        for (int n = 0; n < 12 + trial % 30; n++) {
            int at = (int)(rnd() % 196);
            flip(e, (at < 98) ? at : (at + 68));
        }
        if (!dmr_bptc196(e, out)) {
            refused++;
        } else if (memcmp(out, info, 12) != 0) {
            wrong++;
        }
    }
    check(refused > 300, "only %d of 400 noisy bursts refused (%d decoded wrong)", refused, wrong);
    // one wrong bit anywhere: corrected
    for (int i = 0; i < 196; i++) {
        uint8_t e[DMR_BURST_BYTES];

        memcpy(e, b, sizeof(e));
        flip(e, (i < 98) ? i : (i + 68));
        check(dmr_bptc196(e, out) && memcmp(out, info, 12) == 0, "burst bit %d wrong not corrected", i);
    }
    // two: never decoded into other data; refused only when both fall in one column with one in its parity rows (9 -
    // 12: the rows and columns decoded in turn, as MMDVMHost's BPTC19696, leave those rows' own code unused)
    for (int i = 0; i < 196; i++) {
        for (int j = i + 1; j < 196; j++) {
            uint8_t e[DMR_BURST_BYTES];
            int ri, ci, rj, cj;

            memcpy(e, b, sizeof(e));
            flip(e, (i < 98) ? i : (i + 68));
            flip(e, (j < 98) ? j : (j + 68));
            matrix_place(i, &ri, &ci);
            matrix_place(j, &rj, &cj);
            bool ok = dmr_bptc196(e, out);
            if (ok && memcmp(out, info, 12) != 0) {
                check(false, "burst bits %d and %d wrong: decoded into other data", i, j);
                return;
            }
            if (!ok && !((ci == cj) && (ci >= 0) && ((ri >= 9) || (rj >= 9)))) {
                check(false, "burst bits %d and %d wrong (row %d col %d, row %d col %d): refused", i, j, ri, ci, rj, cj);
                return;
            }
        }
    }

    // RS (12,9): any single wrong byte corrected; two refused, never "corrected" into another LC
    dmr_lc_make(lc9, DMR_FLCO_GROUP, 0, 91, 3101234);
    dmr_full_lc_make(lc9, DMR_MASK_VOICE_LC_HEADER, lc12);
    int accepted = 0;
    for (int i = 0; i < 12; i++) {
        for (int j = i + 1; j < 12; j++) {
            for (int x = 1; x < 256; x += 51) {
                uint8_t e[12];

                memcpy(e, lc12, 12);
                e[i] ^= (uint8_t)x;
                e[j] ^= (uint8_t)(x * 7 + 1);
                accepted += dmr_full_lc_check(e, DMR_MASK_VOICE_LC_HEADER);
            }
        }
    }
    check(accepted == 0, "%d double byte errors accepted", accepted);
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*run)(void);
    } scenarios[] = {
        {"sync", sync}, {"emb", emb}, {"slot_type", slot_type}, {"tact", tact},     {"voice", voice},
        {"emb_lc", emb_lc}, {"crc", crc}, {"limits", limits},
    };

    if (argc != 2) {
        printf("usage: %s <scenario>\n", argv[0]);
        return 2;
    }
    for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        if (strcmp(argv[1], scenarios[i].name) == 0) {
            scenarios[i].run();
            return failures ? 1 : 0;
        }
    }
    printf("unknown scenario %s\n", argv[1]);
    return 2;
}
