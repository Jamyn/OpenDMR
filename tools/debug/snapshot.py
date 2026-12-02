#!/usr/bin/env python3
"""The radio's stored data, read over the programming cable and compared: a snapshot before a bench test and a check
after it show whether the test left the radio as it found it. Read only: nothing is ever written to the radio.

  python3 tools/debug/snapshot.py PORT show            the settings, zones and channels in use, decoded
  python3 tools/debug/snapshot.py PORT save FILE       a snapshot: FILE (a hash a sector, the decoded state) and
                                                       FILE.bin (the bytes, for putting the radio back by hand)
  python3 tools/debug/snapshot.py PORT check FILE      read again and compare; exit 1 when anything changed

It reads the data flash window with the firmware's 'D' 'Z' command (src/services/debug.c), in any OpenDMR build,
release ones included, without the ELF. The snapshot covers the window up to 0xB0000: the codeplug (channels, zones,
contacts, RX group lists, VFOs), the settings, the PIN and extra options blocks, the factory calibration copy, the
custom data (key settings, lockouts, NXDN ID), the text messages and the DMR ID database. Language slots, the second
DMR ID area and the receive capture log lie beyond it. read() and snapshot() take an open port (pyserial's, or
tools/debug/radio.py's Radio().port), so a session that already holds the cable can use them.
"""
import hashlib
import json
import struct
import sys
import time

SECTOR = 4096
STORED = (0, 0xB0000)  # the end of the codeplug's RX group lists (tests/tx_core/codeplug_more_test.c FLASH_BYTES)

# src/services/settings.c SETTINGS_ADDRESS, settings.h settings_t (108 octets); codeplug.c ADDR_x
SETTINGS_AT = 0x6000 + 0x4B
SETTINGS_SIZE = 108
BITFIELD_AT = 36   # offsetof(settings_t, bitfield_options)
CURRENT_ZONE_AT = 54   # offsetof(settings_t, current_zone)
DW_PATH_AT = 60    # offsetof(settings_t, dual_watch_path), two int16
DUAL_WATCH_BIT = 10
LAST_USED_AT = 0x6000  # "LUCZ", a byte a zone, then "all channels" as 16 bits
ZONES_MAX = 68
ZONE_IN_USE_AT = 0x8010
ZONE_IN_USE_SIZE = 32
FLASH_PART = 0x20000
CH_HEAD_EEPROM = 0x3780
CH_HEAD_FLASH = 0x7B1B0  # from FLASH_PART
CHANNEL_SIZE = 56
CHANNELS_PER_BANK = 128
CHANNEL_BANKS = 8
BANK_HEADER_SIZE = 16


def _ask(port, address, length, timeout=2.0):
    """one 'D' 'Z' request -> its packed reply; None when it did not fit the reply"""
    port.reset_input_buffer()
    port.write(b'DZ' + struct.pack('>IH', address, length))
    got, want, end = b'', 5, time.time() + timeout
    while time.time() < end:
        got += port.read(max(1, port.in_waiting))
        i = got.find(b'DZ')
        if i < 0:
            continue
        body = got[i:]
        if len(body) >= 5:
            if body[2] != 1:
                return None
            want = 5 + ((body[3] << 8) | body[4])
            if len(body) >= want:
                return body[5:want]
    raise RuntimeError('no reply to D Z at 0x%06X (radio on? cable in? running OpenDMR?)' % address)


def unpack(packed):
    """debug.c pack(): c < 0x80, then c + 1 octets as they are; c >= 0x80, then one octet c - 0x80 + 3 times"""
    out, i = bytearray(), 0
    while i < len(packed):
        c = packed[i]
        if c < 0x80:
            out += packed[i + 1:i + 2 + c]
            i += c + 2
        else:
            out += packed[i + 1:i + 2] * (c - 0x80 + 3)
            i += 2
    return bytes(out)


def read(port, address, length, retries=3):
    """length octets of the data flash window from address"""
    out = bytearray()
    while len(out) < length:
        at, left = address + len(out), length - len(out)
        for _ in range(retries):
            try:
                for size in (min(left, 512), min(left, 128)):  # a dense run that does not fit packed: ask for less
                    packed = _ask(port, at, size)
                    if packed is not None:
                        break
            except RuntimeError:  # no reply: a dropped octet on the cable, asked again
                packed = None
            if packed is not None:
                got = unpack(packed)
                if len(got) == size:
                    out += got
                    break
            time.sleep(0.2)
        else:
            raise RuntimeError('no reply to D Z at 0x%06X in %d tries (radio on? cable in? running OpenDMR?)'
                               % (at, retries))
    return bytes(out)


def bank_header(bank):
    if bank == 0:
        return CH_HEAD_EEPROM
    return FLASH_PART + CH_HEAD_FLASH + (bank - 1) * (CHANNELS_PER_BANK * CHANNEL_SIZE + BANK_HEADER_SIZE)


def decode(image):
    """the state a person reads in a diff, from the window's first octets"""
    def at(address, length):
        return image[address:address + length]
    s = at(SETTINGS_AT, SETTINGS_SIZE)
    options = struct.unpack_from('<I', s, BITFIELD_AT)[0]
    last = at(LAST_USED_AT, 4 + ZONES_MAX + 2)
    in_use = b''.join(at(bank_header(b), 16) for b in range(CHANNEL_BANKS))
    return {
        'bitfield_options': '0x%08X' % options,
        'dual_watch_on': bool(options & (1 << DUAL_WATCH_BIT)),
        'current_zone': struct.unpack_from('<h', s, CURRENT_ZONE_AT)[0],
        'dual_watch_path': list(struct.unpack_from('<hh', s, DW_PATH_AT)),
        'last_used': list(last[4:4 + ZONES_MAX]),
        'all_channels_channel': (last[4 + ZONES_MAX] | (last[5 + ZONES_MAX] << 8)) + 1,  # stored as channel - 1
        'zones_in_use': at(ZONE_IN_USE_AT, ZONE_IN_USE_SIZE).hex(),
        'channels_in_use': in_use.hex(),
    }


def snapshot(port=None, image=None, span=STORED):
    """{'span', 'sectors': {address: sha256}, 'state'} of the radio on port (or of an image already read)"""
    if image is None:
        image = read(port, span[0], span[1] - span[0])
    sectors = {'0x%06X' % (span[0] + i): hashlib.sha256(image[i:i + SECTOR]).hexdigest()
               for i in range(0, len(image), SECTOR)}
    return {'span': ['0x%06X' % span[0], '0x%06X' % span[1]], 'sectors': sectors, 'state': decode(image)}, image


def diff(old, new):
    """what changed, a line each: decoded fields first, then the sectors; [] when nothing did"""
    lines = ['%s: %s -> %s' % (k, old['state'].get(k), v) for k, v in new['state'].items() if old['state'].get(k) != v]
    lines += ['sector %s changed' % a for a, h in new['sectors'].items() if old['sectors'].get(a) != h]
    if old['span'] != new['span']:
        lines.append('span %s -> %s' % (old['span'], new['span']))
    return lines


def main(argv):
    if len(argv) < 3 or argv[2] not in ('show', 'save', 'check') or (argv[2] != 'show') != (len(argv) == 4):
        sys.exit(__doc__)
    import serial  # only here: the module itself needs no pyserial (tests/tools/test_snapshot.py imports it)
    port = serial.Serial(argv[1], 115200, timeout=0.5)
    time.sleep(0.2)
    began = time.time()
    snap, image = snapshot(port)
    took = time.time() - began
    if argv[2] == 'show':
        print(json.dumps(snap['state'], indent=1))
    elif argv[2] == 'save':
        with open(argv[3], 'w') as f:
            json.dump(snap, f, indent=1)
        with open(argv[3] + '.bin', 'wb') as f:
            f.write(image)
        print('%s: %d sectors from %s to %s, read in %.0f s' % (argv[3], len(snap['sectors']), *snap['span'], took))
    else:
        with open(argv[3]) as f:
            changed = diff(json.load(f), snap)
        print('\n'.join(changed) if changed else
              'unchanged (%d sectors, read in %.0f s)' % (len(snap['sectors']), took))
        sys.exit(1 if changed else 0)


if __name__ == '__main__':
    main(sys.argv)
