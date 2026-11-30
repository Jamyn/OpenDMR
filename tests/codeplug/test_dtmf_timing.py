"""The DTMF timing from the codeplug (src/services/codeplug.c codeplug_get_dtmf_durations()): an erased or foreign
codeplug must not make the radio wait 25 s before the first tone (#177). The C test is tests/codeplug/dtmf_timing_test.c"""


def test_dtmf_timing(check_codeplug):
    check_codeplug('dtmf_timing')
