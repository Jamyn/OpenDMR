"""NXDN's frame sync word, LICH and PN9 scrambler against vectors from outside the firmware (MMDVMHost's scrambler
table and LICH parity, TS 1-A), sent and received again. The C test is tests/nxdn/lich_test.c (it includes
src/services/nxdn_core.c)"""
from testlib.cc import CProgram

LICH = CProgram('nxdn_lich', sources=('tests/nxdn/lich_test.c', 'src/services/fsk4.c'),
                includes=('src/services',),
                # src/services/nxdn_core.c:192 shifts a negative correlation left: defined by GCC, which builds the
                # firmware (see tests/nxdn/test_loopback.py)
                flags=('-fno-sanitize=shift-base',))


def test_nxdn_lich(check_c):
    check_c(LICH)
