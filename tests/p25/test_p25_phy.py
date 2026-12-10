"""The HR_C7000 physical layer (src/services/p25_phy.c) against a model of the modem from docs/p25.md and
nxdn/README.md (tests/p25/p25_phy_test.c): the receive set up and its blocks, the transmit FIFO and the send RAM's
halves read on the modem's own timer, the test call decoded with the p25 submodule's receiver, the FM recording read
back sample for sample. Built twice: as released, and with DEBUG=modem (the capture, the transmit log, the NXDN AF
capture)."""
import pytest

from testlib import ROOT, need_path
from testlib.cc import CProgram
from testlib.known_fault import fault, fixed, plain, run as run_known

SOURCES = ('tests/p25/p25_phy_test.c', 'tests/p25/p25_phy_unit.c', 'tests/p25/modem_ram.c',
           # the call's frames, and the receiver that decodes the air
           'p25/c/p25/p25_frame.c', 'p25/c/p25/p25_fec.c', 'p25/c/p25/p25_tsbk.c', 'p25/c/imbe/imbe_frame.c')
INCLUDES = ('tests/p25', 'src/services', 'src/dmr', 'src/hal', 'src/config', 'src/drivers', 'src/ui', 'src/ui/text',
            'src/freertos/include', 'src/freertos/portable/CK803', 'p25/c/p25', 'p25/c/imbe')
# clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC
FLAGS = ('-Wno-asm-operand-widths',)

PHY = CProgram('p25_phy', sources=SOURCES, includes=INCLUDES, flags=FLAGS)
PHY_MODEM = CProgram('p25_phy_modem', sources=SOURCES, includes=INCLUDES, flags=FLAGS + ('-DOPENDMR_DEBUG_MODEM',))

SCENARIOS = ('rx_stream', 'rx_capture', 'tx_test_call', 'tx_loop', 'tx_stream', 'tx_underrun', 'tx_begin_at',
             'refused', 'afrec', 'afrec_late', 'afrec_late_early', 'nxdn_capture', 'tx_frames',
             'afrec_parts', 'afrec_parts_late')  # #485: the recording read in parts
CLAMP = (
    fault('tx_test_clamp', "p25_phy.c tx_task_main(): at the end of the 20 s test call the transmit FIFO holds 4608 "
          "of its 4096 dibits, and the call on the air has its LDUs out of turn and a TDU before its last LDUs",
          'over 20 s asked: the FIFO within its 4096 dibits', 'over 20 s asked: LDU1 and LDU2 in turn',
          'over 20 s asked: low speed data counts the LDUs',
          "over 20 s asked: every IMBE frame tools/debug/p25_phy.py's tx_frame(k * 9 + f), in order"),
)
FAR = (
    fixed('tx_begin_at_far'),
)
BUGS = CLAMP + FAR + (
    fault('tx_loop_pad', "p25_phy.c tx_loop(): with a loop of 100 dibits the FIFO is kept within 100 of full, and "
          "p25_phy_tx_pad() at the end puts its zeros beyond the room: the FIFO holds 4176 of its 4096 dibits, and "
          "zeros go on the air in the middle of the pattern",
          '100 dibits: the FIFO within its 4096 dibits', '100 dibits: the pattern of 100 again and again, then zeros'),
)
PARTS = (
    fault('afrec_parts_never_late', "p25_phy.c afrec_read(): in parts the half being written is given up LATE_US "
          "(30 ms) after its switch was seen, 2 ms before the modem's 32 ms half ends: a reader polled every 1 ms, "
          "never late, counts afrec_early_late (the reader came too late) at nearly every half (#485)",
          'in parts, never late: none given up'),
)
BUGS = BUGS + PARTS
MODEM = ('rx_capture_many', 'afrec_changed', 'rx_capture', 'tx_stream', 'afrec', 'nxdn_capture')
MODEM_BUGS = CLAMP  # the same call in both builds


@pytest.fixture(autouse=True)
def _p25():
    need_path(ROOT / 'p25' / 'c' / 'p25' / 'p25_frame.c', 'p25', 'the p25 submodule is not checked out')


@pytest.mark.parametrize('scenario,checks', plain(SCENARIOS) + list(BUGS))
def test_p25_phy(check_c, scenario, checks):
    run_known(check_c, PHY, scenario, checks)


@pytest.mark.parametrize('scenario,checks', plain(MODEM) + list(MODEM_BUGS))
def test_p25_phy_debug_modem(check_c, scenario, checks):
    run_known(check_c, PHY_MODEM, scenario, checks)
