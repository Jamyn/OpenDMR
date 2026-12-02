"""src/services/radio_fsm.c, every state against every event: the C test is tests/radio/fsm_test.c"""
from testlib.cc import CProgram

RADIO_FSM = CProgram('radio_fsm', sources=('tests/radio/fsm_test.c', 'src/services/radio_fsm.c'),
                     includes=('src/services',),
                     flags=('-Wno-missing-field-initializers',  # clang: the tables at tests/radio/fsm_test.c:108
                            '-Wno-deprecated-declarations'))  # macOS's headers mark the sprintf in fsm_test.c:42


def test_radio_fsm(check_c):
    check_c(RADIO_FSM)
