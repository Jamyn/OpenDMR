"""The S meter's scale: S1 at -121 dBm, 6 dB a unit, S9 at -73 dBm, its bar lit from S1 (#42).
The C test is tests/display/s_meter_test.c"""
from testlib.cc import CProgram

S_METER = CProgram('s_meter', sources=('tests/display/s_meter_test.c', 'src/ui/widgets/s_meter.c'),
                   includes=('src/ui/widgets', 'src/ui', 'src/ui/text', 'src/graphics', 'src/graphics/fonts',
                             'src/hal', 'src/services', 'src/drivers'))


def test_s_meter(check_c):
    check_c(S_METER)
