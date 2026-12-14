"""The channel and VFO home screens on the real UI stack (ui.c's loop, list screen, widgets, frame buffer, fonts), the
key map, the TX target, the scan, the settings and a CPS codeplug image in the simulated flash: what the radio is tuned
to, what the LCD shows, the beeps and what is saved, for the keys of docs/manual.en.md sections 1, 3 and 4. The C test
is tests/home_screens/home_screens_test.c."""
from pathlib import Path

import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, fixed, plain, run

ROOT = Path(__file__).resolve().parents[2]


def _sources(pattern):
    return tuple(sorted(p.relative_to(ROOT).as_posix() for p in ROOT.glob(pattern)))


# all the fonts: the screens name them directly
GRAPHICS = ('src/graphics/draw.c', 'src/graphics/icons.c', 'src/graphics/theme.c', 'src/graphics/paint.c',
            *_sources('src/graphics/fonts/*.c'), *_sources('src/graphics/themes/*.c'))
WIDGETS = tuple('src/ui/widgets/%s.c' % w for w in ('bars', 'card', 'channel_panel', 'digit_entry', 'freq_text',
                                                   'layout', 'layout_fit', 'list_view', 's_meter'))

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
    'channel_select_zone',
    'channel_select_zone_last',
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
    'channel_tx_contact',
    'channel_tx_contact_outside',
    'channel_p25_hold',
    'vfo_p25_hold',
    'top_bar',
    'channel_squelch_range',
    'channel_menu_key',
    'vfo_menu_key',
    'channel_talkaround',
    'channel_nxdn96',
    'vfo_nxdn96',
)


FAULTS = (
    fault('vfo_ssb_rx_only', "Parked (va3bpf #512/#513 closed: by design while SSB TX is experimental). vfo_screen.c power_text() asks codeplug_mode_can_transmit(), true for USB / LSB since "
                             "#481 (codeplug.h:81-86) whatever the SSB TX option: with it off (every start) a USB VFO "
                             "shows its power, not Rx Only, though the PTT does nothing; fixed by fix/ssb-tx-off "
                             "(PR pending)",
          'USB VFO, SSB TX off: Rx Only, not its power'),
    fault('channel_modes', "Parked (va3bpf #512/#513 closed: by design while SSB TX is experimental). channel_screen.c power_text() asks codeplug_mode_can_transmit(), true for USB / LSB since "
                           "#481 (codeplug.h:81-86) whatever the menu's SSB TX: with it off (every start) a USB "
                           "channel shows its power, not Rx Only; fix on the fork's fix/ssb-tx-off branch",
          'USB: 3K, receive only'),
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
    fixed('channel_scan_stop_again'),  # #444
    fixed('vfo_scan_stop_again'),  # #444
    fault('vfo_back_deletes_digit', 'manual 4: the back key deletes one digit of a frequency being typed (its soft key '
                                    'says Delete); digit_entry.c ends the whole entry on its release',
          'the back key deleted one digit: still typing', 'the menu key sets the three left: 435.00000'),
)


@pytest.mark.parametrize('scenario, checks', plain(SCENARIOS) + list(FAULTS))
def test_home_screens(check_c, scenario, checks):
    run(check_c, HOME, scenario, checks)


# The zone list (src/app/zone_list.c) over the real channel screen: main menu -> Zone and the grid's Add zone
ZONE_LIST = ('zone_list_rows', 'zone_list_pick', 'zone_list_talk_group', 'zone_list_add')


@pytest.mark.parametrize('scenario', ZONE_LIST)
def test_zone_list(check_c, scenario):
    check_c(HOME, args=(scenario,))
