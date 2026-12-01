/*
 * NXDN's SACCH and FACCH1 channel coding (src/services/nxdn_core.c), on the PC: the transmitter's encoder, then the
 * receiver's decoder (deinterleave, depuncture, Viterbi, CRC). nxdn_core.c is included so its static decoders can
 * be called.
 *
 * Expected (Codex review #20 of the test plan, NXDN TS 1-A 4.5): a clean codeword gives back its message with a good
 * CRC; one transmitted bit wrong, anywhere, is corrected (the K=5 code, punctured to rate 3/5 for the SACCH and 2/3 for
 * FACCH1, keeps a free distance of 3 or more); a valid codeword whose check bits are wrong is decoded but its CRC
 * rejected. Symbols are made levels by TS 1-A Table 3.3-1 (dibit 01 +3, 00 +1, 10 -1, 11 -3), Q8 as the receiver uses.
 */
#include <stdio.h>
#include "../../src/services/nxdn_core.c"

static int failures;

static void dibits_to_q8(const uint8_t *dibits, int n, int16_t *sym)
{
    static const int16_t level[4] = {256, 768, -256, -768}; // +1, +3, -1, -3 in Q8
    for (int i = 0; i < n; i++) {
        sym[i] = level[dibits[i] & 3];
    }
}

/* ---- FACCH1: 80 bits, CRC-12 (0x80F), 72 symbols ---- */

static void facch1_case(const char *name, const uint8_t msg[10])
{
    uint8_t d[72], got[10];
    int16_t sym[72];

    nxdn_tx_facch1(msg, d);
    dibits_to_q8(d, 72, sym);
    if (!facch1(sym, got) || (memcmp(got, msg, 10) != 0)) {
        printf("FAIL FACCH1 %s, clean: not decoded with a good CRC\n", name);
        failures++;
    }
    for (int bit = 0; bit < 144; bit++) { // every transmitted bit, one at a time
        uint8_t e[72];
        memcpy(e, d, sizeof(e));
        e[bit / 2] ^= (uint8_t)((bit & 1) ? 1 : 2); // first bit of a dibit: its sign; second: its magnitude
        dibits_to_q8(e, 72, sym);
        if (!facch1(sym, got) || (memcmp(got, msg, 10) != 0)) {
            printf("FAIL FACCH1 %s, transmitted bit %d wrong: not corrected\n", name, bit);
            failures++;
        }
    }
    // valid FEC, wrong check bits: the CRC worked out with another polynomial, then encoded as usual
    static const uint32_t wrong[2] = {0x80E, 0x00F};
    for (int w = 0; w < 2; w++) {
        uint8_t bits[96];
        for (int i = 0; i < 80; i++) {
            bits[i] = (uint8_t)((msg[i >> 3] >> (7 - (i & 7))) & 1u);
        }
        encode(bits, 80, 12, wrong[w], FACCH1_KEEP, 4, 9, 16, d);
        dibits_to_q8(d, 72, sym);
        bool ok = facch1(sym, got);
        if (memcmp(got, msg, 10) != 0) {
            printf("FAIL FACCH1 %s, CRC polynomial 0x%03lX: the message not decoded\n", name, (unsigned long)wrong[w]);
            failures++;
        }
        if (ok) {
            printf("FAIL FACCH1 %s, CRC polynomial 0x%03lX: the wrong check bits accepted\n", name,
                   (unsigned long)wrong[w]);
            failures++;
        }
    }
}

/* ---- SACCH: SR 8 bits + 18 data bits, CRC-6 (0x27), 30 symbols ---- */

static void sacch_case(uint8_t sr, uint32_t data)
{
    uint8_t d[SACCH_SYMS], got_sr;
    uint32_t got;
    int16_t sym[SACCH_SYMS];

    sacch_encode(sr, data, d);
    dibits_to_q8(d, SACCH_SYMS, sym);
    if (!sacch(sym, &got_sr, &got) || (got_sr != sr) || (got != data)) {
        printf("FAIL SACCH %02X %05lX, clean: not decoded with a good CRC\n", sr, (unsigned long)data);
        failures++;
    }
    for (int bit = 0; bit < 2 * SACCH_SYMS; bit++) {
        uint8_t e[SACCH_SYMS];
        memcpy(e, d, sizeof(e));
        e[bit / 2] ^= (uint8_t)((bit & 1) ? 1 : 2);
        dibits_to_q8(e, SACCH_SYMS, sym);
        if (!sacch(sym, &got_sr, &got) || (got_sr != sr) || (got != data)) {
            printf("FAIL SACCH %02X %05lX, transmitted bit %d wrong: not corrected\n", sr, (unsigned long)data, bit);
            failures++;
        }
    }
    static const uint32_t wrong[2] = {0x26, 0x07};
    for (int w = 0; w < 2; w++) {
        uint8_t bits[36];
        for (int i = 0; i < 8; i++) {
            bits[i] = (uint8_t)((sr >> (7 - i)) & 1u);
        }
        for (int i = 0; i < 18; i++) {
            bits[8 + i] = (uint8_t)((data >> (17 - i)) & 1u);
        }
        encode(bits, 26, 6, wrong[w], SACCH_KEEP, 12, 5, 12, d);
        dibits_to_q8(d, SACCH_SYMS, sym);
        bool ok = sacch(sym, &got_sr, &got);
        if ((got_sr != sr) || (got != data)) {
            printf("FAIL SACCH %02X %05lX, CRC polynomial 0x%02lX: not decoded\n", sr, (unsigned long)data,
                   (unsigned long)wrong[w]);
            failures++;
        }
        if (ok) {
            printf("FAIL SACCH %02X %05lX, CRC polynomial 0x%02lX: the wrong check bits accepted\n", sr,
                   (unsigned long)data, (unsigned long)wrong[w]);
            failures++;
        }
    }
}

int main(void)
{
    uint8_t vcall[10], rel[10];
    static const uint8_t zeros[10], ones[10] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    static const uint8_t pattern[10] = {0xA5, 0x3C, 0x0F, 0xF0, 0x96, 0x69, 0x12, 0x34, 0x56, 0x78};

    tables();
    nxdn_msg_vcall(vcall, NXDN_CALL_GROUP, 1234, 100);
    nxdn_msg_tx_rel(rel, NXDN_CALL_GROUP, 1234, 100);
    facch1_case("VCALL 1234 -> 100", vcall);
    facch1_case("TX_REL 1234 -> 100", rel);
    facch1_case("all zeros", zeros);
    facch1_case("all ones", ones);
    facch1_case("a pattern", pattern);

    sacch_case(0xC5, 0x00000); // structure 3, RAN 5
    sacch_case(0x3D, 0x3FFFF); // structure 0, RAN 61
    sacch_case(0x81, 0x2A5A5);
    sacch_case(0x00, 0x00000);
    sacch_case(0xFF, 0x3FFFF);

    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("NXDN SACCH / FACCH1 coding: all checks passed\n");
    return 0;
}
