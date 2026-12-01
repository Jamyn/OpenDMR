/*
 * tests/dmr_call: the modem registers dmr.c and dmr_compat.c write (fixed addresses on the radio) as variables of
 * dmr_call_test.c. Included after dmr_compat.h, before the .c file (dmr_unit.c, dmr_compat_unit.c).
 */
#ifndef DMR_CALL_REGS_H
#define DMR_CALL_REGS_H

#include <stdint.h>

extern volatile uint32_t reg_local_cc, reg_interp_clear, reg_sys_list, reg_sys_clear;
extern volatile uint8_t reg_gcr_dacl;
volatile uint32_t *sys_list_ptr(void); // SYS_INTERP_LIST read: write 1 to clear, as the chip

#undef LOCAL_CC
#define LOCAL_CC (&reg_local_cc)
#undef GCR_DACL
#define GCR_DACL (&reg_gcr_dacl)
#undef INTERP_CLEAR
#define INTERP_CLEAR (&reg_interp_clear)
#undef SYS_INTERP_LIST
#define SYS_INTERP_LIST (sys_list_ptr())
#undef SYS_INTERP_CLEAR
#define SYS_INTERP_CLEAR (&reg_sys_clear)
#undef RAM_CODE
#define RAM_CODE

#endif
