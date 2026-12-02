"""The YSF room command: the V/D mode 2 frames the firmware builds (src/services/ysf_core.c ysf_tx_vd2_dtmf(), through
tests/ysf/dtmf_test.c), in the order and number ysf_radio.c dtmf_data() sends them, must be read as the command by
YSFGateway's CDTMF::decodeVDMode2Slice() (g4klx/YSFClients YSFGateway/DTMF.cpp), which Pi-Star and WPSD run.

The gateway's side is ported here with its own tables; the firmware's side is the firmware's code. The order of the
frames (lead, frames a digit, gap, end of transmission) follows dtmf_data() with its own #define values."""
import subprocess

import pytest

from testlib import ROOT, defines, need_path
from testlib.cc import CProgram, build_c

FRAMES = CProgram(
    'ysf_dtmf',
    sources=('tests/ysf/dtmf_test.c', 'src/services/ysf_core.c', 'src/services/crc.c',
             'vocoder/c/ambe/ambe_frame.c', 'vocoder/c/ambe/ambe_tables.c',
             'p25/c/p25/p25_fec.c', 'p25/c/imbe/imbe_frame.c'),
    includes=('src/services', 'vocoder/c/ambe', 'p25/c/p25', 'p25/c/imbe'),
)
CODES = '0123456789ABCD*#'  # the codeplug's DTMF digits, as ysf_radio_send_dtmf() keeps them (code & 0x0F)

# YSFGateway/DTMF.cpp: the signature and its mask, the symbol bits' mask, and the symbols the gateway knows
SIG = [0x08, 0x80, 0xC9, 0x10, 0x26, 0xA0, 0xE3, 0x31, 0xE2, 0xE6, 0xD5, 0x08, 0x88]
MASK = [0xCC, 0xCC, 0xDD, 0xDD, 0xEE, 0xEE, 0xFF, 0xFF, 0xEE, 0xEE, 0xDD, 0x99, 0x98]
SYM_MASK = [0x33, 0x33, 0x22, 0x22, 0x11, 0x11, 0x11, 0x11, 0x22, 0x66, 0x66]
SYM = {
    '0': [0x33, 0x11, 0x22, 0x02, 0x00, 0x00, 0x01, 0x11, 0x00, 0x04, 0x62],
    '1': [0x33, 0x10, 0x20, 0x20, 0x00, 0x01, 0x01, 0x10, 0x00, 0x04, 0x62],
    '2': [0x22, 0x23, 0x02, 0x02, 0x00, 0x10, 0x01, 0x01, 0x00, 0x04, 0x62],
    '3': [0x22, 0x22, 0x00, 0x20, 0x00, 0x11, 0x01, 0x00, 0x00, 0x04, 0x62],
    '4': [0x11, 0x11, 0x22, 0x02, 0x01, 0x00, 0x00, 0x11, 0x00, 0x06, 0x44],
    '5': [0x11, 0x10, 0x20, 0x20, 0x01, 0x01, 0x00, 0x10, 0x00, 0x06, 0x44],
    '6': [0x00, 0x23, 0x02, 0x02, 0x01, 0x10, 0x00, 0x01, 0x00, 0x06, 0x44],
    '7': [0x00, 0x22, 0x00, 0x20, 0x01, 0x11, 0x00, 0x00, 0x00, 0x06, 0x44],
    '8': [0x33, 0x11, 0x22, 0x02, 0x10, 0x00, 0x11, 0x11, 0x22, 0x60, 0x22],
    '9': [0x33, 0x10, 0x20, 0x20, 0x10, 0x01, 0x11, 0x10, 0x22, 0x60, 0x22],
    '#': [0x00, 0x22, 0x00, 0x20, 0x11, 0x11, 0x10, 0x00, 0x22, 0x62, 0x04],
}


@pytest.fixture(scope='module')
def frames(compiler, tmp_path_factory):
    """{'code0' .. 'code15', 'silence': the five voice channels a frame carries, 13 octets each, as the gateway reads
    them}"""
    need_path(ROOT / 'p25/c/p25/p25_fec.c', 'p25', 'the p25 submodule is not checked out')
    need_path(ROOT / 'vocoder/c/ambe/ambe_frame.c', 'vocoder', 'the vocoder submodule is not checked out')
    exe = build_c(compiler, FRAMES, tmp_path_factory.mktemp('ysf_dtmf'))
    out = subprocess.run([str(exe)], env=compiler.env, capture_output=True, text=True, timeout=60, check=True).stdout
    lines = (line.split() for line in out.splitlines())
    return {what: voice_channels([int(d) for d in dibits]) for what, dibits in lines}


def voice_channels(dibits):
    """the raw bits of a V/D mode 2 frame's voice channel j, octet k: frame bits 240 + 40 + 144 j + 8 k, two to a
    dibit, the first in its high bit (no deinterleave, no whitening, as the gateway reads them)"""
    def bit(pos):
        return (dibits[pos >> 1] >> (1 - (pos & 1))) & 1
    return [bytes(sum(bit(240 + 40 + (144 * j) + (8 * k) + b) << (7 - b) for b in range(8)) for k in range(13))
            for j in range(5)]


def decode_symbol(ambe):
    if any((ambe[k] & MASK[k]) != SIG[k] for k in range(13)):
        return ' '
    got = [ambe[k] & SYM_MASK[i] for i, k in enumerate((0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12))]
    for char, value in SYM.items():
        if got == value:
            return char
    return '?'


def command_status(command):
    if command == '#':
        return 'DISCONNECT'
    if len(command) == 6 and command[0] == '#' and command[1:].isdigit():
        return 'CONNECT_YSF' if command != '#99999' else 'DISCONNECT'
    return 'NONE'


class GatewayDTMF:
    """CDTMF::decodeVDMode2Slice()'s state machine"""

    def __init__(self):
        self.data, self.command, self.pressed = '', '', False
        self.release_count, self.press_count, self.last_char = 0, 0, ' '

    def frame(self, slices, end=False):
        for ambe in slices:
            char = decode_symbol(ambe)
            if char != ' ' and not end:
                if char == self.last_char:
                    self.press_count += 1
                else:
                    self.last_char, self.press_count = char, 0
                if not self.pressed and self.press_count >= 3:
                    self.data += char
                    self.release_count, self.pressed = 0, True
            else:
                if (end or self.release_count >= 100) and self.data:
                    self.command, self.data, self.release_count = self.data, '', 0
                self.pressed = False
                self.release_count += 1
                self.press_count, self.last_char = 0, ' '
            status = command_status(self.command)
            if status != 'NONE':
                return status
        return 'NONE'


def sent(frames, command):
    """the frames dtmf_data() sends after the header: the lead, each digit's frames with a gap between digits, then
    the terminator (read as the end of transmission)"""
    timing = defines('src/services/ysf_radio.c')
    lead, per_digit, gap = timing['DTMF_LEAD_FRAMES'], timing['DTMF_FRAMES_PER_DIGIT'], timing['DTMF_GAP_FRAMES']
    out = [frames['silence']] * lead
    for i, char in enumerate(command):
        out += [frames['code%d' % CODES.index(char)]] * per_digit
        if i + 1 < len(command):
            out += [frames['silence']] * gap
    return out


def test_every_digit_the_gateway_knows_is_read_from_the_firmwares_frame(frames):
    for char in SYM:
        assert {decode_symbol(ambe) for ambe in frames['code%d' % CODES.index(char)]} == {char}, char


def test_the_frames_between_digits_carry_no_digit(frames):
    assert {decode_symbol(ambe) for ambe in frames['silence']} == {' '}


@pytest.mark.parametrize('command, status', [('#12345', 'CONNECT_YSF'), ('#99999', 'DISCONNECT'), ('#', 'DISCONNECT'),
                                             ('#10101', 'CONNECT_YSF')])
def test_the_gateway_reads_the_command(frames, command, status):
    gateway = GatewayDTMF()
    for frame in sent(frames, command):
        assert gateway.frame(frame) == 'NONE', 'acted before the end of transmission'
    assert gateway.frame(frames['silence'], end=True) == status
    assert gateway.command == command
