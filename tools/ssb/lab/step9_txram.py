# SSB feasibility step 9: during an FM carrier (COM22, 433.5, power 1) the HR_C7000 is put in FM mode with the
# transmit audio from its TX RAM (AUDIO_CONTROL bit 0), the FD6818 as for DMR (0x50 = 0x3B18, MIC_MUT low) so the
# baseband's MOD2 modulates; static patterns in the TX RAM (it loops 512 samples) show DC coupling, the deviation
# per unit and the step response. Addresses: build 77ff486 12:26:44 (checked).
import json, math, struct, subprocess, sys, time
import serial

HACKRF = r'E:\exam\PothosSDR\bin\hackrf_transfer.exe'
OUT = r'C:\Users\shijq\AppData\Local\Temp\claude\28c51b291a184075\8f0e0406-6090-4f1c-a571-3c8ba499b3e9\scratchpad\ssb'
FS = 2_000_000
FC = 433_400_000
SPI_W = 0x00013FC4
GPIO_OUT = 0x000131CC
PIN_MIC_MUT = 0x2E
M = 0x11000000
AUDIO_CONTROL, WORK_MODE, FM_BANDWIDTH, FM_DEV_COEF, FM_PTT = M + 0x80, M + 0x100, M + 0x500, M + 0x504, M + 0x560
FM_ADDR_SW = M + 0x56C
TXRAM = 0x16000030
N = 512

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
    def get(self, a):
        return int(self.req(f'mem get {a:#x} 4').split('=')[1], 16)
    def set(self, a, v):
        return self.req(f'mem set {a:#x} 4 {v}')
    def fill(self, samples):
        data = b''.join(struct.pack('<h', s) for s in samples)
        for i in range(0, len(data), 64):
            r = self.req(f'mem write {TXRAM + i:#x} {data[i:i + 64].hex()}')
            if r.strip() != 'ok':
                raise RuntimeError(r)

PATTERNS = [
    ('dc +8192', [8192] * N),
    ('dc -8192', [-8192] * N),
    ('dc 0', [0] * N),
    ('square 31.25 Hz +-8192', [8192] * (N // 2) + [-8192] * (N // 2)),
    ('sine 1 kHz 8192', [int(8192 * math.sin(2 * math.pi * i / 8)) for i in range(N)]),
]

c = Cli('COM22')
v = c.req('version')
if 'git=77ff486' not in v or '12:26:44' not in v:
    sys.exit('COM22 build is not the ELF the addresses came from: stop\n' + v)
ch = c.req('state channel')
if 'on_rx=43350000' not in ch or 'on_tx=43350000' not in ch or 'power=1 ' not in ch or 'mode=FM' not in ch:
    sys.exit('COM22 not on 433.5 FM power 1: stop\n' + ch)

cap = OUT + r'\step9.iq'
hk = subprocess.Popen([HACKRF, '-r', cap, '-f', str(FC), '-s', str(FS), '-a', '0', '-l', '16', '-g', '10',
                       '-n', str(FS * 9)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
time.sleep(0.8)
t0 = time.perf_counter()
log = []
saved = None
try:
    say('ptt on', c.req('ptt on'))
    time.sleep(0.3)
    saved = {a: c.get(a) for a in (AUDIO_CONTROL, WORK_MODE, FM_BANDWIDTH, FM_DEV_COEF, FM_PTT)}
    fd50 = c.req('fd read 0x50 1').strip()
    say('saved', {hex(k): hex(x) for k, x in saved.items()}, fd50)
    c.fill(PATTERNS[2][1])  # silence first
    c.req(f'call {SPI_W:#x} 0x50 0x3B18')
    c.req(f'call {GPIO_OUT:#x} {PIN_MIC_MUT} 0')
    c.set(FM_BANDWIDTH, 0x00)
    c.set(FM_DEV_COEF, 0x40A25)
    c.set(AUDIO_CONTROL, 0x03)
    c.set(WORK_MODE, 0x80)
    c.set(FM_PTT, 0x01)
    log.append((time.perf_counter() - t0, 'baseband FM on'))
    say('addr_sw', hex(c.get(FM_ADDR_SW)))
    time.sleep(0.4)
    for name, smp in PATTERNS:
        c.fill(smp)
        log.append((time.perf_counter() - t0, name))
        say(round(log[-1][0], 3), name, 'addr_sw', hex(c.get(FM_ADDR_SW)))
        time.sleep(0.4)
finally:
    if saved:
        c.set(FM_PTT, saved[FM_PTT])
        c.set(WORK_MODE, saved[WORK_MODE])
        c.set(AUDIO_CONTROL, saved[AUDIO_CONTROL])
        c.set(FM_DEV_COEF, saved[FM_DEV_COEF])
        c.set(FM_BANDWIDTH, saved[FM_BANDWIDTH])
    c.req(f'call {SPI_W:#x} 0x50 0x3B20')
    c.req(f'call {GPIO_OUT:#x} {PIN_MIC_MUT} 1')
    log.append((time.perf_counter() - t0, 'restored'))
    say('ptt off', c.req('ptt off'))
json.dump(log, open(OUT + r'\step9_log.json', 'w'))
for l in log:
    say(l)
try:
    hk.communicate(timeout=20)
except subprocess.TimeoutExpired:
    hk.kill(); say('hackrf_transfer killed')
say(c.req('state radio'))
say(c.req('fd read 0x50 1'))
