// src/services/hotspot.c in its own unit (accurate line coverage); RAM_CODE (an ELF section) is nothing on the PC
#include <stdbool.h>
#include <stdint.h>
#include "hw.h"
#undef RAM_CODE
#define RAM_CODE
#ifdef HOTSPOT_BPTC_EXEMPT // hotspot.c:751 writes 8 bools past BPTCRaw (test bptc_bounds): this helper uninstrumented
static void byteToBooleanBitsArray(uint8_t byteIn, bool *bitsOut) __attribute__((no_sanitize_address));
#endif
#include "../../src/services/hotspot.c"

// for the test (hotspot_test.c s_emb_bounds): the embedded signalling of one voice burst (B - E), as storeNetFrame()'s
// getEmbeddedData() gives it
bool hotspot_test_emb_add(const uint8_t *burst, uint8_t lcss)
{
    return embeddedDataAddData(burst, lcss);
}
