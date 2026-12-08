"""The channel and VFO home screens on the real UI stack (ui.c's loop, list screen, widgets, frame buffer, fonts), the
key map, the TX target, the scan, the settings and a CPS codeplug image in the simulated flash: what the radio is tuned
to, what the LCD shows, the beeps and what is saved, for the keys of docs/manual.en.md sections 1, 3 and 4. The C test
is tests/home_screens/home_screens_test.c."""
from pathlib import Path

import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run

ROOT = Path(__file__).resolve().parents[2]


def _sources(pattern):
    return tuple(sorted(p.relative_to(ROOT).as_posix() for p in ROOT.glob(pattern)))


# all the fonts: the screens name them directly
GRAPHICS = ('src/graphics/draw.c', 'src/graphics/icons.c', 'src/graphics/theme.c', 'src/graphics/paint.c',
            *_sources('src/graphics/fonts/*.c'), *_sources('src/graphics/themes/*.c'))
WIDGETS = tuple('src/ui/widgets/%s.c' % w for w in ('bars', 'card', 'channel_panel', 'digit_entry', 'freq_text',
                                                   'layout', 'list_view', 's_meter'))

HOME = CProgram(
    'home_screens',
    sources=('tests/home_screens/home_screens_test.c', 'tests/home_screens/fakes.c', 'tests/lib/c/flash_window.c',
             'tests/home_screens/ui_unit.c', 'tests/home_screens/font_unit.c', 'tests/lib/c/lcd_fake.c', 'src/app/frame_values.c',
             'src/app/channel_screen.c', 'src/app/vfo_screen.c', 'src/app/zone_list.c', 'src/app/keymap.c', 'src/app/tx_target.c',
             'src/app/scan.c', 'src/app/ysf_hash.c', 'src/app/last_heard_format.c', 'src/ui/list.c',
             'src/ui/notice.c', 'src/ui/codeplug_text.c', 'src/ui/text/text.c', 'src/ui/text/text_en.c',
             'src/drivers/framebuffer.c', 'src/services/codeplug.c', 'src/services/settings.c',
             'src/services/tones.c', 'src/services/last_heard.c', *WIDGETS, *GRAPHICS),
    # tests/dmr first: its hal.h without the C-SKY's psr instructions
    includes=('tests/home_screens', 'tests/dmr', 'tests/lib/c', 'src/app', 'src/ui', 'src/ui/widgets', 'src/ui/text', 'src/services',
              'src/graphics', 'src/graphics/fonts', 'src/graphics/themes', 'src/dmr', 'src/drivers', 'src/hal',
              'src/config', 'src/freertos/include', 'src/freertos/portable/CK803'),
    # clang on arm64: the CPU's register asm in portmacro.h, never called on the PC
    flags=('-Wno-asm-operand-widths',
           '-Wno-type-limits',  # src/services/settings.c:113 and channel_screen.c:574 CLAMP() on unsigned values
           '-Wno-sign-compare',  # src/app/keymap.c:284 (tests/codeplug/test_custom_data.py has it too)
           '-Wno-unused-parameter'),  # src/app/vfo_screen.c:915 draw_status_bar()'s v
)

SCENARIOS = (
    'channel_shown',
    'channel_number',
    'channel_up_down',
    'channel_zone',
    'channel_zone_last_past_end',
    'channel_modes',
    'channel_for_now',
    'channel_vfo_toggle',
    'channel_menus',
    'channel_ptt',
    'channel_notice',
    'channel_shortcuts',
    'channel_ysf',
    'channel_talk_groups',
    'channel_calls',
    'channel_recent',
    'channel_distance',
    'channel_scan',
    'channel_keep_over_menus',
    'channel_api',
    'channel_scan_limits',
    'channel_monitor',
    'channel_followed_group',
    'vfo_shown',
    'vfo_type',
    'vfo_reject',
    'vfo_step',
    'vfo_a_b',
    'vfo_saved',
    'vfo_keys',
    'vfo_swap',
    'vfo_menus',
    'vfo_calls',
    'vfo_scan',
    'vfo_tone_scan',
    'vfo_tone_scan_wrap',
    'vfo_api',
    'vfo_monitor',
)


FAULTS = (
    fault('channel_sorted_return', "Dist sort: channel_screen.c load() keeps the position in the sorted zone as the "
                                   "zone's last used channel, select_zone() reads it as a position in the codeplug's "
                                   "order: another zone and back, or the sort turned off, lands on another channel",
          'another zone and back: channel 3 again', 'sort off: still channel 3'),
    fault('channel_scan_frames', "audit C-05: channel_screen.c scan_kind() scans M17, YSF and D-STAR as analog, "
                                 "whose found() (scan.c) is the FM carrier, never there: a frame their receiver heard "
                                 "never pauses the scan", 'M17 channel: paused on a frame heard',
          'YSF channel: paused on a frame heard', 'D-STAR channel: paused on a frame heard'),
    fault('vfo_scan_frames', "audit C-05: vfo_screen.c scan_kind() the same for the VFO",
          'M17 VFO: paused on a frame heard', 'YSF VFO: paused on a frame heard',
          'D-STAR VFO: paused on a frame heard'),
    fault('channel_scan_stop_again', "channel_screen.c scan_begin() for SCAN_KEY_AGAIN (#382): a Stop mode scan "
                                     "stopped on a call starts again on that channel, finds the same call and stops "
                                     "there again: UP / DOWN and the knob cannot move on while the call lasts",
          'UP with the call still on: off the channel it stopped on',
          'the knob with the call still on: off the channel it stopped on'),
    fault('vfo_scan_stop_again', "vfo_screen.c scan_begin() the same for the VFO",
          'UP with the call still on: off the frequency it stopped on',
          'the knob with the call still on: off the frequency it stopped on'),
    fault('vfo_back_deletes_digit', 'manual 4: the back key deletes one digit of a frequency being typed (its soft key '
                                    'says Delete); digit_entry.c ends the whole entry on its release',
          'the back key deleted one digit: still typing', 'the menu key sets the three left: 435.00000'),
    fault('channel_select_zone', "#457: channel_screen.c channel_screen_select() looks in the zone shown and the "
                                 "settings' zone, then All channels, which it keeps as the zone: a dual watch channel "
                                 "path from another zone leaves the channel screen in All channels",
          'Digital, 2/5', 'Local, 3/5'),
    fault('channel_select_zone_last', "#457: the same with the channel in two zones: All channels, not the zone it "
                                      "was used last in", 'Both, where 7 was used last'),
)


@pytest.mark.parametrize('scenario, checks', plain(SCENARIOS) + list(FAULTS))
def test_home_screens(check_c, scenario, checks):
    run(check_c, HOME, scenario, checks)


# The zone list (src/app/zone_list.c) over the real channel screen: main menu -> Zone and Quick Menu -> Add to zone
ZONE_LIST = ('zone_list_rows', 'zone_list_pick', 'zone_list_talk_group', 'zone_list_add')


@pytest.mark.parametrize('scenario', ZONE_LIST)
def test_zone_list(check_c, scenario):
    check_c(HOME, args=(scenario,))
