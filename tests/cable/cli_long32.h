// Included first in every unit of the command line's test (test_cli.py): the radio's C library has a 32-bit long, so
// strtol() and strtoul() saturate there at 32 bits, as on Windows. On a host with a 64-bit long they are given the
// radio's results (cli_fakes.c), so a number word reads the same on every host as on the radio.
#ifndef CLI_LONG32_H
#define CLI_LONG32_H

#include <limits.h>
#include <stdlib.h>

#if LONG_MAX > 0x7FFFFFFFL
long cli_strtol32(const char *word, char **end, int base);
unsigned long cli_strtoul32(const char *word, char **end, int base);
#define strtol  cli_strtol32
#define strtoul cli_strtoul32
#endif

#endif
