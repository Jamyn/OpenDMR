"""tools/debug/snapshot.py, the bench's before-and-after check of the radio's stored data: its addresses against the
firmware's own, and its reader and comparison against a fake cable that packs replies as src/services/debug.c says"""
import random
import re
import sys

import pytest

from testlib import ROOT
from testlib.cc import CProgram

DEBUG = str(ROOT / 'tools' / 'debug')
if DEBUG not in sys.path:
    sys.path.insert(0, DEBUG)
import snapshot  # noqa: E402

LAYOUT = CProgram('snapshot_layout', sources=('tests/tools/snapshot_layout_test.c',), includes=('src/services',),
                  flags=tuple('-D%s=%d' % (n, getattr(snapshot, n))
                              for n in ('SETTINGS_SIZE', 'BITFIELD_AT', 'CURRENT_ZONE_AT', 'DW_PATH_AT')))


def defines(path):
    """the #define NAME value lines of a firmware file whose value is a number or a sum of numbers"""
    found = {}
    for name, value in re.findall(r'^#define (\w+)[ \t]+([^/\n]*)', (ROOT / path).read_text(), re.M):
        value = value.strip()
        if re.fullmatch(r'[(\d][0-9A-Fa-fxUL +*()<]*', value):
            found[name] = eval(value.replace('UL', ''), {'__builtins__': {}})  # digits, x, + * << ( ) only
    return found


def test_settings_layout_matches_settings_t(check_c):
    check_c(LAYOUT)


def test_addresses_match_the_firmware():
    codeplug, settings = defines('src/services/codeplug.c'), defines('src/services/settings.c')
    dual_watch = defines('src/app/dual_watch.c')
    assert snapshot.SETTINGS_AT == settings['SETTINGS_ADDRESS']
    for tool, firmware in (('LAST_USED_AT', 'ADDR_LAST_USED'), ('ZONE_IN_USE_AT', 'ADDR_ZONE_IN_USE'),
                           ('CH_HEAD_EEPROM', 'ADDR_CHANNEL_HEADER_EEPROM'),
                           ('CH_HEAD_FLASH', 'ADDR_CHANNEL_HEADER_FLASH'),
                           ('FLASH_PART', 'FLASH_PART_OFFSET'), ('CHANNEL_SIZE', 'CHANNEL_SIZE'),
                           ('CHANNEL_BANKS', 'CHANNEL_BANKS'), ('CHANNELS_PER_BANK', 'CHANNELS_PER_BANK'),
                           ('BANK_HEADER_SIZE', 'BANK_HEADER_SIZE'), ('ZONES_MAX', 'ZONES_MAX')):
        assert getattr(snapshot, tool) == codeplug[firmware], tool
    assert 1 << snapshot.DUAL_WATCH_BIT == dual_watch['BIT_DUAL_WATCH']


def pack(data):
    """debug.c's format, written here from its comment: a run of 3 to 130 as 0x80 + n - 3 and the octet, else up to 128
    octets as they are after n - 1"""
    out, i = bytearray(), 0
    while i < len(data):
        run = 1
        while i + run < len(data) and data[i + run] == data[i] and run < 130:
            run += 1
        if run >= 3:
            out += bytes([0x80 + run - 3, data[i]])
            i += run
            continue
        j = i
        while j < len(data) and j - i < 128 and not (j + 2 < len(data) and data[j] == data[j + 1] == data[j + 2]):
            j += 1
        out += bytes([j - i - 1]) + data[i:j]
        i = j
    return bytes(out)


class FakeCable:
    """answers 'D' 'Z' from an image, a few octets a read; a packed reply longer than room does not fit (ok 0)"""

    def __init__(self, image, room=400):
        self.image, self.room, self.pending, self.asked = image, room, b'', []

    @property
    def in_waiting(self):
        return len(self.pending)

    def reset_input_buffer(self):
        self.pending = b''

    def write(self, data):
        assert data[:2] == b'DZ'
        address, length = int.from_bytes(data[2:6], 'big'), int.from_bytes(data[6:8], 'big')
        self.asked.append(length)
        packed = pack(self.image[address:address + length])
        fits = len(packed) <= self.room
        self.pending = b'xx' + b'DZ' + bytes([fits]) + (len(packed) if fits else 0).to_bytes(2, 'big') + \
            (packed if fits else b'')

    def read(self, n):
        n = min(n, 7)
        got, self.pending = self.pending[:n], self.pending[n:]
        return got


def image():
    rnd = random.Random(7)
    data = bytearray(b'\xff' * snapshot.STORED[1])
    data[0x50000:0x52000] = bytes(rnd.randrange(256) for _ in range(0x2000))  # a dense run, as the DMR IDs
    data[0x6000:0x6004] = b'LUCZ'
    return data


def test_packing_round_trips():
    data = bytes(image()[0x4FF00:0x50300]) + b'\x00\x00\x00\x07' * 50
    assert snapshot.unpack(pack(data)) == data


def test_read_gives_the_window_whatever_the_reply_holds():
    data = image()
    cable = FakeCable(data)
    assert snapshot.read(cable, 0x4FF00, 0x2300) == bytes(data[0x4FF00:0x52200])
    assert 128 in cable.asked  # dense data did not fit packed in 512: asked for less


def test_a_change_shows_in_the_decoded_state_and_its_sector():
    data = image()
    before, _ = snapshot.snapshot(FakeCable(data), span=(0, 0x10000))
    assert snapshot.diff(before, snapshot.snapshot(FakeCable(data), span=(0, 0x10000))[0]) == []
    options = snapshot.SETTINGS_AT + snapshot.BITFIELD_AT
    data[options + 1] ^= 0x04  # bit 10: dual watch
    after, _ = snapshot.snapshot(FakeCable(data), span=(0, 0x10000))
    changed = snapshot.diff(before, after)
    assert 'dual_watch_on: True -> False' in changed
    assert 'sector 0x006000 changed' in changed and len([c for c in changed if c.startswith('sector')]) == 1


def test_a_dropped_reply_is_asked_again():
    class Drops(FakeCable):
        dropped = False

        def write(self, data):
            super().write(data)
            if not Drops.dropped:
                Drops.dropped, self.pending = True, b''
    data = image()
    assert snapshot.read(Drops(data), 0x6000, 0x100) == bytes(data[0x6000:0x6100])


def test_no_reply_is_an_error_not_a_hang():
    class Silent(FakeCable):
        def write(self, data):
            self.pending = b''
    with pytest.raises(RuntimeError, match='no reply to D Z'):
        snapshot.read(Silent(b''), 0, 16, retries=1)
