"""DMR received and sent in software: src/services/dmr_demod.c (4FSK from the discriminator: the time line, the
bursts' bits) and src/services/dmr_soft.c (the calls, the data, the transmitter), against a DMR signal made here from
ETSI TS 102 361-1 (tests/dmrsoft/dmr_signal.c). The C tests are tests/dmrsoft/dmr_demod_test.c and dmr_soft_test.c"""
import pytest

from testlib import ROOT, need, need_path
from testlib.cc import CProgram
from testlib.known_fault import KnownFault, fault, plain, run, sanitized

# src/services/dmr_demod.c:338 and fsk4.c:106 shift negative values left: undefined in ISO C, defined by GCC (manual,
# "Integers implementation"), which builds the firmware: not a bug (tests/nxdn/test_loopback.py has it too)
NO_SHIFT_BASE = ('-fno-sanitize=shift-base',)

DEMOD = CProgram('dmr_demod', sources=('tests/dmrsoft/dmr_demod_test.c', 'tests/dmrsoft/dmr_signal.c',
                                       'src/services/dmr_demod.c', 'src/services/fsk4.c', 'src/services/dmr_l2.c',
                                       'src/services/crc.c'),
                 includes=('tests/dmrsoft', 'src/services'),
                 flags=NO_SHIFT_BASE)


@pytest.mark.parametrize('scenario', ('clean', 'offset', 'level', 'kinds', 'noise', 'lost', 'relock', 'late',
                                      'rebase'))
def test_dmr_demod(check_c, scenario):
    check_c(DEMOD, args=(scenario,))


SOFT = CProgram('dmr_soft', sources=('tests/dmrsoft/dmr_soft_test.c', 'tests/dmrsoft/dmr_signal.c',
                                     'src/services/dmr_soft.c', 'src/services/dmr_demod.c', 'src/services/fsk4.c',
                                     'src/services/dmr_l2.c', 'src/services/crc.c', 'src/services/dmr_data.c',
                                     'src/services/lrrp.c',
                                     'vocoder/c/ambe/ambe_frame.c', 'vocoder/c/ambe/ambe_tables.c'),
                # tests/dmr/hal.h stands in for src/hal/hal.h (the C-SKY's interrupt masking), so it comes first
                includes=('tests/dmrsoft', 'tests/dmr', 'src/dmr', 'src/hal', 'src/config', 'src/services',
                          'src/drivers', 'src/freertos/include', 'src/freertos/portable/CK803', 'vocoder/c/ambe'),
                # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h:73, never called
                flags=NO_SHIFT_BASE + ('-Wno-asm-operand-widths',))

RX = ('rx_repeater_call', 'rx_direct_ms', 'rx_tdma_direct', 'rx_late_entry', 'rx_missed_sync', 'rx_colour_code',
      'rx_timeslot_filter', 'rx_bad_crc', 'rx_filtered', 'rx_talker_alias', 'rx_two_calls', 'rx_timeout',
      'rx_counters', 'rx_data', 'rx_lrrp', 'rx_data_refused')
TX = ('tx_direct', 'tx_private_gps', 'tx_key_fails', 'tx_engine', 'tx_repeater', 'tx_wake', 'tx_data', 'tx_data_fails',
      'tx_data_repeater', 'tx_data_engine', 'api')


@pytest.fixture
def vocoder_checked_out():
    """the soft DMR test links the vocoder submodule's AMBE frame code (the demodulator test does not)"""
    need_path(ROOT / 'vocoder/c/ambe/ambe_frame.c', 'vocoder', 'the vocoder submodule is not checked out')


FAULTS = (
    fault('rx_privacy', 'dmr_soft.c:493 reads the EMB PI bit and ignores it: encrypted voice is played (the HR_C7000 '
                        'engine drops PI bursts, hr_c7000.c:509-514, 843-845) (audit C-09)',
          'privacy: 42 encrypted voice frames played, expected none'),
    fault('rx_privacy_header', 'dmr_soft.c: an encrypted call after its voice LC header (privacy in its service '
                               'options, PI in its EMBs) is played; burst A has no EMB (audit C-09)',
          'privacy, header'),
    fault('rx_slot_takeover', 'dmr_soft.c call_lc() takes the timeslot played only when a call begins and call_end() '
                              'hands it to no other: with the TS filter off, a call on the other timeslot that goes on '
                              'is never played or shown (the engine moves to it, hr_c7000.c) (audit C-22)',
          "takeover: the second call's voice played once the first is over",
          "takeover: the second call's caller shown",
          "takeover: each call's playback and beeps begun and ended"),
    fault('tx_encoder_priority', 'dmr_soft.c soft_transmit() encodes at its task\'s priority (3), above the UI\'s (2): '
                                 'with the CPU full the PTT\'s release waits for seconds, still transmitting (#575)',
          "encoder priority: encoded at 3, above the UI's 2"),
)


@pytest.mark.parametrize('scenario, checks', plain(RX + TX) + list(FAULTS))
def test_dmr_soft(check_c, vocoder_checked_out, scenario, checks):
    run(check_c, SOFT, scenario, checks)


@pytest.mark.xfail(strict=True, raises=KnownFault,
                   reason='dmr_soft.c:983-988 copies data_req.count (up to 34) bursts into arrays of '
                          'DMR_DATA_BURSTS_MAX (12) before checking the count: a stack overflow')
def test_dmr_soft_engine_data_limit(check_c, compiler, vocoder_checked_out):
    if not compiler.sanitize:
        need('sanitizers', 'the write past the arrays is seen only with the sanitizers')
    sanitized(check_c, SOFT, ('tx_data_engine_long',), r"dmr_soft\.c:\d+:\d+: runtime error: index \d+ out of bounds for type 'uint8_t ?\[12\]'")  # gcc spaces it, clang not
