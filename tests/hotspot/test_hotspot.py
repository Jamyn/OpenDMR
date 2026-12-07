"""The DMR hotspot (src/services/hotspot.c): the radio as the MMDVM modem of MMDVMHost / Pi-Star / BlueDV on the
programming cable. Host frames in, replies checked against the MMDVM serial protocol (MMDVMHost Modem.cpp and
DMRSlot.cpp, MMDVM_HS SerialPort.cpp and DMRDMOTX.cpp): version, status, config, mode, frequency and band checks,
CW ID keying, the network's calls to the transmit buffer, the radio's received calls to the host as DMR bursts
(checked with src/services/dmr_l2.c, written from ETSI TS 102 361), DMR_LOST, NAKs, garbage, the 20 s timeout.
The C test is tests/hotspot/hotspot_test.c; tests/hotspot/hal.h stands in for src/hal/hal.h."""
import pytest

from testlib import need
from testlib.cc import CProgram
from testlib.known_fault import KnownFault, fault, plain, run, sanitized

SOURCES = ('tests/hotspot/hotspot_test.c', 'tests/hotspot/hotspot_unit.c', 'src/services/dmr_l2.c',
           'src/services/crc.c')
INCLUDES = ('tests/hotspot', 'src/dmr', 'src/hal', 'src/config', 'src/services', 'src/drivers', 'src/ui',
            'src/ui/text', 'src/freertos/include', 'src/freertos/portable/CK803')
# clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC;
# hotspot.c (kept as the main firmware's): an unused parameter of voiceLCHeaderDecode(), int / uint32_t compares in
# its BPTC loops; -fno-inline: one-line helpers keep their own lines under --coverage
FLAGS = ('-Wno-asm-operand-widths', '-Wno-unused-parameter', '-Wno-sign-compare', '-fno-inline')
# HOTSPOT_BPTC_EXEMPT: byteToBooleanBitsArray() without ASan, so the network's frames get past the BPTC overrun
# (hotspot.c:751) that test_hotspot_bptc_bounds shows; drop it with that xfail once fixed
HOTSPOT = CProgram('hotspot', sources=SOURCES, includes=INCLUDES, flags=FLAGS + ('-DHOTSPOT_BPTC_EXEMPT',))
HOTSPOT_BPTC = CProgram('hotspot_bptc', sources=SOURCES, includes=INCLUDES, flags=FLAGS)

SCENARIOS = ('framing', 'version', 'status', 'config', 'mode', 'freq', 'cwid', 'net_call', 'net_no_audio', 'qso_ta',
             'qso_info', 'rf_call', 'rf_late_lost', 'commands', 'garbage', 'timeout')
FAULTS = (
    fault('rx_overflow', 'hotspot.c hasRXOverflow(): compares with HOTSPOT_BUFFER_SIZE (50, bytes a frame) as unsigned, '
                         'not the 48 frames; hotspotRxFrameHandler() overwrites unread frames unreported',
          '49 bursts into 48 places'),
    fault('net_short', 'hotspot.c MMDVM_DMR_DATA2: no length check (MMDVM NAKs 4 unless control + 33 bytes); a short '
                       'frame is ACKed and decoded with the stale tail of an older frame',
          'NAK of 0x1A err 4 expected, got 4 bytes 0x70 0x1A 0', 'a 14 byte DMR frame taken as a call from 2345678'),
    fault('qso_ta_mmdvmhost', 'hotspot.c setQSOInfo(): MMDVMHost right-justifies the source (%20.20s); only trailing '
                              'spaces are trimmed, the cut at the first space leaves nothing: no callsign talker alias',
          'callsign talker alias "N0CALL" not sent'),
    fault('rf_private', "hotspot.c sendTerminator_LC_Frame(): the terminator LC is built with FLCO 0 (group) for a "
                        "private call (ETSI: the header's LC)",
          "terminator LC FLCO 0, the call's is 3"),
)


@pytest.mark.parametrize('scenario, checks', plain(SCENARIOS) + list(FAULTS))
def test_hotspot(check_c, scenario, checks):
    run(check_c, HOTSPOT, scenario, checks)


def test_hotspot_bptc_bounds(check_c, compiler, request):
    """A network DMR frame through hotspot.c's BPTC decoding with ASan watching its buffers (no output shows it)"""
    if not compiler.sanitize:
        need('sanitizers', 'the overrun shows only with AddressSanitizer')
    request.node.add_marker(pytest.mark.xfail(
        strict=True, raises=KnownFault,
        reason='hotspot.c:751 BPTCdecode(): 13 bytes from inputData[21] (12 in the burst) write 8 bools past '
               'BPTCRaw[196] and read a byte past the 33-byte burst, each network frame'))
    sanitized(check_c, HOTSPOT_BPTC, ('bptc_bounds',), r"AddressSanitizer: global-buffer-overflow(?s:.*)WRITE of size(?s:.*)is located 0 bytes after global variable 'BPTCRaw'")


def test_hotspot_emb_bounds(check_c, compiler, request):
    """A network voice burst's embedded signalling through hotspot.c with ASan watching its stack array"""
    if not compiler.sanitize:
        need('sanitizers', 'the overrun shows only with AddressSanitizer')
    request.node.add_marker(pytest.mark.xfail(
        strict=True, raises=KnownFault,
        reason='hotspot.c:509 embeddedDataAddData(): 5 octets (40 bools) into bool rawData[36], each network voice '
               'burst B - E (audit C-07)'))
    sanitized(check_c, HOTSPOT_BPTC, ('emb_bounds',), r"AddressSanitizer: stack-buffer-overflow(?s:.*)WRITE of size(?s:.*)'rawData'")
