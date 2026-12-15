/*
 * (tests/p25/p25_build_test.c, run by tests/p25/test_p25_build.py.)
 * The call p25_build writes (the p25 submodule's c/test/p25_build.c), read back through p25_rx_dibit(): whole LDU
 * pairs of 18 voice frames, the last pair padded. Every frame's last bit, u7's sync bit, alternates (TIA-102.BAAA-B
 * section 3, BABA-A section 6.5).
 *
 *   p25_build_test sync   inputs of 0 to 36 frames, either phase: the bit alternates through the padding
 *   p25_build_test rest   the input's frames come back as given; the padding has the last one's other 87 bits
 */
#include <stdio.h>

#define main p25_build_main
#define printf(...) ((void)0) /* its line about each call */
#include "p25_build.c"
#undef printf
#undef main

#define MOST 36

static int failures;
static uint8_t given[MOST][88], sent[MOST + 18][88];

static void check_int(const char *what, int got, int want)
{
    if (got != want) {
        printf("FAIL %s: is %d, expected %d\n", what, got, want);
        failures++;
    }
}

/* n frames, the first with the sync bit phase, through p25_build into sent[]: how many came out */
static int call(const char *scenario, int n, int phase)
{
    char in[40], out[40], name[] = "p25_build";
    snprintf(in, sizeof(in), "p25_build_test_%s.in", scenario); /* the two may run at once */
    snprintf(out, sizeof(out), "p25_build_test_%s.out", scenario);
    char *argv[] = {name, in, out, NULL};
    uint32_t x = 1;
    FILE *f = fopen(in, "wb");
    if (!f) {
        return -1;
    }
    for (int k = 0; k < n; k++) {
        uint8_t packed[11] = {0};
        for (int i = 0; i < 88; i++) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            given[k][i] = (uint8_t)(i == 87 ? (k + phase) & 1 : x & 1);
            packed[i >> 3] |= (uint8_t)(given[k][i] << (7 - (i & 7)));
        }
        fwrite(packed, 1, sizeof(packed), f);
    }
    fclose(f);
    if (p25_build_main(3, argv) != 0 || !(f = fopen(out, "rb"))) {
        return -1;
    }
    static p25_rx rx;
    int c, got = 0;
    p25_rx_init(&rx, P25_NAC_ANY);
    while ((c = fgetc(f)) != EOF) {
        for (int s = 6; s >= 0; s -= 2) {
            int duid = p25_rx_dibit(&rx, (uint8_t)(c >> s & 3));
            if (duid != P25_DUID_LDU1 && duid != P25_DUID_LDU2) {
                continue;
            }
            for (int k = 0; k < 9 && got < MOST + 18; k++) {
                imbe_errors e;
                imbe_decode_frame(rx.frame.imbe[k], sent[got++], &e);
            }
        }
    }
    fclose(f);
    remove(in);
    remove(out);
    return got;
}

int main(int argc, char **argv)
{
    const char *s = argc > 1 ? argv[1] : "";
    int sync = strcmp(s, "sync") == 0, wrong = 0;
    if (!sync && strcmp(s, "rest") != 0) {
        printf("FAIL no scenario %s (sync|rest)\n", s);
        return 2;
    }
    for (int n = 0; n <= MOST; n++) {
        for (int phase = 0; phase < (n ? 2 : 1); phase++) {
            static const uint8_t zero[88];
            int got = call(s, n, phase), bad = 0;
            check_int("frames sent", got, n ? (n + 17) / 18 * 18 : 18);
            for (int k = 0; k < got; k++) {
                if (sync) {
                    bad |= sent[k][87] != ((k + phase) & 1);
                } else {
                    const uint8_t *want = !n ? zero : given[k < n ? k : n - 1];
                    bad |= memcmp(sent[k], want, 87) != 0 || (k < n && sent[k][87] != want[87]);
                }
            }
            wrong += bad;
        }
    }
    check_int(sync ? "calls whose sync bit stops alternating, of 73" : "calls with other bits wrong, of 73", wrong, 0);
    printf("END %d\n", failures);
    return failures ? 1 : 0;
}
