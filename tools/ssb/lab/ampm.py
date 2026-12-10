import numpy as np, json, sys
from scipy import signal
tag = sys.argv[1]
FS=2_000_000
x=np.fromfile(f'{tag}.iq',dtype=np.int8).astype(np.float32); iq=(x[0::2]+1j*x[1::2])/128; iq-=iq.mean()
bb=iq*np.exp(-2j*np.pi*106.1e3*np.arange(len(iq))/FS)
y=signal.sosfiltfilt(signal.butter(6,10e3,fs=FS,output='sos'),bb)[::20]; fs=100_000
blk=2000; p=np.abs(iq[:len(iq)//blk*blk].reshape(-1,blk)).mean(axis=1)
start=np.argmax(p>0.02)*blk/FS
log=json.load(open(f'{tag}_log.json')); base=log[0][0]
rows=[]
for i,(t,cmd) in enumerate(log):
    if not cmd.startswith('ssb env'): continue
    X=int(cmd.split()[2]); R=int(cmd.split()[3])
    a=t-base+start+0.1; b=log[i+1][0]-base+start-0.25
    seg=y[int(a*fs):int(b*fs)]
    P=2000; n=len(seg)//P
    # each half's settled part: the PA drive square: X for 10 ms, R for 10 ms (the order unknown: by amplitude)
    S=seg[:n*P].reshape(n,P)
    A=np.abs(S).mean(axis=0)
    # find the edge: the largest change in amplitude
    d=np.abs(np.diff(np.convolve(A,np.ones(50)/50,mode='same')))
    e=np.argmax(d[100:-100])+100
    Sr=np.roll(S,-e,axis=1)
    # two settled windows: 6-9.5 ms after each edge
    w1=Sr[:,600:950]; w2=Sr[:,1600:1950]
    z1=w1.mean(axis=1); z2=w2.mean(axis=1)   # complex mean per period
    ratio=np.mean(z1/np.where(np.abs(z2)>0,z2,1))
    a1=np.abs(w1).mean(); a2=np.abs(w2).mean()
    if a1 > a2:  # w1 is the higher drive
        hi_amp, lo_amp, ph = a1, a2, np.angle(ratio)
    else:
        hi_amp, lo_amp, ph = a2, a1, -np.angle(ratio)
    # which window is X: if X > R, X is the higher
    if X > R: ampX, ampR, phX = hi_amp, lo_amp, ph
    else: ampX, ampR, phX = lo_amp, hi_amp, -ph
    rows.append((X, ampX/ampR, np.degrees(phX)))
    print(f'{cmd:22s}  amp(X)/amp(1600) {ampX/ampR:6.3f}   phase(X) - phase(1600) {np.degrees(phX):+7.1f} deg')
np.save(f'{tag}_ampm.npy', np.array(rows))
