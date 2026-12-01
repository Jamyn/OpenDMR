"""DMR's Voice LC header and Terminator with LC as whole bursts: the firmware's encoding against bursts made from ETSI
TS 102 361-1 Annex B without it (tests/dmr/make_lc_vectors.py), then decoded field by field, with single bit and byte
errors corrected and double byte errors refused. The C test is tests/dmr/lc_test.c"""
from testlib.cc import CProgram

LC = CProgram('dmr_lc', sources=('tests/dmr/lc_test.c', 'src/services/dmr_l2.c', 'src/services/crc.c'),
              includes=('src/services',))


def test_dmr_lc(check_c):
    check_c(LC)
