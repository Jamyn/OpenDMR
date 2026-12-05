// One scenario a run: radio_glue <scenario> [--no-dump]; FAIL lines, then END <failures> (testlib/known_fault.py)
#include <stdlib.h>

#include "glue.h"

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

void check_playback(const char *what, int decoded)
{
    char line[120];

    snprintf(line, sizeof(line), "%s: each decoding into the playback's frame", what);
    check_int(line, fake_decoded_in_place, decoded);
    snprintf(line, sizeof(line), "%s: each frame put written whole (voice or silence)", what);
    check_int(line, fake_play_untouched, 0);
    snprintf(line, sizeof(line), "%s: each decoding put into the playback", what);
    check_int(line, fake_play_puts - fake_play_silent, decoded);
}

extern const scenario_t nxdn_scenarios[], m17_scenarios[], ysf_scenarios[], dstar_scenarios[], p25_scenarios[];

static const scenario_t *const tables[] = {nxdn_scenarios, m17_scenarios, ysf_scenarios, dstar_scenarios,
                                           p25_scenarios};

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: radio_glue <scenario> [--no-dump]\n");
        return 2;
    }
    for (unsigned t = 0; t < sizeof(tables) / sizeof(tables[0]); t++) {
        for (const scenario_t *s = tables[t]; s->name; s++) {
            if (strcmp(s->name, argv[1]) == 0) {
                channel_reset();
                s->run();
                printf("END %d\n", failures);
                return failures ? 1 : 0;
            }
        }
    }
    printf("FAIL no scenario %s\n", argv[1]);
    return 2;
}
