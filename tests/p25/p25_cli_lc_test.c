/*
 * (tests/p25/p25_cli_lc_test.c, run by tests/p25/test_p25_cli_lc.py.)
 * The link control p25_cli prints (the p25 submodule's c/test/p25_cli.c) for an LDU1 and a TDULC sent by p25_tx_ldu()
 * and p25_tx_tdulc(). Only two messages have the talkgroup / unit and the source it names: group voice (LCO 0) and
 * unit to unit (LCO 3), in the explicit format (SF 0) with the standard MFID (TIA-102.AABF-D sections 7.1 to 7.3).
 *
 *   p25_cli_lc_test other   a channel update, the same octets as a call but for the format, the LCO, the MFID or the
 *                           encryption, and a call received with too many errors: no talkgroup, unit or source
 *   p25_cli_lc_test calls   group and unit to unit calls: the whole text as it always was
 */
#include <stdarg.h>
#include <stdio.h>

static char said[4096];

static void say(const char *format, ...)
{
    size_t n = 0;
    while (said[n]) {
        n++;
    }
    va_list a;
    va_start(a, format);
    vsnprintf(said + n, sizeof(said) - n, format, a);
    va_end(a);
}

#define main p25_cli_main
#define printf say
#include "p25_cli.c"
#undef printf
#undef main

#define NAC 0x293

static int failures;

/* what p25_cli says of the LC: from "LC " to "  fec". wrong: a TDULC's LC from its fourth word on is noise */
static const char *lc_text(const char *scenario, const uint8_t bytes[9], int duid, int wrong)
{
    static uint8_t air[864], voice[9][18];
    char in[40], name[] = "p25_cli";
    char *argv[] = {name, in, NULL};
    p25_lc lc = {0};
    memcpy(lc.bytes, bytes, 9);
    int n = duid == P25_DUID_TDULC ? p25_tx_tdulc(air, NAC, &lc, 2)
                                   : p25_tx_ldu(air, NAC, duid, (const uint8_t(*)[18])voice, &lc, NULL, NULL, 2);
    uint32_t x = 1;
    for (int i = 94; wrong && i < n; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        air[i] = x & 3;
    }
    snprintf(in, sizeof(in), "p25_cli_lc_test_%s.in", scenario); /* the two may run at once */
    FILE *f = fopen(in, "wb");
    if (!f) {
        return "no file";
    }
    fwrite(air, 1, (size_t)n, f);
    fclose(f);
    said[0] = 0;
    p25_cli_main(2, argv);
    remove(in);
    char *from = strstr(said, "  LC "), *to = from ? strstr(from, "  fec") : NULL;
    if (!to) {
        return "no LC";
    }
    *to = 0;
    return from + 2;
}

int main(int argc, char **argv)
{
    static const int DUID[2] = {P25_DUID_LDU1, P25_DUID_TDULC};
    static const uint8_t other[5][9] = {
        {0x42, 0x12, 0x34, 0, 42, 0x23, 0x45, 0, 99}, /* channel update: groups 42 and 99 */
        {0x40, 0, 0, 0, 0, 42, 1, 2, 3},              /* only the format (SF) isn't a call's */
        {0x02, 0, 0, 0, 0, 42, 1, 2, 3},              /* only the LCO */
        {0x00, 0x90, 0, 0, 0, 42, 1, 2, 3},           /* only the MFID */
        {0x80, 0, 0, 0, 0, 42, 1, 2, 3},              /* only P: octets 2 to 8 encrypted */
    };
    static const struct {
        uint8_t bytes[9];
        const char *text;
    } call[3] = {
        {{0, 0, 0, 0, 0, 42, 1, 2, 3}, "LC ok  lco 00 mfid 00 svc 00 tg 42 src 66051 dst 0"},
        {{0, 1, 0x80, 0, 1, 0, 0, 0, 7}, "LC ok  lco 00 mfid 01 svc 80 tg 256 src 7 dst 0"},
        {{3, 0, 0, 1, 2, 3, 4, 5, 6}, "LC ok  lco 03 mfid 00 svc 00 tg 0 src 263430 dst 66051"},
    };
    const char *s = argc > 1 ? argv[1] : "";
    if (strcmp(s, "other") == 0) {
        int named = 0;
        for (int i = 0; i < 11; i++) {
            int wrong = i == 10;
            const char *t = lc_text(s, wrong ? call[0].bytes : other[i / 2], DUID[wrong ? 1 : i % 2], wrong);
            if (strncmp(t, wrong ? "LC BAD" : "LC ok ", 6) != 0) {
                printf("FAIL message %d isn't read as it should be: %s\n", i / 2, t);
                failures++;
            }
            named += strstr(t, " tg ") || strstr(t, " src ") || strstr(t, " dst ");
        }
        if (named) {
            printf("FAIL messages printed with a talkgroup, unit or source they don't have, of 11: is %d, expected 0\n",
                   named);
            failures++;
        }
    } else if (strcmp(s, "calls") == 0) {
        for (int i = 0; i < 6; i++) {
            const char *t = lc_text(s, call[i / 2].bytes, DUID[i % 2], 0);
            if (strcmp(t, call[i / 2].text) != 0) {
                printf("FAIL call %d: is \"%s\", expected \"%s\"\n", i / 2, t, call[i / 2].text);
                failures++;
            }
        }
    } else {
        printf("FAIL no scenario %s (other|calls)\n", s);
        return 2;
    }
    printf("END %d\n", failures);
    return failures ? 1 : 0;
}
