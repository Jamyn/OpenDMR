#!/usr/bin/env python3
"""C-12: a cable command line cut short, of a garbled length, or a lone 'D' runs on an earlier request's bytes.

Run from the root of an OpenDMR checkout, the radio on its home screen (channel or VFO), unlocked, cable at 115200:
    python3 repro_c12_cable_stale.py /dev/ttyUSB0          (Windows: COM22)
    python3 repro_c12_cable_stale.py /dev/ttyUSB0 --tx     also the PTT case below (TRANSMITS)

Default: read-only. Only `version`, `state radio` and `help` lines are sent ('help' never runs on either build), so
nothing changes on the radio and nothing is transmitted. No ELF needed. Works on v0.12.1, develop and the branch.

--tx TRANSMITS in FM at the lowest power (power=1, 50 mW) on --freq (default 438.00000 MHz): use a dummy load. It sends
`ptt on`, then a `ptt off` missing its last 2 bytes, then always a whole `ptt off`. The VFO / channel's rx, tx, mode and
power are read first and set back at the end.

Each check prints one verdict line: "as on develop (bug)", "fixed" or "unexpected".
"""
import argparse
import struct
import sys
import time

sys.path.insert(0, 'tools/debug')
import dm32dbg  # noqa: E402


def line(text):
    data = text.encode()
    return b'Dt' + struct.pack('>H', len(data)) + data


def xfer(r, data, wait=1.0):
    """Raw bytes out; everything that comes back within wait s, and when its first byte came (s, or None)"""
    p = r.p
    p.reset_input_buffer()
    start = time.time()
    p.write(data)
    p.flush()
    buf, first = b'', None
    while time.time() < start + wait:
        got = p.read(max(1, p.in_waiting)) if p.in_waiting else b''
        if got:
            if first is None:
                first = time.time() - start
            buf += got
        else:
            time.sleep(0.002)
    return buf, first


def show(r, what, data):
    reply, first = xfer(r, data)
    when = 'none' if first is None else '%.0f ms' % (first * 1000)
    print('  %-40s sent %-24r reply after %7s: %r' % (what, data, when, reply))
    return reply, first


def refused(reply):
    return reply.strip() == b'-'


def verdict(name, reply, stale):
    """stale(reply): the reply shows the earlier request's bytes were used"""
    if refused(reply):
        v = 'fixed (refused)'
    elif stale(reply):
        v = 'as on develop (bug): ran on an earlier request\'s bytes'
    else:
        v = 'unexpected'
    print('%s: %s' % (name, v))
    return v


def read_only(r):
    reply, _ = show(r, '0. a whole line (the link answers)', line('version'))
    if b'git=' not in reply:
        sys.exit('no answer to "version": a firmware without the command line, locked, or the wrong port?')
    version = reply

    show(r, '1a. a longer line first', line('state radio'))
    reply, _ = show(r, '1b. "version" with its last byte lost', line('version')[:-1])
    verdict('CHECK 1 line cut short', reply, lambda x: b'error: versio' in x or b'git=' in x)

    show(r, '2a. a one word line first', line('version'))
    garbled = bytearray(line('help'))
    garbled[2] = 0x40  # the length's high byte garbled: 0x4004 bytes, more than the 1536 byte buffer
    reply, _ = show(r, '2b. "help" with a garbled length', bytes(garbled))
    verdict('CHECK 2 garbled length', reply, lambda x: b'git=' in x)

    show(r, '3a. a one word line first', line('version'))
    reply, _ = show(r, '3b. a lone D (the rest lost)', b'D')
    verdict('CHECK 3 lone D', reply, lambda x: b'git=' in x)

    reply, _ = show(r, '4. a whole line after them', line('version'))
    print('CHECK 4 whole line after them: %s' % ('answered (as expected on every build)' if reply == version
                                                 or b'git=' in reply else 'unexpected: not answered'))


def channel_snapshot(r):
    s = r.values('state channel')
    use = dict(kv.split('=', 1) for kv in s.get('use', '').split() if '=' in kv)
    words = s.get('on_mode', '').split()
    keep = {'rx': s['on_rx'], 'tx': s['on_tx'], 'mode': words[0], 'power': use.get('power', '0')}
    rest = words[1:]
    if words[0] == 'P25' and len(rest) == 2:  # "P25 NAC 293"
        keep['nac'] = rest[1]
    else:
        keep.update(kv.split('=', 1) for kv in rest if '=' in kv)
    return keep


def restore(r, keep):
    r.cli('set ' + ' '.join('%s=%s' % kv for kv in keep.items()))
    print('restored: %s' % ' '.join('%s=%s' % kv for kv in keep.items()))


def transmitting(r):
    return r.values('state radio').get('transmitting')


def ptt_case(r, freq):
    keep = channel_snapshot(r)
    try:
        r.cli('set mode=FM rx=%d tx=%d power=1' % (freq, freq))
        time.sleep(1)
        print('  ptt on -> %r' % xfer(r, line('ptt on'), 0.3)[0])
        time.sleep(0.5)
        print('  keyed: transmitting=%s' % transmitting(r))
        reply, _ = xfer(r, line('ptt off')[:-2], 0.5)
        print('  "ptt off" missing its last 2 bytes -> %r' % reply)
        time.sleep(0.5)
        keyed = transmitting(r)
        print('  after it: transmitting=%s' % keyed)
        if refused(reply):
            v = 'fixed (refused; still keyed, as for any lost ptt off)'
        elif reply:
            v = 'as on develop (bug): ran on stale bytes, reply %r' % reply.strip()
        else:
            v = 'unexpected: no reply'
        print('CHECK 5 ptt off cut short: %s' % v)
    finally:
        xfer(r, line('ptt off'), 0.3)
        time.sleep(0.5)
        print('  whole ptt off: transmitting=%s' % transmitting(r))
        restore(r, keep)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('--tx', action='store_true', help='also the PTT case (transmits, FM, power=1)')
    ap.add_argument('--freq', type=float, default=438.0, help='MHz for --tx (default 438.0)')
    args = ap.parse_args()
    r = dm32dbg.Radio(args.port)
    r.p.timeout = 0.02
    try:
        print('firmware: %s' % ' '.join(l for l in r.cli('version').decode().split('\n') if l))
        if r.values('state ui').get('screen') not in ('vfo', 'channel'):
            sys.exit('go to the home screen (channel or VFO) first')
        read_only(r)
        if args.tx:
            ptt_case(r, int(round(args.freq * 100000)))
    finally:
        r.p.close()


if __name__ == '__main__':
    main()
