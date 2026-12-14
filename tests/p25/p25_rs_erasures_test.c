/*
 * (tests/p25/p25_rs_erasures_test.c, run by tests/p25/test_p25_rs_erasures.py.)
 * The p25 submodule's receiver with words marked P25_DIBIT_ERASED: its Reed-Solomon keeps two checks back when
 * symbols are missing (p25_frame.c rs_decode(): 2 e + erasures <= n - k - 2), for LDU1 (RS(24,12), 10), LDU2
 * (RS(24,16), 6), TDULC (RS(24,12), 10, two symbols a word) and HDU (RS(36,20), 14).
 *
 *   p25_rs_erasures_test limits          at the limit decoded, beyond it refused, with erasures that differ
 *   p25_rs_erasures_test zero_syndrome   erasures that hold a codeword already (a zero syndrome) are held to it too
 *   p25_rs_erasures_test refused_fields  (no check) a refused LDU1's source field, printed
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "p25_fec.h"
#include "p25_frame.h"

#define NAC 0x293

static int failures;

/* got, want: decode()'s result (1 decoded as sent, 0 refused, -1 taken as good but wrong, -2 no unit) */
static void check(const char *what, int got, int want)
{
    if (got == -2) { /* not a known fault's result: a check of its own, so a lost unit never passes as one */
        printf("FAIL unit not received: %s\n", what);
        failures++;
    } else if (got != want) {
        printf("FAIL %s: is %d, expected %d\n", what, got, want);
        failures++;
    }
}

/* a unit's RS words: wlen dibits each, per RS symbols a word; info: the word with the value 1 sent, parity on */
typedef struct {
    int duid, len, wlen, info, parity, words;
} unit_t;

static const unit_t LDU1 = {P25_DUID_LDU1, 864, 5, 11, 12, 24};
static const unit_t LDU2 = {P25_DUID_LDU2, 864, 5, 15, 16, 24};
static const unit_t TDULC = {P25_DUID_TDULC, 216, 12, 5, 6, 12};
static const unit_t HDU = {P25_DUID_HDU, 396, 9, 19, 20, 36};

static int air(int i) /* the air dibit of data dibit i (sync on): a status dibit after every 35 */
{
    return i + i / 35;
}

static int word_at(const unit_t *u, int w) /* the data dibit (sync on) word w starts at */
{
    if (u->duid == P25_DUID_LDU1 || u->duid == P25_DUID_LDU2) {
        return 56 + 144 + 92 * (w / 4) + 5 * (w % 4);
    }
    return 56 + w * u->wlen;
}

/* the unit with the value 1 in its last data symbol (LC source 1, LDU2 key ID 1, HDU talk group 1), all else zero */
static void build(const unit_t *u, uint8_t *a)
{
    static const uint8_t v[9][18];
    p25_lc lc = {0};
    p25_es es = {0};
    lc.bytes[8] = 1;
    es.kid = u->duid == P25_DUID_LDU2;
    if (u->duid == P25_DUID_LDU1 || u->duid == P25_DUID_LDU2) {
        p25_tx_ldu(a, NAC, u->duid, v, &lc, &es, NULL, 0);
    } else if (u->duid == P25_DUID_TDULC) {
        p25_tx_tdulc(a, NAC, &lc, 0);
    } else {
        p25_tx_hdu(a, NAC, &es, 0, 1, 0);
    }
}

enum { KEEP, DIFFER, ZERO };

static void mark(const unit_t *u, uint8_t *a, int w, int how)
{
    for (int j = 0; j < u->wlen; j++) {
        uint8_t *d = &a[air(word_at(u, w) + j)];
        uint8_t v = how == KEEP ? *d : how == DIFFER ? (uint8_t)(*d ^ 1) : 0;
        *d = (uint8_t)(P25_DIBIT_ERASED | v);
    }
}

static void zero_word(const unit_t *u, uint8_t *a, int w) /* the inner code's zero word: a valid word, value 0 */
{
    for (int j = 0; j < u->wlen; j++) {
        a[air(word_at(u, w) + j)] = 0;
    }
}

/* the unit decoded: 1 its RS word good and the payload as sent, 0 refused, -1 good but wrong, -2 no unit */
static int decode(const unit_t *u, const uint8_t *a)
{
    p25_rx r;
    int got = -1;
    p25_rx_init(&r, NAC);
    for (int i = 0; i < u->len; i++) {
        int e = p25_rx_dibit(&r, a[i]);
        if (e >= 0) {
            got = e;
        }
    }
    if (got != u->duid) {
        return -2;
    }
    const p25_frame *f = &r.frame;
    static const uint8_t sent[9] = {0, 0, 0, 0, 0, 0, 0, 0, 1}, mi[9];
    if (u->duid == P25_DUID_HDU) {
        return !f->es.ok ? 0 : (f->tgid == 1 && f->es.kid == 0 && f->es.algid == 0 && f->mfid == 0 && !memcmp(f->es.mi, mi, 9)) ? 1 : -1;
    }
    if (u->duid == P25_DUID_LDU2) {
        return !f->es.ok ? 0 : (f->es.kid == 1 && f->es.algid == 0 && !memcmp(f->es.mi, mi, 9)) ? 1 : -1;
    }
    return !f->lc.ok ? 0 : memcmp(f->lc.bytes, sent, 9) == 0 ? 1 : -1;
}

/* the unit with n parity words marked erased (how), then decoded */
static int erased(const unit_t *u, int n, int how)
{
    uint8_t a[864];
    build(u, a);
    for (int w = u->parity; w < u->parity + n; w++) {
        mark(u, a, w, how);
    }
    return decode(u, a);
}

static void limits(void)
{
    check("LDU1 sent as built: decoded", erased(&LDU1, 0, KEEP), 1);
    check("LDU1 10 erasures that differ: decoded", erased(&LDU1, 10, DIFFER), 1);
    check("LDU1 10 erasures that hold the codeword: decoded", erased(&LDU1, 10, KEEP), 1);
    check("LDU1 11 erasures that differ: refused", erased(&LDU1, 11, DIFFER), 0);
    check("LDU2 6 erasures that differ: decoded", erased(&LDU2, 6, DIFFER), 1);
    check("LDU2 7 erasures that differ: refused", erased(&LDU2, 7, DIFFER), 0);
    check("TDULC 5 words erased that differ: decoded", erased(&TDULC, 5, DIFFER), 1);
    check("TDULC 6 words erased that differ: refused", erased(&TDULC, 6, DIFFER), 0);
    check("HDU 14 erasures that differ: decoded", erased(&HDU, 14, DIFFER), 1);
    check("HDU 15 erasures that differ: refused", erased(&HDU, 15, DIFFER), 0);
    /* an unknown error besides: a valid Hamming word of another value in data word 3 (2 e + erasures) */
    for (int n = 8; n <= 9; n++) {
        uint8_t a[864];
        build(&LDU1, a);
        uint32_t c = p25_hamming10_encode(1);
        for (int j = 0; j < 5; j++) {
            a[air(word_at(&LDU1, 3) + j)] = (uint8_t)((c >> (2 * (4 - j))) & 3);
        }
        for (int w = LDU1.parity; w < LDU1.parity + n; w++) {
            mark(&LDU1, a, w, DIFFER);
        }
        if (n == 8) {
            check("LDU1 8 erasures and 1 error: decoded", decode(&LDU1, a), 1);
        } else {
            check("LDU1 9 erasures and 1 error: refused", decode(&LDU1, a), 0);
        }
    }
}

/* all parity erased as zeros and the word with the 1 sent as the inner code's zero word: the received word is the
   all-zero codeword, so its syndrome is zero, with no check left to tell it from what was sent */
static int zero_codeword(const unit_t *u)
{
    uint8_t a[864];
    build(u, a);
    zero_word(u, a, u->info);
    for (int w = u->parity; w < u->words; w++) {
        mark(u, a, w, ZERO);
    }
    return decode(u, a);
}

static void zero_syndrome(void)
{
    check("LDU1 11 erasures that hold the codeword: refused", erased(&LDU1, 11, KEEP), 0);
    check("LDU1 12 parity erased as zeros, source word zeroed: refused", zero_codeword(&LDU1), 0);
    check("LDU2 7 erasures that hold the codeword: refused", erased(&LDU2, 7, KEEP), 0);
    check("LDU2 8 parity erased as zeros, key ID word zeroed: refused", zero_codeword(&LDU2), 0);
    check("TDULC 6 words erased that hold the codeword: refused", erased(&TDULC, 6, KEEP), 0);
    check("TDULC 6 parity words erased as zeros, source word zeroed: refused", zero_codeword(&TDULC), 0);
    check("HDU 15 erasures that hold the codeword: refused", erased(&HDU, 15, KEEP), 0);
    check("HDU 16 parity erased as zeros, talk group word zeroed: refused", zero_codeword(&HDU), 0);
}

/* not a check: what a refused unit's fields hold (the source word and 10 parity words erased as zeros, 11 in all) */
static void refused_fields(void)
{
    uint8_t a[864];
    p25_rx r;
    build(&LDU1, a);
    for (int w = LDU1.info; w < LDU1.info + 11; w++) {
        mark(&LDU1, a, w, ZERO);
    }
    p25_rx_init(&r, NAC);
    for (int i = 0; i < LDU1.len; i++) {
        p25_rx_dibit(&r, a[i]);
    }
    printf("LDU1 source word and 10 parity words erased: lc.ok=%d lc.src=%u (sent 1)\n", r.frame.lc.ok,
           (unsigned)r.frame.lc.src);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: p25_rs_erasures_test limits|zero_syndrome\n");
        return 2;
    }
    if (strcmp(argv[1], "limits") == 0) {
        limits();
    } else if (strcmp(argv[1], "refused_fields") == 0) {
        refused_fields();
    } else if (strcmp(argv[1], "zero_syndrome") == 0) {
        zero_syndrome();
    } else {
        printf("FAIL no scenario %s\n", argv[1]);
        return 2;
    }
    printf("END %d\n", failures);
    return failures ? 1 : 0;
}
