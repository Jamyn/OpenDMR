"""NXDN's SACCH and FACCH1 coding: clean codewords decoded, every single transmitted-bit error corrected, wrong check
bits under valid FEC rejected. The C test is tests/nxdn/coding_test.c (it includes src/services/nxdn_core.c)"""
from testlib.cc import CProgram

CODING = CProgram('nxdn_coding', sources=('tests/nxdn/coding_test.c', 'src/services/fsk4.c'),
                  includes=('src/services',))


def test_nxdn_coding(check_c):
    check_c(CODING)
