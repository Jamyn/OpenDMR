/*
 * DMR's Full LC in whole bursts (src/services/dmr_l2.c), on the PC: a group voice call's Voice LC header and
 * Terminator with LC, encoded by the firmware and compared with bursts made without it, then those decoded field by
 * field (SYNC, Slot Type, BPTC (196,96), RS (12,9) with the data type's mask, the LC), so a wrong wiring between them
 * shows (Codex review #23 of the test plan).
 *
 * Expected: the bursts below, from tests/dmr/make_lc_vectors.py (ETSI TS 102 361-1 Annex B written out in Python, its
 * RS checked against Table B.18; the Slot Type's Golay (20,8) parity from MMDVMHost's table). Every single bit wrong in
 * the BPTC's 196 bits corrected; one wrong LC byte corrected, wherever; any two wrong bytes refused (RS (12,9) has
 * distance 4); the header's LC refused with the terminator's mask and the other way round.
 */
#include <stdio.h>
#include <string.h>
#include "dmr_l2.h"

static int failures;

#define CHECK(cond, ...)                 \
    do {                                 \
        if (!(cond)) {                   \
            printf("FAIL " __VA_ARGS__); \
            printf("\n");                \
            failures++;                  \
        }                                \
    } while (0)

#define DST 9u
#define SRC 2345678u
#define CC  1

static const struct {
    const char *name;
    uint8_t data_type;
    uint32_t mask, other_mask;
    uint8_t lc[12];
    uint8_t burst[DMR_BURST_BYTES];
} CASES[] = {
    {"Voice LC header", DMR_DT_VOICE_LC_HEADER, DMR_MASK_VOICE_LC_HEADER, DMR_MASK_TERMINATOR_LC,
     {0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x23, 0xCA, 0xCE, 0x15, 0xC8, 0x70},
     {0x02, 0x90, 0x0B, 0xAA, 0x04, 0x1C, 0x11, 0xD0, 0x07, 0x70, 0x6C, 0xE0, 0x84, 0x6D, 0xFF, 0x57, 0xD7,
      0x5D, 0xF5, 0xDE, 0x33, 0x74, 0x0C, 0x20, 0x2C, 0xE0, 0x00, 0xC0, 0x52, 0x01, 0xC9, 0x01, 0xAD}},
    {"Terminator with LC", DMR_DT_TERMINATOR_LC, DMR_MASK_TERMINATOR_LC, DMR_MASK_VOICE_LC_HEADER,
     {0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x23, 0xCA, 0xCE, 0x1A, 0xC7, 0x7F},
     {0x02, 0xFF, 0x0B, 0x7E, 0x04, 0xAC, 0x11, 0xA8, 0x07, 0x00, 0x6C, 0x40, 0x84, 0xAD, 0xFF, 0x57, 0xD7,
      0x5D, 0xF5, 0xD9, 0x66, 0x60, 0x0F, 0x18, 0x2B, 0x80, 0x0C, 0x80, 0x5A, 0x01, 0xD0, 0x01, 0x9E}},
};

static void flip(uint8_t *b, int bit)
{
    b[bit >> 3] ^= (uint8_t)(0x80u >> (bit & 7));
}

static void one_case(int k)
{
    const char *name = CASES[k].name;
    uint8_t lc9[9], lc12[12], b[DMR_BURST_BYTES], got[12];

    // transmitted: the firmware's LC, Full LC and burst against the literal ones
    dmr_lc_make(lc9, DMR_FLCO_GROUP, 0, DST, SRC);
    CHECK(memcmp(lc9, CASES[k].lc, 9) == 0, "%s: the LC made differs", name);
    dmr_full_lc_make(lc9, CASES[k].mask, lc12);
    CHECK(memcmp(lc12, CASES[k].lc, 12) == 0, "%s: RS parity %02X %02X %02X, expected %02X %02X %02X", name, lc12[9],
          lc12[10], lc12[11], CASES[k].lc[9], CASES[k].lc[10], CASES[k].lc[11]);
    memset(b, 0, sizeof(b));
    dmr_burst_data(b, lc12, CC, CASES[k].data_type, DMR_SYNC_BS_DATA);
    for (int i = 0; i < DMR_BURST_BYTES; i++) {
        CHECK(b[i] == CASES[k].burst[i], "%s: burst byte %d is %02X, expected %02X", name, i, b[i], CASES[k].burst[i]);
    }

    // received: the literal burst, field by field
    const uint8_t *in = CASES[k].burst;
    uint8_t cc = 0xFF, dt = 0xFF;
    dmr_lc_t lc;
    CHECK(dmr_sync_kind(dmr_burst_middle(in), 0) == DMR_SYNC_BS_DATA, "%s: SYNC not BS sourced data", name);
    CHECK(dmr_slot_type(in, &cc, &dt) && (cc == CC) && (dt == CASES[k].data_type),
          "%s: Slot Type colour code %u data type %u, expected %u %u", name, cc, dt, CC, CASES[k].data_type);
    CHECK(dmr_bptc196(in, got) && (memcmp(got, CASES[k].lc, 12) == 0), "%s: BPTC (196,96) gave another Full LC", name);
    CHECK(dmr_full_lc_check(got, CASES[k].mask), "%s: RS (12,9) refused", name);
    dmr_lc_parse(got, &lc);
    CHECK((lc.flco == DMR_FLCO_GROUP) && (lc.fid == 0) && (lc.options == 0) && (lc.dst == DST) && (lc.src == SRC),
          "%s: LC FLCO %u FID %u options %u, TG %lu from %lu; expected group, TG %u from %u", name, lc.flco, lc.fid,
          lc.options, (unsigned long)lc.dst, (unsigned long)lc.src, DST, SRC);
    memcpy(got, CASES[k].lc, 12);
    CHECK(!dmr_full_lc_check(got, CASES[k].other_mask), "%s: accepted with the other data type's mask", name);

    // BPTC: each of its 196 bits wrong in turn (burst bits 0 - 97 and 166 - 263) corrected
    for (int i = 0; i < 196; i++) {
        int bit = (i < 98) ? i : (i + 68);
        memcpy(b, in, sizeof(b));
        flip(b, bit);
        CHECK(dmr_bptc196(b, got) && (memcmp(got, CASES[k].lc, 12) == 0), "%s: burst bit %d wrong, not corrected",
              name, bit);
    }

    // RS (12,9): one wrong byte anywhere corrected; two wrong bytes refused
    for (int i = 0; i < 12; i++) {
        for (int e = 1; e < 256; e += 17) {
            memcpy(got, CASES[k].lc, 12);
            got[i] ^= (uint8_t)e;
            CHECK(dmr_full_lc_check(got, CASES[k].mask) && (memcmp(got, CASES[k].lc, 12) == 0),
                  "%s: LC byte %d ^ %02X not corrected", name, i, e);
        }
    }
    for (int i = 0; i < 12; i++) {
        for (int j = i + 1; j < 12; j++) {
            memcpy(got, CASES[k].lc, 12);
            got[i] ^= 0x5A;
            got[j] ^= 0x81;
            CHECK(!dmr_full_lc_check(got, CASES[k].mask), "%s: LC bytes %d and %d wrong, accepted", name, i, j);
        }
    }
}

int main(void)
{
    for (int k = 0; k < (int)(sizeof(CASES) / sizeof(CASES[0])); k++) {
        one_case(k);
    }
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("DMR Full LC bursts: all checks passed\n");
    return 0;
}
