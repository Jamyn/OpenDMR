"""When the NXDN receiver believes a call is on the air: two traffic frames in step, of one RAN (nxdn_evidence_add(),
the frames' in_step), so the radio's own noise begins no call. The C test is tests/nxdn/evidence_test.c"""
from testlib.cc import CProgram

EVIDENCE = CProgram('nxdn_evidence', sources=('tests/nxdn/evidence_test.c', 'src/services/nxdn_core.c',
                                              'src/services/fsk4.c'),
                    includes=('src/services',),
                    # src/services/nxdn_core.c:192 shifts a negative correlation left: defined by GCC, which builds
                    # the firmware (see tests/nxdn/test_loopback.py)
                    flags=('-fno-sanitize=shift-base',))


def test_nxdn_evidence(check_c):
    check_c(EVIDENCE)
