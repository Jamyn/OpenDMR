// The real cards and controls (src/ui/widgets/card.c) in this unit, with each switch drawn also written down as the
// text it stands for ("On" / "Off", switch_value()) at its place: the tests read a bool row's value as before.
#define switch_draw real_switch_draw
#include "card.c"
#undef switch_draw

#include "harness.h"

int32_t switch_draw(int32_t right, int32_t y, bool on)
{
    shown_add(right, y, text(on ? TEXT_ON : TEXT_OFF), FONT_ALIGN_RIGHT);
    return real_switch_draw(right, y, on);
}
