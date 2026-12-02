// tools/debug/snapshot.py's view of the settings against the firmware's own settings_t: the wrapper builds this with
// the tool's values as -D, so a layout the tool reads wrongly does not compile (tests/tools/test_snapshot.py)
#include <stddef.h>
#include "settings.h"

_Static_assert(sizeof(settings_t) == SETTINGS_SIZE, "settings_t size");
_Static_assert(offsetof(settings_t, bitfield_options) == BITFIELD_AT, "bitfield_options");
_Static_assert(offsetof(settings_t, current_zone) == CURRENT_ZONE_AT, "current_zone");
_Static_assert(offsetof(settings_t, dual_watch_path) == DW_PATH_AT, "dual_watch_path");

int main(void)
{
    return 0;
}
