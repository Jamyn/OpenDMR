// Memory below 4 GB for the debug commands (mem read / write / get / set / bits), whose addresses are 32 bits as on
// the radio: a host's own data lies above 4 GB. Its own file: windows.h's macros stay away from the firmware headers.
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#include <windows.h>

void *cli_low_memory(size_t size)
{
    for (uintptr_t at = 0x10000000u; at < 0x80000000u; at += 0x01000000u) {
        void *p = VirtualAlloc((void *)at, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);

        if (p) {
            return p;
        }
    }
    return NULL;
}
#else
#include <sys/mman.h>

void *cli_low_memory(size_t size)
{
    for (uintptr_t at = 0x10000000u; at < 0x80000000u; at += 0x01000000u) { // a hint: taken where it is free
        void *p = mmap((void *)at, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

        if ((p != MAP_FAILED) && ((uintptr_t)p + size <= 0xFFFFFFFFu)) {
            return p;
        }
        if (p != MAP_FAILED) {
            munmap(p, size);
        }
    }
#ifdef MAP_32BIT // x86-64 Linux: the first 2 GB, where the hints were not taken
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);

    if (p != MAP_FAILED) {
        return p;
    }
#endif
    return NULL; // the test then skips the scenarios that need it
}
#endif
