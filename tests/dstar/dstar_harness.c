// The firmware's D-STAR code (src/services/dstar_core.c, dstar_demod.c) on the PC, as commands; tests/dstar/
// test_dstar.py gives it what an independent model of the standard made and checks what it prints.
//
//   consts                          the frame sync and the end pattern, as sent
//   fcs HEX39                       the 41-byte header with its P_FCS
//   make MY1 MY2 YOUR RPT1 RPT2     dstar_header_make()
//   encode HEX41                    the 660 bits on the air
//   decode FILE                     660 bits (0 / 1 characters) -> HEX41 metric ok
//   slow HEX41 MSG COUNT            the slow data of frames 0 .. COUNT - 1, 3 bytes each
//   rx FILE                         the bits (0 / 1 characters) through the receiver: one line an event
//   demod FILE                      int16 samples (8 kHz, little endian) through the demodulator and the receiver
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dstar_core.h"
#include "dstar_demod.h"

static void hex_out(const uint8_t *b, int n)
{
    for (int i = 0; i < n; i++) {
        printf("%02X", b[i]);
    }
}

static int hex_in(const char *s, uint8_t *b, int n)
{
    if ((int)strlen(s) != 2 * n) {
        fprintf(stderr, "expected %d hex bytes: %s\n", n, s);
        exit(2);
    }
    for (int i = 0; i < n; i++) {
        unsigned v;
        if (sscanf(&s[2 * i], "%2x", &v) != 1) {
            exit(2);
        }
        b[i] = (uint8_t)v;
    }
    return n;
}

static long read_file(const char *path, char **out)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    *out = malloc((size_t)n + 1);
    if (!*out || (fread(*out, 1, (size_t)n, f) != (size_t)n)) {
        exit(2);
    }
    fclose(f);
    return n;
}

static void bits_out(const uint8_t *bits, int n)
{
    for (int i = 0; i < n; i++) {
        putchar('0' + bits[i]);
    }
}

/* the receiver's events, one a line */

static dstar_rx rx;
static long bits_in;

static void on_bit(void *ctx, int bit)
{
    (void)ctx;
    if (bit == DSTAR_DEMOD_LOST) {
        printf("DEMOD_LOST %ld\n", bits_in);
        dstar_rx_reset(&rx);
        return;
    }
    bits_in++;
    switch (dstar_rx_bit(&rx, bit)) {
    case DSTAR_RX_HEADER:
        printf("HEADER %d %d ", rx.header_ok, rx.header_metric);
        hex_out(rx.header, DSTAR_HEADER_BYTES);
        printf("\n");
        break;
    case DSTAR_RX_VOICE:
        printf("VOICE %d %d ", (rx.voice_n + 20) % 21, rx.sync_ok); // voice_n is the next frame's by now
        hex_out(rx.voice, 9);
        printf(" ");
        hex_out(rx.slow, 3);
        printf("\n");
        if (rx.msg_new) {
            printf("MSG %s\n", rx.msg);
        }
        if (rx.header_resent) {
            printf("RESENT ");
            hex_out(rx.header, DSTAR_HEADER_BYTES);
            printf("\n");
        }
        break;
    case DSTAR_RX_END:
        printf("END %ld\n", bits_in);
        break;
    case DSTAR_RX_LOST:
        printf("LOST %ld\n", bits_in);
        break;
    default:
        break;
    }
}

int main(int argc, char **argv)
{
    uint8_t h[DSTAR_HEADER_BYTES];
    uint8_t bits[DSTAR_HEADER_BITS];

    if ((argc == 2) && !strcmp(argv[1], "consts")) {
        printf("frame_sync ");
        bits_out(dstar_frame_sync, DSTAR_SYNC_BITS);
        printf("\nend ");
        bits_out(dstar_end_pattern, DSTAR_END_BITS);
        printf("\n");
    } else if ((argc == 3) && !strcmp(argv[1], "fcs")) {
        hex_in(argv[2], h, 39);
        dstar_header_fcs(h);
        hex_out(h, DSTAR_HEADER_BYTES);
        printf("\n");
    } else if ((argc == 7) && !strcmp(argv[1], "make")) {
        dstar_header_make(h, argv[2], argv[3], argv[4], argv[5], argv[6]);
        hex_out(h, DSTAR_HEADER_BYTES);
        printf("\n");
    } else if ((argc == 3) && !strcmp(argv[1], "encode")) {
        hex_in(argv[2], h, DSTAR_HEADER_BYTES);
        dstar_header_encode(h, bits);
        bits_out(bits, DSTAR_HEADER_BITS);
        printf("\n");
    } else if ((argc == 3) && !strcmp(argv[1], "decode")) {
        char *text;
        uint8_t packed[(DSTAR_HEADER_BITS + 7) / 8] = {0};
        bool ok = false;
        if (read_file(argv[2], &text) < DSTAR_HEADER_BITS) {
            return 2;
        }
        for (int i = 0; i < DSTAR_HEADER_BITS; i++) {
            packed[i / 8] |= (uint8_t)((text[i] == '1') << (i % 8));
        }
        int metric = dstar_header_decode(packed, h, &ok);
        hex_out(h, DSTAR_HEADER_BYTES);
        printf(" %d %d\n", metric, ok);
        free(text);
    } else if ((argc == 5) && !strcmp(argv[1], "slow")) {
        uint8_t out[3];
        hex_in(argv[2], h, DSTAR_HEADER_BYTES);
        for (uint32_t n = 0; n < (uint32_t)atol(argv[4]); n++) {
            dstar_tx_slow_data(h, argv[3], n, out);
            hex_out(out, 3);
            printf("\n");
        }
    } else if ((argc == 3) && !strcmp(argv[1], "rx")) {
        char *text;
        long n = read_file(argv[2], &text);
        dstar_rx_init(&rx);
        for (long i = 0; i < n; i++) {
            if ((text[i] == '0') || (text[i] == '1')) {
                on_bit(NULL, text[i] - '0');
            }
        }
        free(text);
    } else if ((argc == 3) && !strcmp(argv[1], "demod")) {
        char *raw;
        long n = read_file(argv[2], &raw) / 2;
        int16_t *x = malloc(sizeof(int16_t) * (size_t)(n ? n : 1));
        static dstar_demod d;
        if (!x) {
            return 2;
        }
        for (long i = 0; i < n; i++) {
            x[i] = (int16_t)((uint8_t)raw[2 * i] | ((uint8_t)raw[2 * i + 1] << 8));
        }
        dstar_rx_init(&rx);
        dstar_demod_init(&d, on_bit, NULL);
        for (long i = 0; i < n; i += 160) { // 20 ms blocks, as the radio gives them
            dstar_demod_samples(&d, &x[i], (int)(((n - i) < 160) ? (n - i) : 160));
        }
        printf("BITS %ld SYNCS %lu\n", bits_in, (unsigned long)d.syncs);
        free(raw);
        free(x);
    } else {
        fprintf(stderr, "usage: see the top of tests/dstar/dstar_harness.c\n");
        return 2;
    }
    return 0;
}
