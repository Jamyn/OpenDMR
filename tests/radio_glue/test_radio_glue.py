"""The receivers' glue (src/services/{nxdn,m17,ysf,dstar}_radio.c) on the PC: afrx.c and the layers below faked
(tests/radio_glue/fakes.c), the protocol cores the firmware's own. Receive from calls made with each core's
transmitter; transmit decoded with each core's receiver, not the glue's."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run as run_known

GLUE = CProgram(
    'radio_glue',
    sources=('tests/radio_glue/harness.c', 'tests/radio_glue/fakes.c', 'tests/radio_glue/channel.c',
             'tests/radio_glue/nxdn_glue_test.c', 'tests/radio_glue/m17_glue_test.c',
             'tests/radio_glue/ysf_glue_test.c', 'tests/radio_glue/dstar_glue_test.c',
             # the glue under test, its core, last heard
             'src/services/nxdn_radio.c', 'src/services/nxdn_core.c', 'src/services/fsk4.c',
             'src/services/last_heard.c',
             'src/services/m17_radio.c', 'src/services/m17_core.c', 'src/services/m17_demod.c', 'src/services/crc.c',
             'src/services/ysf_radio.c', 'src/services/ysf_core.c', 'src/services/p25_demod.c',
             # ysf_core.c's AMBE+2 and FEC (as tests/ysf)
             'vocoder/c/ambe/ambe_frame.c', 'vocoder/c/ambe/ambe_tables.c', 'p25/c/p25/p25_fec.c',
             'p25/c/imbe/imbe_frame.c',
             'src/services/dstar_radio.c', 'src/services/dstar_core.c', 'src/services/dstar_demod.c'),
    includes=('tests/radio_glue', 'src/services', 'src/dmr', 'src/ui', 'src/ui/text', 'src/hal', 'src/drivers', 'src/config',
              'src/freertos/include', 'src/freertos/portable/CK803', 'vocoder/c/ambe', 'p25/c/p25', 'p25/c/imbe'),
    # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC;
    # src/services/nxdn_core.c:192 shifts a negative correlation left (as tests/nxdn): defined by GCC
    flags=('-Wno-unused-parameter', '-Wno-asm-operand-widths', '-fno-sanitize=shift-base'),
)

NXDN = ('nx_rx_group_call', 'nx_rx_timeout', 'nx_rx_individual_ours', 'nx_rx_individual_other', 'nx_rx_other_ran', 'nx_rx_ignored_then_late', 'nx_rx_late_other_unit',
        'nx_rx_late_entry', 'nx_rx_two_calls', 'nx_rx_noise', 'nx_rx_playback_full', 'nx_rx_stop_start',
        'nx_tx_group_call', 'nx_tx_partial', 'nx_tx_individual_low', 'nx_tx_key_fails', 'nx_tx_lead_clamp',
        'nx_tx_ptt', 'nx_loopback')
NXDN_BUGS = ()


@pytest.mark.parametrize('scenario,checks', plain(NXDN) + list(NXDN_BUGS))
def test_nxdn_glue(check_c, scenario, checks):
    run_known(check_c, GLUE, scenario, checks)


M17 = ('m17_rx_call', 'm17_rx_eot', 'm17_rx_timeout', 'm17_rx_late_lich', 'm17_rx_muted', 'm17_rx_playback_full', 'm17_rx_noise',
       'm17_rx_sms', 'm17_rx_stop_start', 'm17_tx_call', 'm17_tx_partial', 'm17_tx_dc_block', 'm17_tx_key_fails',
       'm17_tx_underruns_low', 'm17_tx_sms', 'm17_tx_ptt', 'm17_loopback')
M17_BUGS = ()


@pytest.mark.parametrize('scenario,checks', plain(M17) + list(M17_BUGS))
def test_m17_glue(check_c, scenario, checks):
    run_known(check_c, GLUE, scenario, checks)


YSF = ('ysf_rx_call', 'ysf_rx_late', 'ysf_rx_late_caller', 'ysf_rx_timeout', 'ysf_rx_other_dgid', 'ysf_rx_muted',
       'ysf_rx_playback_full', 'ysf_rx_noise', 'ysf_rx_stop_start', 'ysf_tx_call', 'ysf_tx_partial', 'ysf_tx_lead',
       'ysf_tx_key_fails', 'ysf_tx_dgid_range', 'ysf_dtmf', 'ysf_tx_ptt', 'ysf_loopback')
YSF_BUGS = ()


@pytest.mark.parametrize('scenario,checks', plain(YSF) + list(YSF_BUGS))
def test_ysf_glue(check_c, scenario, checks):
    run_known(check_c, GLUE, scenario, checks)


DSTAR = ('ds_rx_call', 'ds_rx_late', 'ds_rx_bad_header', 'ds_rx_timeout', 'ds_rx_playback_full', 'ds_rx_noise',
         'ds_rx_stop_start', 'ds_tx_call', 'ds_tx_repeater', 'ds_tx_settings_bad', 'ds_tx_route_fixed',
         'ds_tx_partial_lead', 'ds_tx_key_fails', 'ds_tx_ptt', 'ds_loopback')
DSTAR_BUGS = ()


@pytest.mark.parametrize('scenario,checks', plain(DSTAR) + list(DSTAR_BUGS))
def test_dstar_glue(check_c, scenario, checks):
    run_known(check_c, GLUE, scenario, checks)
