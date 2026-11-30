"""Where the radio tunes and may transmit: 108 - 137 MHz receive only, never transmit (#36). The C test is
tests/codeplug/bands_test.c"""


def test_bands(check_codeplug):
    check_codeplug('bands')
