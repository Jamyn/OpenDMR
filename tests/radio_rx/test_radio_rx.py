"""The radio task's receive side and API (src/services/radio_rx.c, radio.c) with the real state machine and transmit
check: the squelch, tones, channel set up per mode, the digital signal, beeps, the audio path, scanning, the PTT, the
beacon and data burst. The chips and the other radio parts are fakes in tests/radio_rx/radio_rx_test.c."""
import pytest

from testlib.cc import CProgram

RADIO_RX = CProgram(
    'radio_rx',
    sources=('tests/radio_rx/radio_rx_test.c', 'src/services/radio_rx.c', 'src/services/radio.c',
             'src/services/radio_fsm.c', 'src/services/radio_tx_check.c', 'src/services/codeplug.c',
             'tests/codeplug/flash_stub.c'),
    # tests/dmr/hal.h: hal.h without the C-SKY interrupt instructions, before src/hal
    includes=('tests/dmr', 'tests/codeplug', 'src/services', 'src/drivers', 'src/dmr', 'src/hal', 'src/config',
              'src/ui', 'src/graphics', 'src/ui/text', 'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),  # clang: the CK803 port's inline asm, never run here
)

SCENARIOS = ('init', 'squelch_fm', 'tones', 'squelch_am_ssb', 'monitor', 'tune_fm', 'tune_digital', 'retune',
             'p25_follow', 'digital_signal',
             pytest.param('digital_retune', marks=pytest.mark.xfail(
                 strict=True, reason="radio_rx.c dmr_signal(): its peak window recent[] and digital_carrier are not "
                 "cleared by tune_channel(), so the last channel's signal reads busy and on the S meter for 3 passes")),
             'beeps', 'quiet', 'audio_path', 'scan', 'read_skips', 'ptt', 'beacon', 'data')


@pytest.mark.parametrize('scenario', SCENARIOS)
def test_radio_rx(check_c, scenario):
    check_c(RADIO_RX, args=(scenario,))
