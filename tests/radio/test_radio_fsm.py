"""src/services/radio_fsm.c, every state against every event: the C test is tests/radio/fsm_test.c"""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run

RADIO_FSM = CProgram('radio_fsm', sources=('tests/radio/fsm_test.c', 'src/services/radio_fsm.c'),
                     includes=('src/services',),
                     flags=('-Wno-missing-field-initializers',  # clang: the tables at tests/radio/fsm_test.c:108
                            '-Wno-deprecated-declarations'))  # macOS's headers mark the sprintf in fsm_test.c:42


def test_radio_fsm(check_c):
    check_c(RADIO_FSM)


# radio_data.c, a data burst of the radio task (an APRS-over-DMR report) against an engine busy with an SMS sent
# outside the radio task: the C test is tests/radio/radio_data_test.c
RADIO_DATA = CProgram('radio_data',
                      sources=('tests/radio/radio_data_test.c', 'tests/lib/c/scenario.c', 'src/services/radio_data.c',
                               'tests/lib/c/critical_none.c'),
                      includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/dmr', 'src/hal', 'src/config',
                                'src/freertos/include', 'src/freertos/portable/CK803'),
                      flags=('-Wno-asm-operand-widths',))

_SMS_CANCELLED = (
    "audit C-13: radio_data.c data_cancel() cancels the engine's data after the report's own start was refused, so a "
    "report that falls due during an SMS (or its acknowledgement) cancels the SMS")


@pytest.mark.parametrize('scenario, checks', plain(('report_times_out', 'report_gives_up', 'report_sent')) + [
    fault(s, _SMS_CANCELLED, 'the report refused by the engine: the SMS on air not cancelled')
    for s in ('sms_then_report', 'report_then_sms')])
def test_radio_data(check_c, scenario, checks):
    run(check_c, RADIO_DATA, scenario, checks)
