"""The receivers' glue (src/services/{nxdn,m17,ysf,dstar,p25}_radio.c) on the PC: afrx.c and the layers below faked
(tests/radio_glue/fakes.c), the protocol cores the firmware's own. Receive from calls made with each core's
transmitter; transmit decoded with each core's receiver, not the glue's."""
import pytest

from testlib import ROOT
from testlib.cc import CProgram
from testlib.known_fault import fault, fixed, plain, run as run_known

# audit C-05: dstar_radio_heard_within() (the scan's D-STAR signal) comes with its fix; until then the glue test is
# built without it and ds_rx_heard is a known fault
_DSTAR_HEARD = 'dstar_radio_heard_within' in (ROOT / 'src/services/dstar_radio.h').read_text(encoding='utf-8')

GLUE = CProgram(
    'radio_glue',
    sources=('tests/radio_glue/harness.c', 'tests/lib/c/scenario.c', 'tests/radio_glue/fakes.c', 'tests/radio_glue/channel.c',
             'tests/radio_glue/nxdn_glue_test.c', 'tests/radio_glue/m17_glue_test.c',
             'tests/radio_glue/ysf_glue_test.c', 'tests/radio_glue/dstar_glue_test.c',
             # the glue under test, its core, last heard
             'src/services/nxdn_radio.c', 'src/services/nxdn_core.c', 'src/services/fsk4.c',
             'src/services/last_heard.c',
             'src/services/m17_radio.c', 'src/services/m17_core.c', 'src/services/m17_demod.c', 'src/services/crc.c',
             'src/services/ysf_radio.c', 'src/services/ysf_core.c', 'src/services/p25_demod.c', 'src/services/ysf_gps.c',
             # ysf_core.c's AMBE+2 and FEC (as tests/ysf)
             'vocoder/c/ambe/ambe_frame.c', 'vocoder/c/ambe/ambe_tables.c', 'p25/c/p25/p25_fec.c',
             'p25/c/imbe/imbe_frame.c',
             'src/services/dstar_radio.c', 'src/services/dstar_core.c', 'src/services/dstar_demod.c',
             'tests/radio_glue/p25_glue_test.c', 'src/services/p25_radio.c', 'p25/c/p25/p25_frame.c',
             'p25/c/p25/p25_tsbk.c', 'p25/c/p25/p25_trunking.c',
             # the test tone's cosine (imbe_fx.h cos_q12)
             'p25/c/imbe/imbe_tables.c'),
    includes=('tests/radio_glue', 'tests/lib/c', 'src/services', 'src/dmr', 'src/ui', 'src/ui/text', 'src/hal', 'src/drivers', 'src/config',
              'src/freertos/include', 'src/freertos/portable/CK803', 'vocoder/c/ambe', 'p25/c/p25', 'p25/c/imbe'),
    # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC;
    # src/services/nxdn_core.c:192 shifts a negative correlation left (as tests/nxdn): defined by GCC
    flags=('-Wno-unused-parameter', '-Wno-asm-operand-widths', '-fno-sanitize=shift-base',
           *(('-DDSTAR_HEARD_WITHIN',) if _DSTAR_HEARD else ())),
)

NXDN = ('nx_rx_group_call', 'nx_rx_timeout', 'nx_rx_individual_ours', 'nx_rx_individual_other', 'nx_rx_other_ran', 'nx_rx_ignored_then_late', 'nx_rx_late_other_unit',
        'nx_rx_late_entry', 'nx_rx_two_calls', 'nx_rx_noise', 'nx_rx_playback_full', 'nx_rx_stop_start',
        'nx_tx_group_call', 'nx_tx_partial', 'nx_tx_individual_low', 'nx_tx_key_fails', 'nx_tx_lead_clamp',
        'nx_tx_ptt', 'nx_loopback', 'nx_rx_parts')
NXDN_BUGS = (
    fault('nx_rx_other_unit_facch', "audit C-21: nxdn_radio.c on_frame(): in another unit's individual call (ignored), "
          "any FACCH1 with a good CRC clears 'ignored', and message() returns early for a message that is not a VCALL "
          "or TX_REL: the call's next frames are played until its SACCH superframe's VCALL",
          "a FACCH1 of another message in another unit's call: not shown",
          "a FACCH1 of another message in another unit's call: its voice not decoded",
          "a FACCH1 of another message in another unit's call: the speaker not readied again"),
    fault('nx_rx_other_ran_bad_sacch', "audit C-21: nxdn_radio.c on_frame() checks the RAN only when the SACCH holds: "
          "a frame of another RAN with its SACCH lost and its FACCH1 VCALL holding begins that call (shown, last heard, "
          "the speaker on)",
          'RAN 9 on a RAN 5 channel, its first SACCH lost: not shown',
          'RAN 9, its first SACCH lost: the speaker never readied',
          'RAN 9, its first SACCH lost: not in last heard'),
    fault('nx_rx_encrypted', "nxdn_radio.c message() does not read the VCALL's cipher type (octet 7): an encrypted "
          "call's voice is decoded and played (audit C-09)", 'encrypted: no voice decoded'),
)


@pytest.mark.parametrize('scenario,checks', plain(NXDN) + list(NXDN_BUGS))
def test_nxdn_glue(check_c, scenario, checks):
    run_known(check_c, GLUE, scenario, checks)


M17 = ('m17_rx_call', 'm17_rx_eot', 'm17_rx_timeout', 'm17_rx_late_lich', 'm17_rx_late_lich_misread', 'm17_rx_muted', 'm17_rx_playback_full', 'm17_rx_noise',
       'm17_rx_sms', 'm17_rx_stop_start', 'm17_tx_call', 'm17_tx_partial', 'm17_tx_dc_block', 'm17_tx_key_fails',
       'm17_tx_underruns_low', 'm17_tx_sms', 'm17_tx_sms_stop', 'm17_tx_ptt', 'm17_loopback', 'm17_rx_parts')
M17_BUGS = (
    fault('m17_rx_retune', "audit C-05: m17_radio.c sets heard on every stream frame in a call, those read on the "
          "noise without their sync too; a retune keeps the receiver locked for up to 3 of them: the scan's next "
          "channel paused on the last one's call", 'the transmitter gone, its call read on: not heard in the last 250 ms'),
    fault('m17_rx_late_encrypted', "m17_radio.c: a stream joined late is decoded as voice until the LICH's six chunks "
          "rebuild its LSF, though the chunk with its TYPE (encrypted) came first (audit C-09)",
          'joined late, encrypted: nothing decoded'),
)


@pytest.mark.parametrize('scenario,checks', plain(M17) + list(M17_BUGS))
def test_m17_glue(check_c, scenario, checks):
    run_known(check_c, GLUE, scenario, checks)


YSF = ('ysf_rx_call', 'ysf_rx_late', 'ysf_rx_late_caller', 'ysf_rx_timeout', 'ysf_rx_other_dgid', 'ysf_rx_muted',
       'ysf_rx_playback_full', 'ysf_rx_noise', 'ysf_rx_stop_start', 'ysf_tx_call', 'ysf_tx_partial', 'ysf_tx_lead',
       'ysf_tx_key_fails', 'ysf_tx_dgid_range', 'ysf_dtmf', 'ysf_dtmf_stop', 'ysf_tx_ptt', 'ysf_loopback',
       # #483: the GPS packet (ysf_gps.c) against ysf/facts.md; a call's position, ours in our calls, the beacon
       'ysf_gps_captures', 'ysf_gps_layout', 'ysf_gps_round_trip', 'ysf_gps_limits', 'ysf_gps_refused',
       'ysf_gps_reassembly', 'ysf_rx_gps', 'ysf_rx_gps_none', 'ysf_rx_gps_late', 'ysf_tx_gps', 'ysf_tx_gps_off',
       'ysf_gps_beacon')
YSF_BUGS = (
    fixed('ysf_dtmf_no_callsign'),
)


@pytest.mark.parametrize('scenario,checks', plain(YSF) + list(YSF_BUGS))
def test_ysf_glue(check_c, scenario, checks):
    run_known(check_c, GLUE, scenario, checks)


DSTAR = ('ds_rx_call', 'ds_rx_late', 'ds_rx_bad_header', 'ds_rx_timeout', 'ds_rx_playback_full', 'ds_rx_noise',
         'ds_rx_stop_start', 'ds_tx_call', 'ds_tx_repeater', 'ds_tx_settings_bad', 'ds_tx_route_fixed',
         'ds_tx_partial_lead', 'ds_tx_key_fails', 'ds_tx_ptt', 'ds_loopback', 'ds_rx_parts')
DSTAR_BUGS = (
    fault('ds_rx_heard', "audit C-05: dstar_radio.c has no frame-heard signal (dstar_radio_heard_within()), so the "
          "scan and the dual watch read D-STAR as analog, by the FM carrier, never set there: a D-STAR call never "
          "stops them", 'a header: heard', 'joined late, the next data sync: heard'),
)


@pytest.mark.parametrize('scenario,checks', plain(DSTAR) + list(DSTAR_BUGS))
def test_dstar_glue(check_c, scenario, checks):
    run_known(check_c, GLUE, scenario, checks)


P25 = ('p25_rx_call', 'p25_rx_late', 'p25_rx_frames_early', 'p25_rx_timeout', 'p25_rx_short_gap',
       'p25_rx_tdulc', 'p25_rx_other_nac', 'p25_rx_encrypted', 'p25_rx_late_encrypted', 'p25_rx_lc_encrypted_clear_algid', 'p25_rx_unit_call', 'p25_rx_lc_bad', 'p25_rx_repeat', 'p25_rx_playback_full',
       'p25_rx_retune', 'p25_rx_stop_start', 'p25_trunk_follow', 'p25_trunk_no_voice', 'p25_trunk_drop', 'p25_trunk_hang',
       'p25_trunk_off', 'p25_trunk_lockout', 'p25_trunk_encrypted', 'p25_trunk_voice_encrypted',
       'p25_trunk_filter_tg', 'p25_trunk_filter_rxg', 'p25_trunk_refused', 'p25_trunk_return_refused', 'p25_tx_call', 'p25_tx_partial',
       'p25_tx_rf_after', 'p25_tx_lead', 'p25_tx_fifo_full', 'p25_tx_key_fails', 'p25_tx_test_frames', 'p25_tx_tone', 'p25_tx_target',
       'p25_tx_ptt', 'p25_loopback', 'p25_rx_parts')
P25_BUGS = (
    fault('p25_rx_no_tdu', "p25_radio.c call_begin(): an HDU while the last call is still on (its TDU lost) keeps that "
          "call: the new talk group shown with the last caller, and last heard given the last caller on the new talk "
          "group, until the LDU1's link control", "not 1234's", 'last heard: 1234 never on 200'),
    fault('p25_rx_late_encrypted_lc', "p25_radio.c unit(): the LDU1 link control's service options (0x40 encrypted) "
          "are not read, so an encrypted call joined late is played until an LDU2's encryption sync (audit C-09)",
          'the first LDU1 in: encrypted', 'none played after the first LDU1'),
)


@pytest.mark.parametrize('scenario,checks', plain(P25) + list(P25_BUGS))
def test_p25_glue(check_c, scenario, checks):
    run_known(check_c, GLUE, scenario, checks)


# *_rx_parts: a call fed a few samples at a time, as afrx.c's read_parts gives them (#485)

# The receivers' task itself (src/services/afrx.c, faked in GLUE above): the recording's halves to a receiver, the PTT,
# data, the samples' clock, the transmit FIFO. The C test is tests/radio_glue/afrx_test.c
AFRX = CProgram(
    'afrx',
    sources=('tests/radio_glue/afrx_test.c', 'tests/lib/c/scenario.c', 'src/services/afrx.c'),
    includes=('tests/lib/c', 'src/services', 'src/dmr', 'src/ui', 'src/ui/text', 'src/hal', 'src/drivers', 'src/config',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC
    flags=('-Wno-asm-operand-widths',),
)

AFRX_SCENARIOS = ('a_start_stop', 'a_halves', 'a_missed', 'a_missed_even', 'a_ptt', 'a_data', 'a_data_stale', 'a_clock',
                  'a_fifo', 'a_parts')  # a_parts: #485's read_parts
AFRX_BUGS = (
    fault('a_missed_early', "afrx.c task_main(): the halves missed are counted as (now - last_half) / 32 ms - 1, "
          "truncated: two halves lost, the half after them read sooner after its end than half 10 was, counted as one",
          'the halves that went by unread counted'),
    fault('a_parts_latency', "p25_phy.c afrec_read() (lines 341-343): in parts the half being written is given up "
          "LATE_US (30 ms) after its switch was seen, 2 ms before the modem's 32 ms half ends, so its samples from "
          "~28 ms come only at the half's end, some 5 ms late (#485; as tests/p25 afrec_parts_never_late)",
          'each sample to the receiver within 4 ms of its recording'),
)


@pytest.mark.parametrize('scenario,checks', plain(AFRX_SCENARIOS) + list(AFRX_BUGS))
def test_afrx(check_c, scenario, checks):
    run_known(check_c, AFRX, scenario, checks)

# afrx_sample_us() past 9.32 h of receive, the task's clock set directly. The C test is tests/radio_glue/afrx_clock_test.c
AFRX_CLOCK = CProgram(
    'afrx_clock',
    sources=('tests/radio_glue/afrx_clock_test.c', 'tests/lib/c/scenario.c'),
    includes=AFRX.includes,
    flags=AFRX.flags,
)
AFRX_CLOCK_BUGS = (
    fixed('clock_after_wrap'),
    fixed('clock_edges'),
)


@pytest.mark.parametrize('scenario,checks', plain(('clock_before_wrap',)) + list(AFRX_CLOCK_BUGS))
def test_afrx_clock(check_c, scenario, checks):
    run_known(check_c, AFRX_CLOCK, scenario, checks)
