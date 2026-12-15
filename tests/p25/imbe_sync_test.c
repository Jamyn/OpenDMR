/*
 * (tests/p25/imbe_sync_test.c, run by tests/p25/test_imbe_sync.py.)
 * The p25 submodule's IMBE encoder: u7's least significant bit (u[87]) is the sync bit, which "alternates between zero
 * and one in the transmitter" (TIA-102.BAAA-A section 4).
 *
 *   imbe_sync_test sync_bit   imbe_enc_frame(): u[87] is 0, 1, 0, 1... from the first frame out
 *   imbe_sync_test frame18    imbe_encode_frame() and imbe_decode_frame() carry u[87] both ways (u7 has no code)
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "imbe.h"

#define FRAMES 60

static int failures;

static int16_t sample(int f, int k)
{
    int t = f * IMBE_N + k; /* a 200 Hz square wave, quiet for the first 5 frames */
    return f < 5 ? 0 : ((t / 20) % 2 ? 8000 : -8000);
}

static void sync_bit(void)
{
    imbe_encoder e;
    int16_t in[IMBE_N];
    uint8_t u[88];
    int n = 0, bad = -1, got = 0;
    imbe_enc_init(&e);
    for (int f = 0; f < FRAMES; f++) {
        for (int k = 0; k < IMBE_N; k++) {
            in[k] = sample(f, k);
        }
        if (imbe_enc_frame(&e, in, u)) {
            if (bad < 0 && u[87] != (n & 1)) {
                bad = n;
                got = u[87];
            }
            n++;
        }
    }
    if (bad >= 0) {
        printf("FAIL u7 sync bit alternates: frame %d is %d, expected %d\n", bad, got, bad & 1);
        failures++;
    }
}

static void frame18(void)
{
    uint8_t u[88], b[18], back[88];
    imbe_errors err;
    for (int sy = 0; sy < 2; sy++) {
        for (int i = 0; i < 88; i++) {
            u[i] = (uint8_t)((i * 7 + 3) % 5 == 0);
        }
        u[87] = (uint8_t)sy;
        imbe_encode_frame(u, b);
        imbe_decode_frame(b, back, &err);
        if (memcmp(u, back, 88) != 0) {
            printf("FAIL frame coder carries u[87]: sent %d, received %d\n", sy, back[87]);
            failures++;
        }
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: imbe_sync_test sync_bit|frame18\n");
        return 2;
    }
    if (strcmp(argv[1], "sync_bit") == 0) {
        sync_bit();
    } else if (strcmp(argv[1], "frame18") == 0) {
        frame18();
    } else {
        printf("FAIL no scenario %s\n", argv[1]);
        return 2;
    }
    printf("END %d\n", failures);
    return failures ? 1 : 0;
}
