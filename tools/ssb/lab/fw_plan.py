# SSB test build round 1 (COM22, build 14:16:24): FM reference, USB 1 kHz, LSB 1 kHz, USB 700 + 1900 Hz, 50 % peak.
import json, struct, subprocess, sys, time
import serial

HACKRF = r'E:\exam\PothosSDR\bin\hackrf_transfer.exe'
OUT = r'C:\Users\shijq\AppData\Local\Temp\claude\28c51b291a184075\8f0e0406-6090-4f1c-a571-3c8ba499b3e9\scratchpad\ssb'
FS = 2_000_000
FC = 433_400_000
STATS = 0x0003D2C4
TAG = sys.argv[1] if len(sys.argv) > 1 else 'fw1'
PLAN = json.loads(sys.argv[2]) if len(sys.argv) > 2 else [
    ['ssb tone 1000 0 usb 50', 1.2], ['ssb tone 1000 0 lsb 50', 1.2], ['ssb tone 700 1900 usb 50', 1.5]]

def say(*a):
    print(*a, flush=True)

class Cli:
    def __init__(self, port):
        self.s = serial.Serial(port, 115200, timeout=3)
    def req(self, line):
        b = line.encode()
        self.s.write(b'Dt' + len(b).to_bytes(2, 'big') + b)
        h = self.s.read(4)
        if len(h) < 4:
            return 'no reply'
        return self.s.read(int.from_bytes(h[2:4], 'big')).decode(errors='replace')
    def raw(self, line):
        b = line.encode()
        self.s.write(b'Dt' + len(b).to_bytes(2, 'big') + b)
        h = self.s.read(4)
        return self.s.read(int.from_bytes(h[2:4], 'big'))

c = Cli('COM22')
v = c.req('version')
if '17:31:56' not in v:
    sys.exit('COM22 is not the SSB test build: stop\n' + v)
ch = c.req('state channel')
if 'on_tx=43350000' not in ch or 'power=1 ' not in ch or 'mode=FM' not in ch:
    sys.exit('COM22 not on 433.5 FM power 1: stop\n' + ch)

total = 1.0 + sum(p[1] + 0.45 for p in PLAN) + 1.5
cap = OUT + rf'\{TAG}.iq'
hk = subprocess.Popen([HACKRF, '-r', cap, '-f', str(FC), '-s', str(FS), '-a', '0', '-l', '16', '-g', '10',
                       '-n', str(int(FS * total))], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
time.sleep(0.8)
t0 = time.perf_counter()
log = []
try:
    log.append((time.perf_counter() - t0, 'ptt on'))
    say('ptt on', c.req('ptt on'))
    time.sleep(0.5)
    for item in PLAN:
        cmd, hold = item[0], item[1]
        post = item[2] if len(item) > 2 else []
        if cmd.startswith('mem '):
            say(cmd, c.req(cmd).strip())
            log.append((time.perf_counter() - t0, cmd))
            continue
        r = c.req(cmd).strip()
        for pc in post:
            say('   ', pc, c.req(pc).strip())
        log.append((time.perf_counter() - t0, cmd + (' | ' + ';'.join(post) if post else '')))
        say(round(log[-1][0], 3), cmd, '->', r)
        time.sleep(hold)
        st = struct.unpack('<4I', c.raw(f'mem read {STATS:#x} 16'))
        say('   stats ticks/halves/late/waiting', st)
        c.req('ssb off')
        log.append((time.perf_counter() - t0, 'ssb off'))
        time.sleep(0.3)
finally:
    c.req('ssb off')
    for r in ('mem set 0x10d80 2 4096', 'mem set 0x10d7e 2 4096'):
        c.req(r)
    say('ptt off', c.req('ptt off'))
    log.append((time.perf_counter() - t0, 'ptt off'))
json.dump(log, open(OUT + rf'\{TAG}_log.json', 'w'))
try:
    hk.communicate(timeout=30)
except subprocess.TimeoutExpired:
    hk.kill(); say('hackrf_transfer killed')
say(c.req('state radio'))
say(c.req('fd read 0x50 1').strip(), c.req('state channel').split('\n')[-2])
