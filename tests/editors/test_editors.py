"""The editor screens: the channel details, the channel and VFO quick menus, the number entry (TG / PC / own ID / DTMF)
and the contacts, through the real UI framework, widgets, fonts and codeplug on the simulated flash. The C tests are
tests/editors/*_test.c; harness.c reads the screen from the texts drawn and diffs the flash around each save."""
import glob
import os

import pytest

from testlib import ROOT
from testlib.cc import CProgram


def _sources(pattern):
    return tuple(sorted(os.path.relpath(p, str(ROOT)).replace(os.sep, '/') for p in glob.glob(str(ROOT / pattern))))


EDITORS = CProgram(
    'editors',
    sources=('tests/editors/harness.c', 'tests/editors/fakes.c', 'tests/editors/flash_stub.c',
             'tests/editors/ui_unit.c', 'tests/editors/font_unit.c',
             'tests/editors/channel_details_test.c', 'tests/editors/quick_menu_test.c',
             'tests/editors/number_entry_test.c', 'tests/editors/contacts_test.c',
             # the screens under test, each its own unit
             'src/app/channel_details.c', 'src/app/quick_menu.c', 'src/app/number_entry.c', 'src/app/contacts.c',
             # the real UI stack below them; only the panel and the services are faked (fakes.c)
             'src/ui/list.c', 'src/ui/message_box.c', 'src/ui/notice.c', 'src/ui/codeplug_text.c',
             'src/ui/text/text.c', 'src/ui/text/text_en.c', 'src/ui/text/text_keys.c', 'src/app/text_entry.c',
             'src/ui/widgets/bottom_bar.c', 'src/ui/widgets/digit_entry.c', 'src/ui/widgets/list_view.c',
             'src/ui/widgets/status_bar.c', 'src/drivers/framebuffer.c', 'src/graphics/draw.c',
             'src/graphics/font_cjk.c', 'src/graphics/icons.c', 'src/graphics/theme.c',
             *_sources('src/graphics/fonts/*.c'), *_sources('src/graphics/themes/*.c'),
             'src/services/codeplug.c', 'src/services/tones.c'),
    includes=('tests/editors', 'src/app', 'src/ui', 'src/ui/text', 'src/ui/widgets', 'src/services', 'src/graphics',
              'src/graphics/fonts', 'src/graphics/themes', 'src/drivers', 'src/dmr', 'src/hal', 'src/config',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    # unused parameters: channel_details.c change() and quick_menu.c row_empty() keep theirs;
    # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC
    flags=('-Wno-unused-parameter', '-Wno-asm-operand-widths'),
)

CHANNEL_DETAILS = ('cd_row_order', 'cd_rows', 'cd_fm_rows', 'cd_save', 'cd_back', 'cd_ok_unchanged', 'cd_colour_code', 'cd_squelch',
                   'cd_power', 'cd_tot', 'cd_step', 'cd_dmr_id', 'cd_dmr_id_limits', 'cd_frequencies', 'cd_shift',
                   'cd_flags', 'cd_tones', 'cd_modes', 'cd_lists', 'cd_name', 'cd_vfo', 'cd_no_channel',
                   'cd_power_off')
CHANNEL_DETAILS_BUGS = (
    pytest.param('cd_deleted_contact', marks=pytest.mark.xfail(
        strict=True, reason='channel_details.c format_item(): a channel contact whose slot was deleted shows an empty '
                            'value, not its number (codeplug_get_contact() reads a free slot as a contact)')),
)


@pytest.mark.parametrize('scenario', CHANNEL_DETAILS + CHANNEL_DETAILS_BUGS)
def test_channel_details(check_c, scenario):
    check_c(EDITORS, args=(scenario,))


QUICK_MENU = ('qm_channel_rows', 'qm_vfo_rows', 'qm_cancel', 'qm_ok', 'qm_dmr_filter', 'qm_simplex', 'qm_lockout',
              'qm_details', 'qm_channel_to_vfo', 'qm_vfo_to_channel', 'qm_vfo_to_new', 'qm_vfo_frequencies',
              'qm_scan_limits', 'qm_tone_scan', 'qm_add_to_zone', 'qm_place', 'qm_rotary')
QUICK_MENU_BUGS = (
    pytest.param('qm_scan_limit_cancel', marks=pytest.mark.xfail(
        strict=True, reason='quick_menu.c put_back(): Cancel does not restore the VFO scan limits changed with '
                            'LEFT / RIGHT (not in the before struct), and leave() saves them')),
)


@pytest.mark.parametrize('scenario', QUICK_MENU + QUICK_MENU_BUGS)
def test_quick_menu(check_c, scenario):
    check_c(EDITORS, args=(scenario,))


NUMBER_ENTRY = ('ne_tg', 'ne_pc', 'ne_all', 'ne_contact', 'ne_no_contacts', 'ne_limits', 'ne_own_id', 'ne_nxdn_id',
                'ne_gateway', 'ne_dtmf', 'ne_dgid', 'ne_ysf_room')


@pytest.mark.parametrize('scenario', NUMBER_ENTRY)
def test_number_entry(check_c, scenario):
    check_c(EDITORS, args=(scenario,))


CONTACTS = ('ct_list', 'ct_select_tx', 'ct_delete', 'ct_delete_clamps', 'ct_quick', 'ct_dtmf', 'ct_quick_key',
            'ct_new', 'ct_duplicate', 'ct_edit', 'ct_full', 'ct_save_error')


@pytest.mark.parametrize('scenario', CONTACTS)
def test_contacts(check_c, scenario):
    check_c(EDITORS, args=(scenario,))
