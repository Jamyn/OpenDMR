// The HR_C7000's RAM at its own address (0x16000000 .., the send RAM, the receive RAM, the FM recording) for
// p25_phy_test.c: p25_phy.c reads 0x160004E0 by its number. Apart from the test so the system headers stay apart.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#include <windows.h>

bool modem_ram_map(uintptr_t address, size_t size)
{
    return VirtualAlloc((void *)address, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) == (void *)address;
}
#else
#include <sys/mman.h>
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0 // a hint only: the address checked below
#endif

bool modem_ram_map(uintptr_t address, size_t size)
{
    void *p = mmap((void *)address, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                   -1, 0);
    return p == (void *)address;
}
#endif
