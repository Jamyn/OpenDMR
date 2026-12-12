"""An NXDN48 call sent by nxdn_core.c's transmitter and received again by its receiver from 8 kHz samples: source,
destination, RAN, every voice frame, the end, then a second call; the same at NXDN96's 4800 symbols/s (#510), and not
found by a receiver at the other rate. The C test is tests/nxdn/loopback_test.c"""
import pytest

from testlib.cc import CProgram

LOOPBACK = CProgram('nxdn_loopback', sources=('tests/nxdn/loopback_test.c', 'src/services/nxdn_core.c',
                                              'src/services/fsk4.c'),
                    includes=('src/services',),
                    # src/services/nxdn_core.c:192 shifts a negative correlation left (`(int64_t)dot << Q`): undefined in
                    # ISO C, defined by GCC (manual, "Integers implementation"), which builds the firmware: not a bug
                    flags=('-fno-sanitize=shift-base',))


def test_nxdn_loopback(check_c):
    check_c(LOOPBACK)


@pytest.mark.parametrize('scenario', ('truncated', 'corrupt'))
def test_nxdn_recovers_after_damaged_header(check_c, scenario):
    check_c(LOOPBACK, args=(scenario,))


@pytest.mark.parametrize('scenario', ('nxdn96', 'nxdn96_on_48'))
def test_nxdn96_loopback(check_c, scenario):
    check_c(LOOPBACK, args=(scenario,))
