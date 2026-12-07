"""src/services/datetime.c: the clock without a time source keeps counting through the 1 ms timer's 2^32 wrap (49.7
days). The C test is tools/datetime/test_uptime.c"""
from testlib.cc import CProgram

DATETIME_UPTIME = CProgram('datetime_uptime', sources=('tools/datetime/test_uptime.c',),
                           includes=('src/services', 'src/drivers', 'src/config', 'src/hal'))


def test_datetime_uptime(check_c):
    check_c(DATETIME_UPTIME)
