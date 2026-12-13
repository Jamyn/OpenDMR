"""The radio task's receive side and API (src/services/radio_rx.c, radio.c) with the real state machine and transmit
check: the squelch, tones, channel set up per mode, the digital signal, beeps, the audio path, scanning, the PTT, the
beacon and data burst. The chips and the other radio parts are fakes in tests/radio_rx/radio_rx_test.c."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, fixed, plain, run

RADIO_RX = CProgram(
    'radio_rx',
    sources=('tests/radio_rx/radio_rx_test.c', 'src/services/radio_rx.c', 'src/services/radio.c',
             'src/services/radio_fsm.c', 'src/services/radio_tx_check.c', 'src/services/codeplug.c',
             'tests/lib/c/flash_window.c', 'tests/lib/c/critical_none.c'),
    # tests/dmr/hal.h: hal.h without the C-SKY interrupt instructions, before src/hal
    includes=('tests/dmr', 'tests/lib/c', 'src/services', 'src/drivers', 'src/dmr', 'src/hal', 'src/config',
              'src/ui', 'src/graphics', 'src/ui/text', 'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),  # clang: the CK803 port's inline asm, never run here
)

SCENARIOS = ('init', 'squelch_fm', 'tones', 'squelch_am_ssb', 'monitor', 'tune_fm', 'tune_digital', 'retune',
             'p25_follow', 'digital_signal', 'beeps', 'quiet', 'audio_path', 'scan', 'read_skips', 'ptt', 'beacon', 'data',
             # digital_retune: the last channel's signal read busy after a change (fixed by #404's floor settle)
             'digital_retune', 'noise_floor',
             # #480 the FM squelch's levels; #475 the APRS receiver's carrier gate; #481 USB / LSB through the CPU
             'squelch_curve', 'aprs_gate_packet', 'aprs_gate_voice', 'aprs_gate_quiet', 'aprs_gate_amp',
             'aprs_gate_broadcast', 'ssb_rx',
             # #507: a signal for the APRS gate from two readings in a row
             'aprs_gate_dip', 'aprs_gate_dip_open',
             # #517: one reading opens the squelch while scanning; #510 NXDN96's receiver and IF bandwidth
             'squelch_scan_one_read', 'nxdn96_rx',
             # #394: the APRS gate's signal under the channel's quiet noise
             'aprs_gate_quiet_noise',
             # radio_retune(): the frequency correction in use at once (freq_cal.h)
             'radio_retune')
FAULTS = (
    fixed('digital_retune_s_meter'),  # #447
    fault('digital_tuned_on_call', "radio_rx.c noise_floor(): on another frequency the first reading after the 500 ms "
                                   "settle is taken as the floor, and the floor never rises under a signal: a channel "
                                   "tuned to with a DMR call already on it reads free (radio_channel_busy()) for the "
                                   "whole call, so the FM broadcast radio does not make way for it",
          'a call on the channel tuned to: busy after the settle', 'a call on the channel tuned to: busy 30 s on'),
    fault('squelch_uptime', "radio_rx.c squelch_check(): settled_at, set only at the tune and by the power saving, is "
                            "compared signed: 2^31 ticks (24.86 days) after it the squelch reads as not settled and "
                            "cannot open (audit C-08)",
          'a carrier after 25 days on the channel'),
    fault('beacon_eco', "radio.c fsm_channel_busy(): in the pass the power saving turns the receiver back on for the "
                        "beacon (eco_tick(), after read_signal() skipped the squelch), the squelch's has_carrier is "
                        "still false: the on-channel beacon keys without listening (audit C-20, U4-4)",
          "keyed in the pass the receiver came back on", "keyed over the carrier the squelch then read"),
    fault('squelch_settle_reads', "radio_rx.c squelch_check(): open_reads counts the reading taken in the "
                                  "TUNE_SETTLE_MS window after a channel change (the FD6818's noise low a moment), "
                                  "and nothing resets it at a tune: the first settled reading under the level opens "
                                  "the squelch, one dip of the noise on each new channel or scan step (#480)",
          'one settled reading under the level after a change'),
    fault('aprs_gate_amp_wake', "radio_rx.c aprs_gate(): GATE_UP and GATE_LEAVE move the switch once audio_needs_amp "
                                "is false, and squelch_check() turns the amplifier off in the same pass: woken "
                                "sooner than its 25 ms pass, the task moves the switch under an amplifier still "
                                "stopping, not APRS_GATE_AMP_STOP_MS after it (#475)",
          'a wake 1 ms after the amplifier went off', 'the amplifier off 19 ms',
          'the amplifier off 20 ms: the switch high'),
    fault('queued_channel', "radio_fsm.c drain(): a request queued while another listened runs after a channel "
                            "change, on the new channel (audit C-20, U4-12)",
          "a report asked on the last channel sent on the new one"),
)


@pytest.mark.parametrize('scenario, checks', plain(SCENARIOS) + list(FAULTS))
def test_radio_rx(check_c, scenario, checks):
    run(check_c, RADIO_RX, scenario, checks)
