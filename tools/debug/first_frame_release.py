#!/usr/bin/env python3
"""python3 tools/debug/first_frame_release.py PORT OUTDIR N   as first_frame_air.py, for an image without symbols (a release): NXDN

IT TRANSMITS: N times two transmissions, 438.000 MHz, 50 mW: use a dummy load, the RTL-SDR's whip near it. Is the
second one's first voice frame the first of the last group of 4 that the one before sent?
"""
import os, signal, subprocess, sys, time
import numpy as np
port, out, n = sys.argv[1], sys.argv[2], int(sys.argv[3])
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import first_frame_air as f
from radio import Radio
r = Radio(port)
print(r.request('version').replace('\n', ' '), 'rf_chip', r.state('radio')['rf_chip'])
git = r.request('version').split('git=')[1].split()[0]
def rx():
    t = time.time()
    while (lambda s: (s['radio'], s['transmitting']))(r.state('radio')) != ('rx', '0'):
        if time.time() - t > 10:
            r.request('ptt off'); raise RuntimeError('not back to receiving')
        time.sleep(.1)
def over(sec):
    try:
        r.request('ptt press'); time.sleep(sec)
    finally:
        r.request('ptt release')
    rx()
was = r.state('channel'); rx()
try:
    assert r.request('set mode=NXDN rate=48 power=1 rx=43800000 tx=43800000').strip() == 'ok'; time.sleep(2)
    ch = r.state('channel'); assert ch['on_tx'] == '43800000' and 'power=1 ' in ch['use'] + ' ', ch; rx()
    hits = 0
    for k in range(n):
        raw = '%s/rel.u8' % out
        p = f.record(raw)
        try:
            time.sleep(1.5); over(1.5 + .07 * k); time.sleep(.5); over(1.5); time.sleep(.5)
        finally:
            p.send_signal(signal.SIGINT); p.wait(10)
        iq, peak = f.to_baseband(raw); os.remove(raw)
        np.savez_compressed('%s/release-%s-%d.npz' % (out, git, k), iq=iq, mode='NXDN', git=git, peak=peak)
        runs, snr = f.carrier_on(iq)
        a, b = [f.nxdn(iq[max(0, x - f.FS // 10):y + f.FS // 10]) for x, y in runs[-2:]]
        one, two = [x for x, _ in a[1]], [x for x, _ in b[1]]
        at = [i - len(one) for i, x in enumerate(one) if x == two[0]]
        hits += at == [-4]
        print('trial %d: %.0f dB, %d transmissions, %d + %d voice frames (%d + %d bit errors); the second starts %s %s; in the first at %s from its end, frame %s'
              % (k, snr, len(runs), len(one), len(two), sum(e for _, e in a[1]), sum(e for _, e in b[1]), two[0], two[1], at, one[-4]))
    print('%d of %d start with the first frame of the last group before (and it is nowhere else in it)' % (hits, n))
finally:
    rx(); print('VFO:', r.request('set mode=%s rx=%s tx=%s' % (was['on_mode'].split()[0], was['on_rx'], was['on_tx'])).strip())
