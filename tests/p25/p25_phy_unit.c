// src/services/p25_phy.c with the HR_C7000's registers as the test's array modem_regs (fixed addresses on the radio).
// Its RAM (send and receive, from 0x16000000) stays at its own address, mapped by the test (modem_ram.c): p25_phy.c
// names 0x160004E0 itself.
#include <stdint.h>
#include "hw.h"
#include "dmr_compat.h"

extern volatile uint32_t modem_regs[];
#undef MODEM_REG_BASE
#define MODEM_REG_BASE ((uintptr_t)modem_regs)
#undef RAM_CODE
#define RAM_CODE

#include "../../src/services/p25_phy.c"
