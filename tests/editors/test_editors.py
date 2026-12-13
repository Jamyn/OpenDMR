"""The editor screens: the channel details, the channel grid (the menu key held: tiles, value pages, actions), the number
entry (TG / PC / own ID / DTMF) and the contacts, through the real UI framework, widgets, fonts and codeplug on the
simulated flash. The C tests are tests/editors/*_test.c; harness.c reads the screen from the texts drawn and diffs the
flash around each save."""
import glob
import os

import pytest

from testlib import ROOT
from testlib.cc import CProgram
from testlib.known_fault import fault, fixed, plain, run as run_known


def _sources(pattern):
    return tuple(sorted(os.path.relpath(p, str(ROOT)).replace(os.sep, '/') for p in glob.glob(str(ROOT / pattern))))


EDITORS = CProgram(
    'editors',
    sources=('tests/editors/harness.c', 'tests/editors/fakes.c', 'tests/lib/c/flash_window.c',
             'tests/lib/c/scenario.c', 'tests/editors/ui_unit.c', 'tests/editors/font_unit.c',
             'tests/editors/channel_details_test.c', 'tests/editors/channel_grid_test.c',
             'tests/editors/number_entry_test.c', 'tests/editors/contacts_test.c', 'tests/editors/options_test.c',
             'tests/editors/pin_lock_test.c', 'tests/editors/keys_heard_test.c', 'tests/editors/sms_test.c',
             'tests/editors/sms_fakes.c', 'tests/editors/qso_panel_test.c',
             # the screens under test, each its own unit
             'src/app/channel_details.c', 'src/app/channel_grid.c', 'src/app/channel_actions.c',
             'src/app/channel_value.c', 'src/app/number_entry.c', 'src/app/contacts.c',
             'src/app/sound_options.c', 'src/app/general_options.c', 'src/app/aprs_options.c',
             'src/app/radio_options.c', 'src/app/key_settings.c', 'src/app/pin_screen.c', 'src/app/lock_screen.c',
             'src/app/menus.c', 'src/app/last_heard_screen.c', 'src/app/sms_screen.c',
             'src/app/qso_panel.c', 'src/ui/widgets/s_meter.c',
             # below the settings screens, the firmware's own (the rest in settings_fakes.c)
             'src/app/keymap.c', 'src/services/security.c',
             'src/services/last_heard.c', 'src/app/last_heard_format.c', 'src/services/position.c',
             'tests/editors/settings_fakes.c',
             # the real UI stack below them; only the panel and the services are faked (fakes.c)
             'src/ui/list.c', 'src/ui/message_box.c', 'src/ui/notice.c', 'src/ui/codeplug_text.c',
             'src/ui/text/text.c', 'src/ui/text/text_en.c', 'src/ui/text/text_keys.c', 'src/app/text_entry.c',
             'src/ui/widgets/bars.c', 'tests/editors/card_unit.c', 'src/ui/widgets/digit_entry.c',
             'src/ui/widgets/list_view.c', 'src/ui/widgets/grid_view.c', 'src/ui/widgets/freq_text.c',
             'src/ui/widgets/layout.c',
             'tests/lib/c/lcd_fake.c', 'src/drivers/framebuffer.c', 'src/graphics/paint.c', 'src/graphics/draw.c',
             'src/graphics/font_cjk.c', 'src/graphics/icons.c', 'src/graphics/theme.c',
             *_sources('src/graphics/fonts/*.c'), *_sources('src/graphics/themes/*.c'),
             'src/services/codeplug.c', 'src/services/tones.c'),
    includes=('tests/editors', 'tests/lib/c', 'src/app', 'src/ui', 'src/ui/text', 'src/ui/widgets', 'src/services', 'src/graphics',
              'src/graphics/fonts', 'src/graphics/themes', 'src/drivers', 'src/dmr', 'src/hal', 'src/config',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    # unused parameters: channel_details.c change() keeps its;
    # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC
    # aprs_options.c via_change(): CLAMP() of an int against the APRS_VIA_* bounds, unsigned macros
    # aprs_options.c (#500): the fields without a range (FIELD_MODE, FIELD_STATE ...) leave min and max out
    flags=('-Wno-unused-parameter', '-Wno-asm-operand-widths', '-Wno-sign-compare', '-Wno-type-limits',
           '-Wno-missing-field-initializers'),
)

CHANNEL_DETAILS = ('cd_row_order', 'cd_rows', 'cd_fm_rows', 'cd_save', 'cd_back', 'cd_back_unchanged', 'cd_colour_code',
                   'cd_squelch', 'cd_power', 'cd_tot', 'cd_step', 'cd_ssb_step', 'cd_dmr_id', 'cd_dmr_id_limits', 'cd_frequencies', 'cd_shift',
                   'cd_flags', 'cd_tones', 'cd_modes', 'cd_lists', 'cd_name', 'cd_vfo', 'cd_vfo_target', 'cd_no_channel',
                   'cd_power_off')
CHANNEL_DETAILS_BUGS = (
    fault('cd_deleted_contact', 'channel_details.c format_item(): a channel contact whose slot was deleted shows an '
                                'empty value, not its number (codeplug_get_contact() reads a free slot as a contact)',
          'a deleted contact: its number: is "", expected "3"'),
)


@pytest.mark.parametrize('scenario, checks', plain(CHANNEL_DETAILS) + list(CHANNEL_DETAILS_BUGS))
def test_channel_details(check_c, scenario, checks):
    run_known(check_c, EDITORS, scenario, checks)


CHANNEL_GRID = ('cg_open', 'cg_arrows', 'cg_describe', 'cg_tiles_channel', 'cg_tiles_vfo', 'cg_same_places',
                'cg_rx_knob', 'cg_tx_knob', 'cg_card_typing', 'cg_saved', 'cg_power_off', 'cg_shared_tiles',
                'cg_dmr_filter', 'cg_simplex', 'cg_lockout', 'cg_value_page', 'cg_value_undo', 'cg_place',
                'cg_details', 'cg_channel_to_vfo', 'cg_vfo_to_channel', 'cg_vfo_to_new', 'cg_vfo_frequencies',
                'cg_scan_limits', 'cg_tone_scan', 'cg_add_to_zone')
CHANNEL_GRID_BUGS = (
    fault('cg_talkaround_channel', 'channel_actions.c: talkaround is one static flag for every channel '
                                   '(channel_actions_talkaround()), so after it is turned on for one repeater channel '
                                   'the next one transmits direct on its output too (audit C-28)',
          'another channel: talkaround off', "another channel's grid: talkaround off", 'back on channel 2: still off'),
    fault('cg_value_lockout_undo', 'channel_actions.c channel_actions_mark() / channel_actions_back_to_mark(): the '
                                   'lockout is written as it changes (lockouts_set_current()) and not kept aside, so '
                                   'Undo on the Lockout tile\'s value page leaves the new lockout',
          'Undo: the lockout off again'),
    fault('cg_tiles_no_tone', 'channel_details.c format_css(): a mode other than FM gets text(TEXT_N_A), not the '
                              'NA_MARK channel_details_grid_items() looks for, so the Tone and Tone(TX) tiles stay on '
                              'the grid of a DMR, P25, AM or SSB channel or VFO, showing N/A',
          'a DMR channel: no Tone tile', 'a DMR channel: no Tone(TX) tile', 'a DMR VFO: no Tone tile',
          'an AM channel: no Tone(TX) tile'),
    fault('cg_tx_knob_typed', 'channel_details.c apply_shift(): the TX knob steps from the shift it last picked '
                              '(shift_index), not from a TX frequency typed since (PR #553)',
          'typed +1 MHz, up: +1.5 MHz'),
    fault('cg_tx_knob_off_table', 'channel_details.c apply_shift(): after a typed offset that is no repeater shift the '
                                  'TX knob goes on from the shift the screen was opened with (PR #553)',
          'off the table, up: +0.6 MHz'),
    fault('cg_lockout_kept', 'channel_actions.c: the Lockout tile writes the skip flag past the edit, so leaving after '
                             'another change writes the old flag back (PR #554)',
          'added: kept after another change', 'removed: still off after another change'),
    fault('cg_vfo_switch', 'channel_details.c: the grid goes on editing VFO A after its VFO tile picks B (PR #555)',
          "VFO A's squelch kept", "VFO B's squelch changed"),
)


@pytest.mark.parametrize('scenario, checks', plain(CHANNEL_GRID) + list(CHANNEL_GRID_BUGS))
def test_channel_grid(check_c, scenario, checks):
    run_known(check_c, EDITORS, scenario, checks)


NUMBER_ENTRY = ('ne_tg', 'ne_pc', 'ne_all', 'ne_contact', 'ne_no_contacts', 'ne_limits', 'ne_own_id', 'ne_nxdn_id',
                'ne_gateway', 'ne_dtmf', 'ne_dgid', 'ne_ysf_room')
NUMBER_ENTRY_BUGS = (
    fixed('ne_ysf_room_ptt_locked'),
    fixed('ne_knob_codes'),
)


@pytest.mark.parametrize('scenario, checks', plain(NUMBER_ENTRY) + list(NUMBER_ENTRY_BUGS))
def test_number_entry(check_c, scenario, checks):
    run_known(check_c, EDITORS, scenario, checks)


CONTACTS = ('ct_list', 'ct_select_tx', 'ct_delete', 'ct_delete_clamps', 'ct_quick', 'ct_dtmf', 'ct_quick_key',
            'ct_new', 'ct_duplicate', 'ct_edit', 'ct_full', 'ct_save_error')


@pytest.mark.parametrize('scenario', CONTACTS)
def test_contacts(check_c, scenario):
    check_c(EDITORS, args=(scenario,))


OPTIONS = ('op_sound_rows', 'op_sound_silent', 'op_timeout_beep', 'op_rx_agc', 'op_rx_beep', 'op_vox', 'op_prompt',
           'op_tx_tones', 'op_saved_on_change', 'op_general', 'op_sat_elevation', 'op_ssb_tx', 'op_apo', 'op_gps',
           'op_radio', 'op_power_to_all', 'op_aprs_fields', 'op_aprs_smart_ranges', 'op_display', 'op_ranges',
           'op_main_menu_keys', 'op_row_numbers', 'op_digit_jump', 'op_p25_hang', 'op_aprs_denoise')
OPTIONS_BUGS = (
    fault('op_aprs_via_left', 'aprs_options.c via_change(): CLAMP() of an int against the APRS_VIA_* bounds, unsigned '
                              'macros: -1 compares as a large unsigned value, so LEFT at AFSK jumps to the last '
                              'choice, All (Both before #483)',
          'LEFT at AFSK: AFSK', 'LEFT at AFSK: stored AFSK'),
    fixed('op_quick_ids'),  # #546
)


@pytest.mark.parametrize('scenario,checks', plain(OPTIONS) + list(OPTIONS_BUGS))
def test_options(check_c, scenario, checks):
    run_known(check_c, EDITORS, scenario, checks)


PIN_LOCK = ('pl_set_boot', 'pl_set_kept', 'pl_set_flash_fails', 'pl_boot_tries', 'pl_boot_wait_again',
            'pl_lock_plain', 'pl_lock_with_pin', 'pl_lock_at_start')
PIN_LOCK_BUGS = (
    fault('pl_set_back', 'pin_screen.c handle(): Back closes the page on the key press, so its release reaches the '
                         'screen under it: the options list goes back too',
          'back: the list', 'LEFT on the row: off stays off, no PIN page'),
    fault('pl_set_flag_write_fails', 'pin_screen.c take(): security_set_boot_pin() / security_set_lock_pin() return '
                                     'nothing, so when the PIN is written but its switch is not, the page still plays '
                                     'the ACK',
          'so the error, not the ACK'),
    fault('pl_boot_wrong_wraps', 'pin_screen.c: the wrong PIN count is a uint8_t; after 255 wrong tries (about 2 h of '
                                 '30 s waits) it wraps to 0 and the next 4 go through without a wait',
          'the 256th wrong PIN: a wait', 'the right PIN refused during it'),
)


@pytest.mark.parametrize('scenario,checks', plain(PIN_LOCK) + list(PIN_LOCK_BUGS))
def test_pin_lock(check_c, scenario, checks):
    run_known(check_c, EDITORS, scenario, checks)


KEYS_HEARD = ('ks_capture', 'ks_refused', 'ks_long_and_side', 'ks_defaults', 'ks_power_off', 'lh_rows',
              'lh_moves_and_tx', 'lh_clear')
KEYS_HEARD_BUGS = (
    fault('ks_refused_ptt_beep', 'key_settings.c take(): a refused PTT sets its error with ui_key_beep(), which ui.c '
                                 'never plays for the PTT: it is heard on the next key',
          'PTT refused: the error then, not on the next key'),
    fault('ks_refused_side_beep', 'key_settings.c capture(): a side key held alone is refused on its long release, '
                                  'where ui.c plays no key beep: its ui_key_beep(SOUND_ERROR) is heard on the next key',
          'SK1 held alone: the error then, not on the next key'),
    fixed('lh_follows_caller'),
)


@pytest.mark.parametrize('scenario,checks', plain(KEYS_HEARD) + list(KEYS_HEARD_BUGS))
def test_keys_heard(check_c, scenario, checks):
    run_known(check_c, EDITORS, scenario, checks)


SMS = ('sms_notice_read', 'sms_list_change_over_reader', 'sms_resend_own_mode', 'sms_resend_refused_why',
       'sms_send_refused_why', 'sms_reply_own_mode', 'sms_delete', 'sms_rows', 'sms_compose', 'sms_quick_text_menu', 'sms_format_option')
SMS_BUGS = (
    fault('sms_quick_text_too_long', 'sms_screen.c insert(): a quick text is checked against the 255 octets typed, '
                                     'not the 140 characters sms.c sends, so three quick texts make a message that '
                                     'can never be sent (it says a DMR or M17 channel is needed)',
          'three quick texts of 60: no more than 140 characters', 'what is written can be sent'),
)


@pytest.mark.parametrize('scenario,checks', plain(SMS) + list(SMS_BUGS))
def test_sms(check_c, scenario, checks):
    run_known(check_c, EDITORS, scenario, checks)


QSO_PANEL = ('qp_dmr_known', 'qp_dmr_lookup', 'qp_dmr_alias_order', 'qp_dmr_called', 'qp_p25', 'qp_nxdn',
             'qp_callsign_modes')


QSO_PANEL_BUGS = (
    fault('qp_chips_shown', 'qso_panel.c chip_add(): the chips under the caller go left to right while they fit '
          '(by design), so the last one is left out in these common cases: a D-STAR repeater (8 characters) after '
          'the destination and the call time, a P25 NAC after a talk group with a name and its number',
          'D-STAR: its repeater', 'P25: the NAC beside a talk group with a name'),
)


@pytest.mark.parametrize('scenario,checks', plain(QSO_PANEL) + list(QSO_PANEL_BUGS))
def test_qso_panel(check_c, scenario, checks):
    run_known(check_c, EDITORS, scenario, checks)


# The transmit screen: the editors' program with the real tx_screen.c in place of its tx_screen_send_dtmf() fake
TX_SCREEN = CProgram(
    'tx_screen', sources=EDITORS.sources + ('tests/editors/tx_screen_test.c', 'tests/editors/tx_fakes.c',
                                            'src/app/tx_screen.c'),
    includes=EDITORS.includes, flags=EDITORS.flags + ('-DTX_SCREEN_ONLY',),
)
TX = ('tx_fm_ptt', 'tx_refused', 'tx_latch', 'tx_latch_refused', 'tx_latch_quick_tap', 'tx_timeout', 'tx_timeout_beeps',
      'tx_dmr_beep', 'tx_no_repeater', 'tx_signal_keys', 'tx_dtmf_sequence')
TX_BUGS = (
    fixed('tx_dtmf_ptt_locked'),
)


@pytest.mark.parametrize('scenario, checks', plain(TX) + list(TX_BUGS))
def test_tx_screen(check_c, scenario, checks):
    run_known(check_c, TX_SCREEN, scenario, checks)


# The satellite screen: the editors' program with the real satellite_screen.c and satellite.c
SATELLITE_SCREEN = CProgram(
    'satellite_screen', sources=EDITORS.sources + ('tests/editors/satellite_screen_test.c',
                                                   'tests/editors/satellite_fakes.c', 'tests/editors/datetime_fields.c',
                                                   'src/app/satellite_screen.c',
                                                   'src/services/satellite.c'),
    includes=EDITORS.includes + ('tests/position',), flags=EDITORS.flags + ('-DSATELLITE_SCREEN_ONLY',),
)
SATELLITE = ('sat_not_ready', 'sat_kept', 'sat_list', 'sat_pass', 'sat_pass_no_tone', 'sat_in_pass', 'sat_passes',
             'sat_filter', 'sat_filter_default', 'sat_signal_view')
SATELLITE_BUGS = (
    fixed('sat_ptt_locked'),
    fault('sat_filter_repredicted', "satellite_screen.c enter() (#508): the filter now on at the start, the list keeps "
                                    "the last visit's entries while the maxima of passes predicted again (another "
                                    "place, new keps) are worked out: build_entries() skips while filter_pending, and "
                                    "enter() does not empty the list as # does, so the old (satellite, pass) picks "
                                    "are shown over the new passes until the maxima are known",
          'another place: no list before the maxima of its passes are known',
          'another place: its passes above the threshold'),
)


@pytest.mark.parametrize('scenario, checks', plain(SATELLITE) + list(SATELLITE_BUGS))
def test_satellite_screen(check_c, scenario, checks):
    run_known(check_c, SATELLITE_SCREEN, scenario, checks)


# The FM radio: the editors' program with the real fm_radio.c over its receiver's API
FM_RADIO = CProgram(
    'fm_radio', sources=EDITORS.sources + ('tests/editors/fm_radio_test.c', 'tests/editors/fm_fakes.c',
                                           'src/app/fm_radio.c'),
    includes=EDITORS.includes, flags=EDITORS.flags + ('-DFM_RADIO_ONLY',),
)
FM = ('fm_saved_state', 'fm_saved_version', 'fm_saved_valid', 'fm_keys', 'fm_squelch', 'fm_kept', 'fm_channel_first', 'fm_call_taken', 'fm_busy_at_start', 'fm_shown')


@pytest.mark.parametrize('scenario', FM)
def test_fm_radio(check_c, scenario):
    check_c(FM_RADIO, args=(scenario,))


# The GPS screen: the editors' program with the real gps_screen.c
GPS_SCREEN = CProgram(
    'gps_screen', sources=EDITORS.sources + ('tests/editors/gps_screen_test.c', 'tests/editors/datetime_fields.c',
                                             'src/app/gps_screen.c'),
    includes=EDITORS.includes, flags=EDITORS.flags + ('-DGPS_SCREEN_ONLY',),
)
GPS = ('gps_locator', 'gps_shown_position', 'gps_switch', 'gps_sky')
GPS_BUGS = (
    fixed('gps_status'),
    fixed('bar_second_item'),
)


@pytest.mark.parametrize('scenario, checks', plain(GPS) + list(GPS_BUGS))
def test_gps_screen(check_c, scenario, checks):
    run_known(check_c, GPS_SCREEN, scenario, checks)


# The radio information: the editors' program with the real radio_info.c
RADIO_INFO = CProgram(
    'radio_info', sources=EDITORS.sources + ('tests/editors/radio_info_test.c', 'tests/editors/datetime_fields.c',
                                             'src/app/radio_info.c'),
    includes=EDITORS.includes, flags=EDITORS.flags + ('-DRADIO_INFO_ONLY',),
)
RADIO_INFO_SCENARIOS = ('ri_list', 'ri_time', 'ri_time_keys', 'ri_date', 'ri_location', 'ri_location_keys',
                        'ri_location_erase', 'ri_location_kept', 'ri_graph')
RADIO_INFO_BUGS = (
    fault('ri_impossible_date', "radio_info.c set_entry(): a date is checked for day <= 31 only, so 2026-02-31 is "
          "taken and datetime_from_fields() sets the clock to 3 March, a date not typed",
          '31 February refused', 'the clock not moved to 3 March'),
    fault('ri_location_past_pole', "radio_info.c set_entry(): only the degrees are checked (lat > 90), so 90.5 N is "
          "taken as the radio's place, past the pole", '90.5 N refused', 'not set to 90.5 N'),
    fault('ri_location_past_date_line', "radio_info.c set_entry(): only the degrees are checked (lon > 180), so "
          "180.5 E is taken as the radio's place, past the date line", '180.5 E refused', 'not set to 180.5 E'),
)


@pytest.mark.parametrize('scenario,checks', plain(RADIO_INFO_SCENARIOS) + list(RADIO_INFO_BUGS))
def test_radio_info(check_c, scenario, checks):
    run_known(check_c, RADIO_INFO, scenario, checks)


# The UI task's own loop (src/ui/ui.c ui_task()): its queue, frames, timer, notices and key beeps, the screens and
# the services below faked. The C test is tests/editors/ui_loop_test.c, one scenario a run
UI_LOOP = CProgram(
    'ui_loop',
    sources=('tests/editors/ui_loop_test.c', 'tests/lib/c/scenario.c', 'src/ui/ui.c'),
    includes=('tests/lib/c', 'src/ui', 'src/ui/text', 'src/ui/widgets', 'src/services', 'src/graphics',
              'src/graphics/fonts', 'src/drivers', 'src/dmr', 'src/hal', 'src/config', 'src/freertos/include',
              'src/freertos/portable/CK803'),
    # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC
    flags=('-Wno-asm-operand-widths',),
)

UI_LOOP_SCENARIOS = ('u_start', 'u_frames', 'u_data_merge', 'u_timer', 'u_timer_repeat', 'u_flood', 'u_notice',
                     'u_beeps', 'u_tune', 'u_under', 'u_capture')
UI_LOOP_BUGS = ()


@pytest.mark.parametrize('scenario,checks', plain(UI_LOOP_SCENARIOS) + list(UI_LOOP_BUGS))
def test_ui_loop(check_c, scenario, checks):
    run_known(check_c, UI_LOOP, scenario, checks)


# The CPS, hotspot, RSSI and boot screens and the zone list's menus: the editors' program with the real cps_screen.c,
# hotspot_screen.c, rssi_screen.c, boot_screen.c and zone_list.c over their services' fakes (screens_fakes.c)
SCREENS = CProgram(
    'screens', sources=EDITORS.sources + ('tests/editors/screens_fakes.c', 'tests/editors/cps_screen_test.c',
                                          'tests/editors/hotspot_screen_test.c', 'tests/editors/rssi_screen_test.c',
                                          'tests/editors/boot_screen_test.c', 'tests/editors/zone_list_test.c',
                                          'src/app/cps_screen.c', 'src/app/hotspot_screen.c', 'src/app/rssi_screen.c',
                                          'src/app/boot_screen.c', 'src/app/zone_list.c'),
    includes=EDITORS.includes, flags=EDITORS.flags + ('-DSCREENS_ONLY',),
)

CPS_SCREEN = ('cps_read_shown', 'cps_parts', 'cps_write_shown', 'cps_progress', 'cps_keys', 'cps_close',
              'cps_close_then_more')
CPS_SCREEN_BUGS = (
    fault('cps_dmr_ids', "cps_screen.c ranges[]: the DMR ID database's parts are at 0x30000 and 0x8F000, the CPS's "
          "addresses without the 0x20000 it adds on the DM-32 (dmr_ids.c LOCATION_1 and LOCATION_2_N_FORMAT, "
          "cable_link.c DMR_IDS_AREA_1 and _2: 0x50000, 0xAF400): the database's first octets show 50 %, three "
          "quarters into it shows Codeplug, its second part RX groups",
          "the database's start: 0%", 'three quarters in: DMR ID database',
          'its second part (0xAF400): DMR ID database'),
    fault('cps_over_hotspot', "hotspot_screen.c leave() / enter(): a hotspot event during a CPS read pushes the "
          "hotspot screen again over the CPS screen; after the CPS's close and the hotspot's end the radio stays on the "
          'CPS screen (Reading), the right key doing nothing',
          'a hotspot event: the hotspot screen not pushed again', 'both ended: home again'),
)


@pytest.mark.parametrize('scenario,checks', plain(CPS_SCREEN) + list(CPS_SCREEN_BUGS))
def test_cps_screen(check_c, scenario, checks):
    run_known(check_c, SCREENS, scenario, checks)


HOTSPOT_SCREEN = ('hs_start', 'hs_waiting', 'hs_idle', 'hs_rx_call', 'hs_tx_call', 'hs_keys_mmdvm', 'hs_bluedv_back',
                  'hs_ended', 'hs_channel_kept')
HOTSPOT_SCREEN_BUGS = (
    fault('hs_after_cps', "hotspot_screen.c leave() / enter(): after a CPS read over the hotspot screen, the "
          "hotspot's next event (a call) pushes a second hotspot screen; when the hotspot ends one goes and the radio "
          'stays on the other (the last call), the right key doing nothing',
          'a call: one hotspot screen', 'ended: home'),
    fault('hs_end_under_cps', "hotspot_screen.c handle() / enter(): the hotspot's end comes while the CPS screen is "
          "on top, which ignores it; after the CPS's close the hotspot screen is back and stays, the hotspot ended, "
          'the right key doing nothing', 'both ended: home'),
    fault('hs_settings_power', "hotspot_screen.c draw(): with MMDVMHost's RF level at 100 % (255, hotspot.h "
          "power_level -1) the hotspot transmits at the settings' power (hotspot.c), and the screen shows no power",
          "the settings' power: 5W"),
)


@pytest.mark.parametrize('scenario,checks', plain(HOTSPOT_SCREEN) + list(HOTSPOT_SCREEN_BUGS))
def test_hotspot_screen(check_c, scenario, checks):
    run_known(check_c, SCREENS, scenario, checks)


RSSI_SCREEN = ('rssi_shown', 'rssi_dmr', 'rssi_no_channel', 'rssi_refresh', 'rssi_raw', 'rssi_back')
RSSI_SCREEN_BUGS = (
    fault('rssi_mode_m17', "rssi_screen.c draw(): the mode's box is DMR or else FM, as rssi_screen.h's digital "
          "field has it (two modes, the main firmware's); the manual's RSSI screen shows the mode, and an M17 channel's "
          'box says FM', "an M17 channel: M17 on the mode's box, not FM"),
)


@pytest.mark.parametrize('scenario,checks', plain(RSSI_SCREEN) + list(RSSI_SCREEN_BUGS))
def test_rssi_screen(check_c, scenario, checks):
    run_known(check_c, SCREENS, scenario, checks)


BOOT_SCREEN = ('boot_when', 'boot_image', 'boot_timing', 'boot_key')


@pytest.mark.parametrize('scenario', BOOT_SCREEN)
def test_boot_screen(check_c, scenario):
    check_c(SCREENS, args=(scenario,))


ZONE_LIST = ('zl_main_menu', 'zl_grid_add')


@pytest.mark.parametrize('scenario', ZONE_LIST)
def test_zone_list_menus(check_c, scenario):
    check_c(SCREENS, args=(scenario,))
