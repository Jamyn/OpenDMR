"""src/services/m17_core.c's stream receiver on damaged input, each followed by a good call: the C test is
tests/m17/rx_corpus_test.c"""
from testlib.cc import CProgram

M17_RX = CProgram('m17_rx_corpus', sources=('tests/m17/rx_corpus_test.c', 'src/services/m17_core.c',
                                            'src/services/crc.c'),
                  includes=('src/services', 'tests/lib/c'))


def test_m17_rx(check_c):
    check_c(M17_RX)
