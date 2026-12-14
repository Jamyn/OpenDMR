/*
 * (tests/p25/imbe_shift_test.c, run by tests/p25/test_imbe_shifts.py.)
 * The p25 submodule's IMBE codec, built without -fno-sanitize=shift-base: its fixed-point scaling must not shift
 * negative values left (undefined in C11), on any input. No check of its own: the sanitizer is the check.
 *
 *   imbe_shift_test encode   silence, full scale both ways, alternating peaks, low-level noise, square waves, noise
 *   imbe_shift_test decode   random 88-bit parameter frames through the frame coder and the decoder
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "imbe.h"

static uint32_t seed = 1;

static uint32_t rnd(void)
{
    seed = seed * 1103515245u + 12345u;
    return seed >> 8;
}

static int16_t sample(int sig, int frame, int k)
{
    switch (sig) {
    case 0: return 0;
    case 1: return frame < 5 ? 0 : (k == 40 ? 32767 : -32768);
    case 2: return (k % 8 < 4) ? 12000 : -12000;
    case 3: return frame < 5 ? 0 : (int16_t)((int)(rnd() % 501) - 250);
    case 4: return frame < 10 ? 0 : (k % 40 < 20 ? 100 : -100);
    default: return (int16_t)rnd();
    }
}

static void encode(void)
{
    imbe_encoder enc;
    imbe_decoder dec;
    int16_t in[IMBE_N], out[IMBE_N];
    uint8_t b[18];
    for (int sig = 0; sig < 6; sig++) {
        imbe_enc_init(&enc);
        imbe_dec_init(&dec);
        for (int f = 0; f < 300; f++) {
            for (int k = 0; k < IMBE_N; k++) {
                in[k] = sample(sig, f, k);
            }
            if (imbe_enc_frame18(&enc, in, b)) {
                imbe_dec_frame(&dec, b, out);
            }
        }
    }
}

static void decode(void)
{
    imbe_decoder dec;
    uint8_t u[88], b[18];
    int16_t out[IMBE_N];
    imbe_dec_init(&dec);
    for (int f = 0; f < 5000; f++) {
        for (int k = 0; k < 88; k++) {
            u[k] = rnd() & 1;
        }
        imbe_encode_frame(u, b);
        imbe_dec_frame(&dec, b, out);
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: imbe_shift_test encode|decode\n");
        return 2;
    }
    if (strcmp(argv[1], "encode") == 0) {
        encode();
    } else if (strcmp(argv[1], "decode") == 0) {
        decode();
    } else {
        printf("FAIL no scenario %s\n", argv[1]);
        return 2;
    }
    printf("END 0\n");
    return 0;
}
