#!/usr/bin/env python3
"""The hotspot's network DMR frames and BPTCdecode()'s overrun past BPTCRaw[196], on the radio. Run from the root of an
OpenDMR checkout, the radio on the VFO or channel screen:

    python3 repro_c07_hotspot.py PORT ELF --transmit [--mhz 441.0] [--level 25] [--nm PATH]

**It transmits**: the radio relays a short network call as MMDVMHost would send it (voice LC header, 5 superframes
of silence, terminator: about 2 s) on 441.000 MHz (--mhz), RF level 25 of 255 (--level). Use a dummy load.
--transmit says you have one; without it nothing is done.

ELF: src/build/opendmr.elf of the build on the radio (RAM addresses: settings.hotspot_type, BPTCRaw).

1. The bytes after BPTCRaw[196] that no variable uses (alignment padding before the next one, from nm -S) are set to
   0x5A over the cable. The hotspot (MMDVM, switched on in RAM only) relays the call; every frame with a full burst
   goes through BPTCdecode(). develop's 13th pass writes BPTCRaw[196..203]: the padding then holds 0 / 1 bits; the fix
   writes 12 passes, the padding keeps 0x5A. (The other overrun, embeddedDataAddData()'s on the stack, isn't visible
   this way: it is shown on the PC with AddressSanitizer, my fork's testing branch tests/hotspot/.)
2. The same on both builds (regression): no frame refused (NAK), and the header decoded (trxDMRID 1234567, TG 9).
Afterwards: the hotspot type back as it was (RAM), the host gone silent so the hotspot ends by itself (20 s).
"""
import argparse
import os
import shutil
import subprocess
import sys
import time

sys.path.insert(0, 'tools/debug')
import dm32dbg  # noqa: E402
from radio import Radio  # noqa: E402

SETTINGS_MAGIC = 0x477B
HOTSPOT_TYPE_AT = 83  # offsetof(settings_t, hotspot_type): 0 off, 1 MMDVM, 2 BlueDV
SENTINEL = 0x5A
GET_VERSION, GET_STATUS, SET_CONFIG, SET_MODE, SET_FREQ, DMR_DATA2 = 0x00, 0x01, 0x02, 0x03, 0x04, 0x1A
NAK = 0x7F
MODE_IDLE, MODE_DMR = 0, 2
CALL = (  # gen_call 1234567 9 1 5: DMR_DATA2 payloads (control byte + 33-byte burst)
    '41028F083403680F981A203F20C46DFF57D75DF5DE33D8174813A004405401BB00AE',
    '20F801A99F8CE0800000F801A99F8755FD7DF75F7CE0800000F801A99F8CE0800000',
    '01F801A99F8CE0800000F801A99F81303000F0091CE0800000F801A99F8CE0800000',
    '02F801A99F8CE0800000F801A99F817050C000674CE0800000F801A99F8CE0800000',
    '03F801A99F8CE0800000F801A99F817030F090574CE0800000F801A99F8CE0800000',
    '04F801A99F8CE0800000F801A99F8150606060507CE0800000F801A99F8CE0800000',
    '05F801A99F8CE0800000F801A99F81100000000E2CE0800000F801A99F8CE0800000',
    '20F801A99F8CE0800000F801A99F8755FD7DF75F7CE0800000F801A99F8CE0800000',
    '01F801A99F8CE0800000F801A99F81303000F0091CE0800000F801A99F8CE0800000',
    '02F801A99F8CE0800000F801A99F817050C000674CE0800000F801A99F8CE0800000',
    '03F801A99F8CE0800000F801A99F817030F090574CE0800000F801A99F8CE0800000',
    '04F801A99F8CE0800000F801A99F8150606060507CE0800000F801A99F8CE0800000',
    '05F801A99F8CE0800000F801A99F81100000000E2CE0800000F801A99F8CE0800000',
    '20F801A99F8CE0800000F801A99F8755FD7DF75F7CE0800000F801A99F8CE0800000',
    '01F801A99F8CE0800000F801A99F81303000F0091CE0800000F801A99F8CE0800000',
    '02F801A99F8CE0800000F801A99F817050C000674CE0800000F801A99F8CE0800000',
    '03F801A99F8CE0800000F801A99F817030F090574CE0800000F801A99F8CE0800000',
    '04F801A99F8CE0800000F801A99F8150606060507CE0800000F801A99F8CE0800000',
    '05F801A99F8CE0800000F801A99F81100000000E2CE0800000F801A99F8CE0800000',
    '20F801A99F8CE0800000F801A99F8755FD7DF75F7CE0800000F801A99F8CE0800000',
    '01F801A99F8CE0800000F801A99F81303000F0091CE0800000F801A99F8CE0800000',
    '02F801A99F8CE0800000F801A99F817050C000674CE0800000F801A99F8CE0800000',
    '03F801A99F8CE0800000F801A99F817030F090574CE0800000F801A99F8CE0800000',
    '04F801A99F8CE0800000F801A99F8150606060507CE0800000F801A99F8CE0800000',
    '05F801A99F8CE0800000F801A99F81100000000E2CE0800000F801A99F8CE0800000',
    '20F801A99F8CE0800000F801A99F8755FD7DF75F7CE0800000F801A99F8CE0800000',
    '01F801A99F8CE0800000F801A99F81303000F0091CE0800000F801A99F8CE0800000',
    '02F801A99F8CE0800000F801A99F817050C000674CE0800000F801A99F8CE0800000',
    '03F801A99F8CE0800000F801A99F817030F090574CE0800000F801A99F8CE0800000',
    '04F801A99F8CE0800000F801A99F8150606060507CE0800000F801A99F8CE0800000',
    '05F801A99F8CE0800000F801A99F81100000000E2CE0800000F801A99F8CE0800000',
    '4202E008E003D80FE01A503F80C4ADFF57D75DF5D966CC147014C008005C01A2009D',
)


def nm_sized(elf, nm=None):
    """[(address, size, name)] from nm -S (size 0 when nm gives none)"""
    tool = nm or (dm32dbg.NM if os.path.exists(dm32dbg.NM) else None) or shutil.which('csky-elfabiv2-nm') or \
        shutil.which('csky-unknown-elf-nm')
    if not tool:
        sys.exit('no csky nm found: give --nm PATH (the firmware toolchain\'s nm)')
    out = subprocess.run([tool, '-S', elf], capture_output=True, text=True, check=True).stdout
    table = []
    for parts in (line.split() for line in out.splitlines()):
        if len(parts) == 4:
            table.append((int(parts[0], 16), int(parts[1], 16), parts[3]))
        elif len(parts) == 3:
            table.append((int(parts[0], 16), 0, parts[2]))
    return table


def address_of(table, name):
    found = [a for a, _, n in table if n == name]
    if len(found) != 1:
        sys.exit('%s: %d definitions in the ELF' % (name, len(found)))
    return found[0]


def padding_after(table, name, length):
    """the bytes of the length after the array name that no symbol covers"""
    start = address_of(table, name) + [s for a, s, n in table if n == name][0]
    used = {b for a, s, _ in table if a < start + length and a + s > start for b in range(a, a + max(s, 1))}
    return [b for b in range(start, start + length) if b not in used]


class Mmdvm:
    """a minimal MMDVM host on the cable (MMDVMHost's start, then frames)"""
    def __init__(self, port):
        self.p = port
        self.pending = b''
        self.naks = 0

    def replies(self, wait):
        end = time.time() + wait
        while True:
            self.pending += self.p.read(self.p.in_waiting or 1)
            if time.time() >= end:
                break
        while len(self.pending) >= 3:
            if self.pending[0] != 0xE0:
                self.pending = self.pending[1:]
                continue
            n = self.pending[1]
            if len(self.pending) < n:
                break
            frame, self.pending = self.pending[:n], self.pending[n:]
            if frame[2] == NAK:
                self.naks += 1

    def send(self, cmd, payload=b'', wait=0.1):
        self.p.write(bytes([0xE0, len(payload) + 3, cmd]) + payload)
        self.replies(wait)


def relay_call(port, hz, level):
    m = Mmdvm(port)
    timeout = port.timeout
    port.timeout = 0.02
    try:
        m.send(GET_VERSION, wait=0.3)
        cfg = bytearray(23)
        cfg[0], cfg[1], cfg[2], cfg[3], cfg[4], cfg[5], cfg[6], cfg[8] = 0x80, 0x02, 10, MODE_IDLE, 128, 128, 1, 128
        m.send(SET_CONFIG, bytes(cfg))
        f = hz.to_bytes(4, 'little')
        m.send(SET_FREQ, b'\x00' + f + f + bytes([level]) + (439987500).to_bytes(4, 'little'))
        m.send(SET_MODE, bytes([MODE_DMR]))
        t0 = time.time()
        for i, line in enumerate(CALL):  # a frame every 60 ms (DMO: one slot)
            m.send(DMR_DATA2, bytes.fromhex(line), wait=0.0)
            if i % 6 == 5:
                m.send(GET_STATUS, wait=0.0)
            while time.time() < t0 + 0.06 * (i + 1):
                m.replies(0.005)
        time.sleep(1.0)
        m.send(GET_STATUS, wait=0.2)
        m.send(SET_MODE, bytes([MODE_IDLE]), wait=0.2)
    finally:
        port.timeout = timeout
    return m.naks


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('elf')
    ap.add_argument('--transmit', action='store_true', help='it transmits: say you have a dummy load')
    ap.add_argument('--mhz', type=float, default=441.0)
    ap.add_argument('--level', type=int, default=25, help='RF level 0-255 (MMDVM), default 25')
    ap.add_argument('--nm', help='the firmware toolchain\'s nm, if dm32dbg.py\'s is not there')
    a = ap.parse_args()
    if not a.transmit:
        sys.exit('this transmits about 2 s on %.3f MHz: connect a dummy load and add --transmit' % a.mhz)
    table = nm_sized(a.elf, a.nm)
    settings = address_of(table, 'settings')
    pad = padding_after(table, 'BPTCRaw', 8)  # a 13th pass writes BPTCRaw[196..203]

    r = Radio(a.port)
    d = dm32dbg.Radio.__new__(dm32dbg.Radio)
    d.p = r.port
    print('radio: %s' % r.request('version').replace('\n', ' '))
    if d.value_read(settings, 4) != SETTINGS_MAGIC:
        sys.exit('the ELF is not the build on the radio (settings not found at its address): nothing done')
    hotspot_type = d.value_read(settings + HOTSPOT_TYPE_AT, 1)
    if hotspot_type != 0:
        sys.exit('the hotspot is on in the settings (type %d): switch it off and run again; nothing done' % hotspot_type)
    if not pad:
        sys.exit('no padding after BPTCRaw in this build: the overrun can\'t be seen this way; nothing done')
    r.home()
    for b in pad:
        d.value_write(b, 1, SENTINEL)
    try:
        d.value_write(settings + HOTSPOT_TYPE_AT, 1, 1)  # MMDVM, in RAM only
        naks = relay_call(r.port, int(round(a.mhz * 1e6)), a.level)
        time.sleep(0.5)
        after = [d.value_read(b, 1) for b in pad]
        kept = all(v == SENTINEL for v in after)
        print('the %d padding bytes after BPTCRaw[196] (0x%X..), set to 0x%02X before the call: now %s -> %s' %
              (len(pad), pad[0], SENTINEL, ' '.join('%02X' % v for v in after),
               'fixed' if kept else 'as on develop (bug): written past the array'))
        dmr_id = d.value_read(address_of(table, 'trxDMRID'), 4)
        tg = d.value_read(address_of(table, 'trxTalkGroupOrPcId'), 4) & 0xFFFFFF
        print('the call: %d frames, %d NAKs; header decoded: ID %d, TG %d -> %s' %
              (len(CALL), naks, dmr_id, tg, 'the same on both builds (regression check)'
               if (naks, dmr_id, tg) == (0, 1234567, 9) else 'unexpected'))
    finally:
        # the hotspot ends itself 20 s after the host's last frame only while the type is MMDVM (hotspot.c): the
        # type goes back after that
        print('waiting for the hotspot to end (the host silent for 20 s)...')
        try:
            r.wait(lambda s: s.get('screen') in ('vfo', 'channel'), 40)
            print('back on the home screen')
        except RuntimeError:
            print('still on the hotspot screen after 40 s: power the radio off and on')
        d.value_write(settings + HOTSPOT_TYPE_AT, 1, hotspot_type)


if __name__ == '__main__':
    main()
