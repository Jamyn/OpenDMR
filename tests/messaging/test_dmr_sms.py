"""src/services/dmr_data.c, dmr_sms.c and dmr_l2.c against messages captured from radios: the C test is
tests/messaging/dmr_sms_test.c"""
from testlib.cc import CProgram

DMR_SMS = CProgram('dmr_sms', sources=('tests/messaging/dmr_sms_test.c', 'src/services/dmr_data.c',
                                       'src/services/dmr_sms.c', 'src/services/dmr_l2.c', 'src/services/crc.c'),
                   includes=('src/services',))


def test_dmr_sms(check_c):
    check_c(DMR_SMS)
