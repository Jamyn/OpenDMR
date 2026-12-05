"""The APRS Send via and the recent callers apart: setting one changed the other, and an upgrade keeps both (#261).
The C test is tests/settings/aprs_via_test.c"""
from testlib.cc import CProgram

APRS_VIA = CProgram('aprs_via', sources=('tests/settings/aprs_via_test.c', 'tests/lib/c/flash_window.c',
                                         'src/services/extra_options.c'),
                    includes=('tests/lib/c', 'src/services', 'src/drivers'))


def test_aprs_via(check_c):
    check_c(APRS_VIA)
