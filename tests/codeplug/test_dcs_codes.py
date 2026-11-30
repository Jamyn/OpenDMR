"""The DCS codes offered and read from the codeplug: D346, not D345, which is not a DCS code (#206). The C test is
tests/codeplug/dcs_codes_test.c"""


def test_dcs_codes(check_codeplug):
    check_codeplug('dcs_codes', sources=('src/services/tones.c',))
