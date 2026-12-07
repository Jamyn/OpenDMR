"""src/services/m17_core.c's stream receiver on damaged input, each followed by a good call: the C test is
tests/m17/rx_corpus_test.c; a call joined late, fresh and after an SMS packet: tests/m17/rx_after_packet_test.c"""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run as run_known

M17_RX = CProgram('m17_rx_corpus', sources=('tests/m17/rx_corpus_test.c', 'src/services/m17_core.c',
                                            'src/services/crc.c'),
                  includes=('src/services', 'tests/lib/c'))
M17_AFTER_PACKET = CProgram('m17_rx_after_packet', sources=('tests/m17/rx_after_packet_test.c', 'tests/lib/c/scenario.c',
                                                            'src/services/m17_core.c', 'src/services/crc.c'),
                            includes=('src/services', 'tests/lib/c'))

BUGS = (
    fault('late_voice_after_sms', "m17_core.c m17_rx_reset(): the packet mode an SMS's LSF set is kept after the "
          "packet, so a voice call joined late is taken for packet frames: every other frame and its end bit lost, "
          "until the next transmission (audit C-15)",
          'every voice frame heard', 'the frames in order, 40 to 69', 'the voice intact',
          'the end bit on the last frame only'),
)


def test_m17_rx(check_c):
    check_c(M17_RX)


@pytest.mark.parametrize('scenario,checks', plain(('late_voice_fresh',)) + list(BUGS))
def test_m17_rx_after_packet(check_c, scenario, checks):
    run_known(check_c, M17_AFTER_PACKET, scenario, checks)
