// The scenario runner and its checks (scenario.h)
#include <stdio.h>
#include <string.h>

#include "scenario.h"

int failures;

void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

void check_int(const char *what, long got, long want)
{
    if (got != want) {
        printf("FAIL %s: is %ld, expected %ld\n", what, got, want);
        failures++;
    }
}

int check_main(int argc, char **argv, const scenario_t *scenarios, void (*setup)(void))
{
    if (argc < 2) {
        printf("usage: %s <scenario> [--no-dump]\n", argv[0]);
        return 2;
    }
    for (const scenario_t *s = scenarios; s->name; s++) {
        if (strcmp(s->name, argv[1]) == 0) {
            if (setup) {
                setup();
            }
            s->run();
            printf("END %d\n", failures);
            return failures ? 1 : 0;
        }
    }
    printf("FAIL no scenario %s\n", argv[1]);
    return 2;
}
