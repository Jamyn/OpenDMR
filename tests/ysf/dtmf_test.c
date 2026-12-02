// The V/D mode 2 frames the firmware sends for a YSF room command (ysf_tx_vd2_dtmf(), and ysf_tx_vd2() with silence
// between digits), printed for tests/ysf/test_ysf_dtmf.py: one line a frame, "<what> <480 dibits as digits 0-3>"
#include <stdio.h>

#include "ysf_core.h"

static void print_frame(const char *what, const uint8_t dibits[YSF_FRAME_DIBITS])
{
    printf("%s ", what);
    for (int i = 0; i < YSF_FRAME_DIBITS; i++) {
        putchar('0' + (dibits[i] & 3));
    }
    putchar('\n');
}

int main(void)
{
    // the FICH and data channel of ysf_radio.c dtmf_data()
    ysf_fich_t f = {.fi = YSF_FI_HC, .cs = 2, .cm = 0, .ft = 6, .dev = 0, .dt = YSF_DT_VD2, .sc = 0};
    static const uint8_t silence[5][9] = {{0}};
    uint8_t dch[10], frame[YSF_FRAME_DIBITS];
    char what[16];

    ysf_vd2_dch(0, "**********", "N0CALL", NULL, dch);
    for (int code = 0; code < 16; code++) {
        ysf_tx_vd2_dtmf(&f, dch, (uint8_t)code, frame);
        snprintf(what, sizeof(what), "code%d", code);
        print_frame(what, frame);
    }
    ysf_tx_vd2(&f, dch, silence, frame);
    print_frame("silence", frame);
    return 0;
}
