"""The MDC1200 PTT ID packet (src/services/mdc1200.c) decoded back as a receiver does it: preamble, sync,
deinterleave, the rate 1/2 code's parity and the CRC, anchored on the UV-K5 encoder's packet. The C test is
tests/tx_core/mdc1200_test.c."""
from testlib.cc import CProgram

MDC1200 = CProgram('tx_mdc1200', sources=('tests/tx_core/mdc1200_test.c', 'src/services/mdc1200.c',
                                          'src/services/crc.c'), includes=('src/services',))


def test_mdc1200(check_c):
    check_c(MDC1200)
