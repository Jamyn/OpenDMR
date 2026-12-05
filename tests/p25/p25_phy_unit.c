// src/services/p25_phy.c with the HR_C7000's registers (fixed addresses on the radio) as the test's: each access gets
// a fresh copy of them (p25_phy_test.c modem_reg_access()), so the test sees the writes in their order. Its RAM stays
// at its own address from 0x16000000, mapped by the test (modem_ram.c): p25_phy.c names 0x160004E0 itself.
#include <stdint.h>
#include "hw.h"
#include "dmr_compat.h"

uintptr_t modem_reg_access(void);
#undef MODEM_REG_BASE
#define MODEM_REG_BASE (modem_reg_access())
#undef RAM_CODE
#define RAM_CODE

#include "../../src/services/p25_phy.c"
