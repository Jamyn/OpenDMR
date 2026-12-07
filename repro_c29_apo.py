#!/usr/bin/env python3
"""Auto Power Off with the power knob on: the radio goes dark, then restarts about 10 s later; until then (or for good
on a build that only removes the restart) it keeps receiving and playing what it hears.

    python3 repro_c29_apo.py PORT ELF          develop or this branch, about 1 min, no hands
    python3 repro_c29_apo.py PORT ELF --listen the same, and you listen once (a second FM radio, below)
    python3 repro_c29_apo.py PORT --release    any build (v0.12.1): about 33 min, you read the screen once
    --apo-rf with any of them: "APO with RF" set On for the run (both modes reach the same power off)

Run from the root of an OpenDMR checkout, on the channel or VFO screen, the power knob on. No transmission.
No boot PIN (the radio restarts on develop). A quiet channel: with "APO with RF" on, received audio holds the timer.

Both: Options > General options > Auto Pwr-Off is set to 30 with the keys and OK (saved, as the user does it).

ELF (src/build/opendmr.elf of the build on the radio): the Auto Power Off is brought forward instead of waited for.
Any cable request counts as a key press for 2 s, which restarts the 30 min, so apo_from_ms (idle.c) is put 5 s in
the future: idle_check_1s() then finds the time since it past the limit at its next 1 s check, and the input task
runs the power off as it does after 30 min. The script then reads systime_ms (the uptime), systime_app_passes (the
input task's passes: they stop at the power off) and systime_watchdog_resets once a second for 20 s:
    the uptime goes back to 0 and watchdog_resets + 1 about 10 s after the passes stop -> "as on develop (bug)"
    the passes stopped, no restart in 20 s (the radio stays dark)                  -> "fixed"
About 2 s after the passes stop it also reads the pins of what should be off (GPIO data registers): the speaker
amplifier, the two LNAs (the receiver's; read 5 times, the power saving turns them off in turns), the GPS supply,
the two LEDs, the LCD and key backlights:
    all off                                                                         -> "fixed"
    any on (develop before the restart; a build that only removes the restart)       -> "as on develop (bug)"
On this branch it then sends `reboot` (the only way back with the knob on, besides the knob itself).

--listen (by ear; develop restarts about 10 s after going dark, so this is for this branch or a build that only
removes the restart): put
the radio on a free FM frequency without tones first, and have a second FM radio on it, not keyed. Once dark the
script asks you to key the second radio while it polls `state radio` and the speaker amplifier's pin over the cable,
then to pull the cable's plug out of the radio (the plug cuts the speaker; the USB end stays in), key the second radio
again for a few seconds and say whether the dark radio played it, then plug it back in.

--release: no symbols, so the 30 min are waited for, with the cable silent (a request restarts them). The radio beeps
at 29 min and goes dark at 30. At about 31.5 min the script opens Main menu > Radio info: on develop and v0.12.1 the
radio has restarted, the menu opens, and you type the Uptime shown (about 0:01 -> "as on develop (bug)"). On this
branch the screen stays dark and the menu doesn't open ("fixed"); the script sends `reboot`.

At the end Auto Pwr-Off is set back with the keys, and the settings and VFO sectors (0x6000, 0x7000), read first, are
compared and any 256-byte piece that differs is written back (`flash write`).
"""
import argparse
import os
import struct
import sys
import time

sys.path.insert(0, os.path.join(os.getcwd(), 'tools', 'debug'))
try:
    import dm32dbg  # noqa: E402
    from radio import Radio  # noqa: E402
except ImportError:
    raise SystemExit('run this from the root of an OpenDMR checkout (it uses tools/debug/radio.py and dm32dbg.py)')

SECTORS = (0x6000, 0x7000)  # the settings, the VFOs: what the menu's OK and the power off's saves write
APO_ROW, APO_RF_ROW = 'Auto Pwr-Off', 'APO with RF'
APO_VALUES = ['No', '30', '60', '90', '120', '180']  # the order the right key steps through
RELEASE_WAIT_S = 31.5 * 60
# Pins that are off after the power off on this branch: (name, GPIO data register, bit, level when on)
GPIOA_DR, GPIOB_DR = 0x14020000, 0x14100000
IO_DIPLEX0 = 0x11000034  # bit 17: 1 = the LCD backlight pin a GPIO, 0 = PWM0's (lit at a dimmed level)
PINS = [('speaker amplifier', GPIOB_DR, 0x35 - 32, 1), ('LNA VHF', GPIOB_DR, 0x22 - 32, 1),
        ('LNA UHF', GPIOB_DR, 0x24 - 32, 1), ('GPS', GPIOB_DR, 0x2C - 32, 0), ('green LED', GPIOB_DR, 0, 1),
        ('red LED', GPIOB_DR, 1, 1), ('LCD backlight', GPIOA_DR, 0x0F, 1), ('key backlight', GPIOB_DR, 0x28 - 32, 1)]


class Elf:
    """Symbols of the firmware's ELF32 (functions and variables, static ones too) without nm"""

    def __init__(self, path):
        data = open(path, 'rb').read()
        if data[:4] != b'\x7fELF' or data[4] != 1 or data[5] != 1:
            raise SystemExit('%s: not a little-endian ELF32' % path)
        self.data = data
        shoff, = struct.unpack_from('<I', data, 0x20)
        shentsize, shnum = struct.unpack_from('<HH', data, 0x2E)
        sections = [struct.unpack_from('<10I', data, shoff + i * shentsize) for i in range(shnum)]
        self.symbols = {}
        for sh in sections:
            if sh[1] != 2:  # SHT_SYMTAB
                continue
            strings = sections[sh[6]][4]
            for at in range(sh[4], sh[4] + sh[5], 16):
                name, value, _, info, _, _ = struct.unpack_from('<IIIBBH', data, at)
                if info & 15 not in (1, 2):  # objects, functions
                    continue
                text = data[strings + name:data.index(b'\0', strings + name)].decode('ascii', 'replace')
                self.symbols.setdefault(text, set()).add(value)

    def find(self, name):
        values = self.symbols.get(name, set())
        if len(values) != 1:
            raise SystemExit('%s: %s in the ELF' % (name, 'not' if not values else 'more than one'))
        return next(iter(values))


def connect(port, elf_path=None):
    r = Radio(port)
    d = dm32dbg.Radio.__new__(dm32dbg.Radio)  # dm32dbg's memory commands on the same port
    d.p = r.port
    version = dict(l.split('=', 1) for l in r.request('version').splitlines() if '=' in l)
    git = version.get('git', '')
    print('radio: git %s, build %s' % (git or '?', version.get('build', '?')))
    elf = None
    if elf_path:
        elf = Elf(elf_path)
        if not git or git.encode() not in elf.data:
            raise SystemExit('the radio runs %r, not the build of %s: its addresses would be wrong' % (git, elf_path))
    return r, d, elf


def flash_read(r, d, address, length):
    """Data flash bytes by the CPS's read ('R' 1). It opens the CPS screen, which takes the keys until the CPS's
    close ('C' 5) and 2 s after it: closed here, and waited for"""
    data = b''
    while len(data) < length:
        n = min(1024, length - len(data))
        data += d.request(b'R\x01' + struct.pack('>IH', address + len(data), n), b'R' + struct.pack('>H', n),
                          3 + n)[3:]
    r.port.reset_input_buffer()
    r.port.write(b'C\x05')
    r.port.read(1)  # '-'
    start, shown = time.time(), False
    while True:  # the screen comes (or not) a moment after the read, and goes 2 s after the close
        if r.state('ui').get('screen') == 'cps':
            shown = True
        elif shown or time.time() > start + 1.0:
            return data
        if time.time() > start + 8:
            raise RuntimeError('the CPS screen stays open')
        time.sleep(0.2)


def read_sectors(r, d):
    return {s: flash_read(r, d, s, 4096) for s in SECTORS}


def put_back(r, d, before):
    """The sectors compared with before; pieces that differ written back"""
    after = read_sectors(r, d)
    changed = []
    for s in SECTORS:
        for at in range(0, 4096, 256):
            if after[s][at:at + 256] != before[s][at:at + 256]:
                changed.append('0x%x' % (s + at))
                d.cli('flash write 0x%x %s' % (s + at, before[s][at:at + 256].hex()))
    return changed


def verdict(check, seen, result):
    print('%-34s %-56s -> %s' % (check, seen, result))


def set_apo(r, value, rf=None):
    """Auto Pwr-Off set to value ('30', 'No' ...), and APO with RF to rf ('On', 'Off', None: as it is), with the arrow
    keys and OK; the values found before and after"""
    r.main_menu('Options', 'General options')
    s = r.row(APO_ROW)
    old = s.get('value')
    if old not in APO_VALUES or value not in APO_VALUES:
        r.key('red')  # Cancel
        r.home()
        raise SystemExit('Auto Pwr-Off shows %r, expected one of %s' % (old, ' '.join(APO_VALUES)))
    steps = APO_VALUES.index(value) - APO_VALUES.index(old)
    for _ in range(abs(steps)):
        r.key('right' if steps > 0 else 'left')
    old_rf = r.row(APO_RF_ROW).get('value')
    if rf is not None and rf != old_rf:
        r.key('right' if rf == 'On' else 'left')
        steps = 1
    now_rf = r.row(APO_RF_ROW).get('value')
    now = r.row(APO_ROW).get('value')
    r.key('green' if steps else 'red')  # OK (saved), or Cancel: nothing changed
    time.sleep(0.5)
    r.home()
    return old, now, old_rf, now_rf


def pins_on(d):
    """The pins of PINS found on, and the LCD backlight pin given to PWM0. The LNAs read until one is on, for up to
    3 s: with Eco on the power saving turns them off in turns, and one read can land in an off phase"""
    on = set()
    end = time.time() + 3
    first = True
    while first or (time.time() < end and not any('LNA' in n for n in on)):
        regs = {a: d.value_read(a, 4) for a in (GPIOA_DR, GPIOB_DR)}
        on |= {n for n, a, bit, level in PINS if ((regs[a] >> bit) & 1) == level and (first or 'LNA' in n)}
        first = False
        time.sleep(0.1)
    if not (d.value_read(IO_DIPLEX0, 4) >> 17) & 1:
        on.add('LCD backlight (PWM)')
    return sorted(on)


def listen(r, d):
    """While a second radio keys: the dark radio's receiver over the cable (its plug cuts the speaker), then by ear"""
    input('Dark now. Key the second radio and keep it keyed, then press Enter: ')
    seen = amp = 0
    for _ in range(10):
        try:
            seen += r.state('radio').get('receiving') == '1'
            amp += (d.value_read(GPIOB_DR, 4) >> (0x35 - 32)) & 1
        except Exception:  # noqa: BLE001
            pass
        time.sleep(0.5)
    verdict('dark radio, keyed, cable in:', 'receiving=1 in %d of 10 polls, speaker amplifier on in %d' % (seen, amp),
            'as on develop (bug)' if seen or amp else 'fixed')
    input('Release the second radio, then press Enter: ')
    input('Now pull the cable\'s plug out of the radio (the USB end stays in), key the second radio for 5 s and '
          'listen to this one; then plug the cable back in and press Enter: ')
    while True:
        heard = input('Did the dark radio play it? [y/n]: ').strip().lower()
        if heard in ('y', 'n'):
            return heard == 'y'


def wait_home(r, seconds=20):
    """After a restart: the channel or VFO screen up (the start screen takes the keys until then)"""
    end = time.time() + seconds
    while time.time() < end:
        try:
            if r.state('ui').get('screen') in ('vfo', 'channel'):
                return
        except Exception:  # noqa: BLE001
            pass
        time.sleep(1)
    raise RuntimeError('no home screen %d s after the restart (a boot PIN?)' % seconds)


def reconnect(port, d, seconds=30):
    """The radio's port opened again once it answers (after a restart)"""
    end = time.time() + seconds
    while time.time() < end:
        r = None
        try:
            r = Radio(port)
            r.request('version')
            d.p = r.port
            wait_home(r)
            return r
        except Exception:  # noqa: BLE001
            if r is not None:
                r.close()  # Windows can't open a COM port this process still holds
            time.sleep(1)
    raise SystemExit('the radio does not answer on %s' % port)


def run_elf(r, d, elf, port, by_ear=False):
    at = {n: elf.find(n) for n in ('systime_ms', 'systime_app_passes', 'systime_watchdog_resets', 'apo_from_ms')}
    get = lambda n: d.value_read(at[n], 4)  # noqa: E731
    resets0, now = get('systime_watchdog_resets'), get('systime_ms')
    print('before: uptime %.1f s, watchdog_resets %d' % (now / 1000, resets0))
    d.value_write(at['apo_from_ms'], 4, now + 5000)
    t0 = time.time()
    print('apo_from_ms set 5 s ahead: the auto power off at the next 1 s check')
    last_ms, last_passes, stopped, restarted, checked = now, None, None, None, False
    while time.time() - t0 < (25 if not by_ear else 300):
        time.sleep(1)
        try:
            ms, passes = get('systime_ms'), get('systime_app_passes')
        except Exception:  # noqa: BLE001
            print('  +%4.1f s no answer' % (time.time() - t0))
            continue
        print('  +%4.1f s uptime %.1f s, input task passes %d' % (time.time() - t0, ms / 1000, passes))
        if ms < last_ms:
            restarted = time.time()
            break
        if passes == last_passes and stopped is None:
            stopped = time.time() - 1
        if stopped is not None and not checked and time.time() - stopped >= 2:
            checked = True
            on = pins_on(d)
            verdict('dark radio, what is on:', ', '.join(on) if on else 'nothing (pins read)',
                    'as on develop (bug)' if on else 'fixed')
            if by_ear:
                heard = listen(r, d)
                verdict('dark radio, by ear:', 'played the other radio' if heard else 'silent',
                        'as on develop (bug)' if heard else 'fixed')
                ms = get('systime_ms')  # a restart while you listened: seen at the next pass
                last_ms = ms if ms >= last_ms else last_ms
                continue
        if stopped is not None and time.time() - stopped > 20:
            break
        last_ms, last_passes = ms, passes
    if restarted is not None:
        wait_home(r)
        resets = get('systime_watchdog_resets')
        verdict('auto power off, knob on:', 'restarted about %.0f s after the power off, watchdog_resets %d -> %d'
                % (restarted - (stopped or t0), resets0, resets), 'as on develop (bug)' if resets == resets0 + 1
                else 'unexpected')
        return r
    if stopped is None:
        verdict('auto power off, knob on:', 'the input task kept running: no power off', 'unexpected')
        return r
    verdict('auto power off, knob on:', 'dark, no restart %.0f s after the power off' % (time.time() - stopped),
            'fixed')
    d.reboot()  # the cable task still answers; the knob off and on does the same
    time.sleep(3)
    r.close()
    r = reconnect(port, d)
    print('after `reboot`: uptime %.1f s' % (get('systime_ms') / 1000))
    return r


def run_release(r, d, port):
    print('Touch nothing now; the script sends nothing for %.1f min (a cable request restarts the 30 min).'
          % (RELEASE_WAIT_S / 60))
    print('At 29 min the radio beeps (the auto power off warning), at 30 min the screen goes dark.')
    t0 = time.time()
    while time.time() - t0 < RELEASE_WAIT_S:
        time.sleep(30)
        print('  %4.1f min' % ((time.time() - t0) / 60), flush=True)
    before = r.state('ui').get('screen')
    try:  # the main menu, if the UI runs; a dead UI's queue is full by now: `key` answers busy
        r.command('key green long')
        r.wait(lambda s: s.get('screen') == 'list', timeout=3)
    except RuntimeError:
        verdict('auto power off, knob on:', 'the UI no longer runs (screen %s, dark): no restart' % before, 'fixed')
        d.reboot()
        time.sleep(3)
        r.close()
        return reconnect(port, d)
    r.home()
    r.main_menu()
    r.row('Radio info')
    r.key('green')
    uptime = input('Radio info is open: scroll down to Uptime and type what it shows (h:mm): ').strip()
    r.home()
    try:
        h, m = (int(x) for x in uptime.split(':'))
    except ValueError:
        raise SystemExit('not h:mm: %r' % uptime)
    if h * 60 + m < 5:
        verdict('auto power off, knob on:', 'the radio runs again, uptime %s' % uptime, 'as on develop (bug)')
    else:
        verdict('auto power off, knob on:', 'uptime %s: no auto power off (audio heard? a key?)' % uptime,
                'unexpected')
    return r


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('elf', nargs='?')
    ap.add_argument('--release', action='store_true', help='no ELF: the 30 min waited for')
    ap.add_argument('--apo-rf', action='store_true', help='APO with RF set On for the run, put back after')
    ap.add_argument('--listen', action='store_true', help='with the ELF: you listen once, with a second FM radio')
    args = ap.parse_args()
    if bool(args.elf) == args.release:
        raise SystemExit('give the ELF of the build on the radio, or --release')
    if args.listen and not args.elf:
        raise SystemExit('--listen needs the ELF')

    r, d, elf = connect(args.port, args.elf)
    r.home()
    before = read_sectors(r, d)
    old = old_rf = None
    try:
        old, now, old_rf, now_rf = set_apo(r, '30', 'On' if args.apo_rf else None)
        print('Auto Pwr-Off %s -> %s, APO with RF %s -> %s' % (old, now, old_rf, now_rf))
        if now != '30' or (args.apo_rf and now_rf != 'On'):
            raise SystemExit('Auto Pwr-Off did not take 30, or APO with RF On')
        r = run_elf(r, d, elf, args.port, args.listen) if elf else run_release(r, d, args.port)
    finally:
        try:
            if old is not None:
                wait_home(r)
                r.home()
                print('Auto Pwr-Off back: %s -> %s, APO with RF %s -> %s' % set_apo(r, old, old_rf))
        except (Exception, SystemExit) as e:  # noqa: BLE001
            print('Auto Pwr-Off NOT set back (%s): set it to %s by hand (Options > General options)' % (e, old))
        try:
            changed = put_back(r, d, before)
            print('flash: %s' % ('sectors 0x6000 and 0x7000 as before' if not changed else
                                 'written back at %s; switch the radio off and on' % ' '.join(changed)))
        except (Exception, SystemExit) as e:  # noqa: BLE001
            print('FLASH CHECK FAILED (%s): compare the settings with the CPS' % e)


if __name__ == '__main__':
    main()
