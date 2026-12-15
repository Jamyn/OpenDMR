/*
 * (tests/p25/p25_lsd_test.c, run by tests/p25/test_p25_lsd.py.)
 * The low speed data p25_tx_ldu() sends (the p25 submodule's p25_frame.c): two octets an LDU, each with the 8 parity
 * bits of the (16,8,5) shortened cyclic code, g(x) = x^8 + x^5 + x^4 + x^3 + 1 (TIA-102.BAAA-A section 5.6).
 *
 *   p25_lsd_test parity   every octet in both places, LDU1 and LDU2: its 16 bits are a codeword
 *   p25_lsd_test code     the check itself: its 256 codewords are 5 bits or more apart
 *   p25_lsd_test rest     the octets read back as sent, nothing else in the LDU moves with them, NULL is two zeros
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "p25_frame.h"

#define NAC 0x293
#define LEN 864
#define LSD (56 + 696) /* the data dibit (sync on) the first octet starts at; 8 dibits a codeword */

static int failures;

static void check_int(const char *what, int got, int want)
{
    if (got != want) {
        printf("FAIL %s: is %d, expected %d\n", what, got, want);
        failures++;
    }
}

static int air(int i) /* the air dibit of data dibit i: a status dibit after every 35 */
{
    return i + i / 35;
}

/* what is left of a 16-bit word divided by g(x): 0 for a codeword */
static unsigned remainder16(unsigned w)
{
    for (int i = 15; i >= 8; i--) {
        if (w >> i & 1) {
            w ^= 0x139u << (i - 8);
        }
    }
    return w;
}

static int weight(unsigned w)
{
    int n = 0;
    for (; w; w &= w - 1) {
        n++;
    }
    return n;
}

static void build(uint8_t *a, int duid, const uint8_t *lsd)
{
    uint8_t v[9][18];
    p25_lc lc = {0};
    p25_es es = {0};
    for (int i = 0; i < 9 * 18; i++) {
        v[i / 18][i % 18] = (uint8_t)(i * 37 + 11);
    }
    lc.bytes[8] = 1;
    es.algid = P25_ALGID_CLEAR;
    check_int("LDU length", p25_tx_ldu(a, NAC, duid, (const uint8_t(*)[18])v, &lc, &es, lsd, 2), LEN);
}

static unsigned word(const uint8_t *a, int which)
{
    unsigned w = 0;
    for (int j = 0; j < 8; j++) {
        w = w << 2 | a[air(LSD + 8 * which + j)];
    }
    return w;
}

static const int DUID[2] = {P25_DUID_LDU1, P25_DUID_LDU2};

static void parity(void)
{
    int bad = 0;
    for (int d = 0; d < 2; d++) {
        for (int x = 0; x < 256; x++) {
            uint8_t a[LEN], lsd[2] = {(uint8_t)x, (uint8_t)(255 - x)};
            build(a, DUID[d], lsd);
            for (int w = 0; w < 2; w++) {
                bad += remainder16(word(a, w)) != 0;
            }
        }
    }
    check_int("low speed data words that aren't codewords, of 1024", bad, 0);
}

static void code(void)
{
    int n = 0, least = 16;
    for (unsigned w = 1; w < 65536; w++) {
        if (remainder16(w) == 0) {
            n++;
            least = weight(w) < least ? weight(w) : least;
        }
    }
    check_int("codewords besides zero", n, 255);
    check_int("least distance", least, 5);
}

static void rest(void)
{
    for (int d = 0; d < 2; d++) {
        uint8_t zero[LEN], a[LEN];
        static const uint8_t none[2];
        build(zero, DUID[d], none);
        build(a, DUID[d], NULL);
        check_int("NULL and two zeros differ", memcmp(zero, a, LEN) != 0, 0);
        check_int("the zero octets' words", (int)(word(zero, 0) | word(zero, 1)), 0);
        int octets = 0, moved = 0;
        for (int x = 0; x < 256; x++) {
            uint8_t lsd[2] = {(uint8_t)x, (uint8_t)(255 - x)};
            build(a, DUID[d], lsd);
            octets += word(a, 0) >> 8 != lsd[0] || word(a, 1) >> 8 != lsd[1];
            for (int i = 0; i < LEN; i++) {
                moved += a[i] != zero[i] && (i < air(LSD) || i > air(LSD + 15));
            }
            static p25_rx r;
            int got = -1;
            p25_rx_init(&r, NAC);
            for (int i = 0; i < LEN; i++) {
                int e = p25_rx_dibit(&r, a[i]);
                got = e >= 0 ? e : got;
            }
            octets += got != DUID[d] || memcmp(r.frame.lsd, lsd, 2) != 0;
        }
        check_int("octets not sent or received as given", octets, 0);
        check_int("dibits elsewhere that move with them", moved, 0);
    }
}

int main(int argc, char **argv)
{
    const char *s = argc > 1 ? argv[1] : "";
    if (strcmp(s, "parity") == 0) {
        parity();
    } else if (strcmp(s, "code") == 0) {
        code();
    } else if (strcmp(s, "rest") == 0) {
        rest();
    } else {
        printf("FAIL no scenario %s (parity|code|rest)\n", s);
        return 2;
    }
    printf("END %d\n", failures);
    return failures ? 1 : 0;
}
