// A program of scenarios, one a run: <program> <scenario> [--no-dump]; FAIL lines, then END <failures>
// (testlib/known_fault.py)
#ifndef SCENARIO_H
#define SCENARIO_H

#include <stdbool.h>

typedef struct {
    const char *name;
    void (*run)(void);
} scenario_t;

extern int failures;
void check(const char *what, bool ok);
void check_int(const char *what, long got, long want);
// a scenario table ended by {NULL, NULL}, its setup run before the scenario
int check_main(int argc, char **argv, const scenario_t *scenarios, void (*setup)(void));

#endif
