"""src/services/m17_core.c's packet mode through its own receiver: the C test is tests/m17/sms_test.c"""
from testlib.cc import CProgram

M17_SMS = CProgram('m17_sms', sources=('tests/m17/sms_test.c', 'src/services/m17_core.c', 'src/services/crc.c'),
                   includes=('src/services', 'tests/lib/c'))


def test_m17_sms(check_c):
    check_c(M17_SMS)
