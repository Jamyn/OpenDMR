"""The radio task's transmit side (src/services/radio_tx.c) and VOX (src/services/radio_vox.c, vox.c) through the real
task, state machine, transmit check and receive side: the power levels, FM key-up / key-down order, the FM tones,
MDC1200 and the tail, the DMR / P25 / NXDN / M17 / YSF backends, SSB transmit and the cable's SSB test (#481), the
DMR table after SSB (#484), YSF's GPS (#483), the refusals, the beacon and data burst, the VOX's keying, hang and holds. The chips and the other radio parts are fakes in tests/tx_core/radio_tx_test.c. The GPIO
writes that switch the PA (src/hal/gpio.c), interrupted."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, fixed, plain, run

RADIO_TX = CProgram(
    'radio_tx',
    sources=('tests/tx_core/radio_tx_test.c', 'src/services/radio_tx.c', 'src/services/radio_vox.c',
             'src/services/vox.c', 'src/services/radio_rx.c', 'src/services/radio.c', 'src/services/radio_fsm.c',
             'src/services/radio_tx_check.c', 'src/services/codeplug.c', 'tests/lib/c/flash_window.c',
             'tests/lib/c/critical_none.c'),
    # tests/dmr/hal.h: hal.h without the C-SKY interrupt instructions, before src/hal
    includes=('tests/dmr', 'tests/lib/c', 'src/services', 'src/drivers', 'src/dmr', 'src/hal', 'src/config',
              'src/ui', 'src/graphics', 'src/ui/text', 'src/freertos/include', 'src/freertos/portable/CK803'),
    # clang: the CK803 port's inline asm, never run here; -fno-inline: one-line backends keep their own lines;
    # radio_rx.c's idle hook reads flash by a 32-bit address (never called here)
    flags=('-Wno-asm-operand-widths', '-fno-inline', '-Wno-error=int-to-pointer-cast'),
)

SCENARIOS = ('power', 'fm_tx', 'fm_tones', 'mdc', 'signal', 'dmr_tx', 'digital_tx', 'refused', 'beacon', 'data',
             'vox_keying', 'vox_off', 'vox_holds', 'vox_release_ptt_held', 'ssb_tx', 'ssb_tx_cpu', 'ssb_test',
             'ssb_to_digital', 'ysf_gps',
             # #394: the speaker's amplifier off before the APRS receiver stops at the PTT
             'fm_tx_aprs_amp')
BUGS = (
    fixed('vox_release_refused'),
    fault('vox_late_start', "radio_vox.c vox_setup(): vox_next_ms (0 at start) is not set when the VOX goes on, so "
          "after 24.86 days of uptime (now - vox_next_ms >= 2^31) no sample is ever taken (audit C-08)",
          'not keyed when first on after 24.86 days of uptime'),
    fault('vox_ssb_off', "Parked (va3bpf #512/#513 closed: by design while SSB TX is experimental). codeplug.h:81-86 codeplug_mode_can_transmit() (#481): USB / LSB can transmit whatever the "
          "menu's SSB TX, so with it off (every start) the VOX goes on and keys on a USB / LSB channel; radio_tx.c "
          "then sends nothing; fix on the fork's fix/ssb-tx-off branch", 'USB, SSB TX off: the VOX off, not keyed',
          'LSB, SSB TX off: the VOX off, not keyed'),
    fault('ssb_test_dmr', "radio_tx.c radio_ssb_test() (#481): only rs.is_transmitting is checked, so the cable's SSB "
          "test (ssb tone / env / wave / fm, docs/cli.md: while transmitting FM) starts during a DMR transmission: the "
          "FD6818's baseband, the FM TX RAM and the SSB interrupt on the PA while the DMR engine sends; ssb off then "
          "puts the mic on the FD6818 for the rest of the DMR transmission",
          'a DMR transmission: the SSB test not refused', 'a DMR transmission: the FD6818 set up for SSB',
          'a DMR transmission, the SSB test off: the mic left to the modem'),
)


@pytest.mark.parametrize('scenario,checks', plain(SCENARIOS) + list(BUGS))
def test_radio_tx(check_c, scenario, checks):
    run(check_c, RADIO_TX, scenario, checks)

# The GPIO writes (src/hal/gpio.c) over a model of the ports' registers, an interrupt taken between a write's load and
# its store. The C test is tests/tx_core/gpio_test.c
GPIO = CProgram(
    'gpio',
    sources=('tests/tx_core/gpio_test.c', 'tests/lib/c/scenario.c'),
    includes=('tests/lib/c', 'src/hal'),
)
GPIO_BUGS = (
    fixed('preempted'),
)


@pytest.mark.parametrize('scenario,checks', plain(('writes',)) + list(GPIO_BUGS))
def test_gpio(check_c, scenario, checks):
    run(check_c, GPIO, scenario, checks)
