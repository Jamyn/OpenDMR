"""The DMR ID a channel transmits: its own when it has one, else the radio's (#194).
The C test is tests/dmr/channel_id_test.c; tests/dmr/hal.h stands in for src/hal/hal.h (so tests/dmr comes first)."""
from testlib.cc import CProgram

CHANNEL_ID = CProgram('channel_id', sources=('tests/dmr/channel_id_test.c',),
                      includes=('tests/dmr', 'src/dmr', 'src/hal', 'src/config', 'src/services', 'src/drivers',
                                'src/freertos/include', 'src/freertos/portable/CK803'))


def test_channel_id(check_c):
    check_c(CHANNEL_ID)
