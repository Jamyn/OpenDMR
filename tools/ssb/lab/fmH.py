import numpy as np, json, sys
from scipy import signal
tag = sys.argv[1] if len(sys.argv) > 1 else 'step14'
FS=2_000_000
x=np.fromfile(f'{tag}.iq',dtype=np.int8).astype(np.float32); iq=(x[0::2]+1j*x[1::2])/128; iq-=iq.mean()
bb=iq*np.exp(-2j*np.pi*106.0e3*np.arange(len(iq))/FS)
y=signal.sosfiltfilt(signal.butter(6,30e3,fs=FS,output='sos'),bb)[::20]; fs=100_000
inst=np.angle(y[1:]*np.conj(y[:-1]))*fs/(2*np.pi)
blk=2000; p=np.abs(iq[:len(iq)//blk*blk].reshape(-1,blk)).mean(axis=1)
start=np.argmax(p>0.02)*blk/FS
log=json.load(open(f'{tag}_log.json')); base=log[0][0]
k=[i for i,l in enumerate(log) if l[1]=='multisine'][0]
t1=log[k][0]-base+start+0.1; t2=log[k+1][0]-base+start-0.3
seg=inst[int(t1*fs):int(t2*fs)]; seg=seg-seg.mean()
q=np.load('msine_units.npy').astype(float); X=np.fft.fft(q)
best=None
for P in np.arange(6399.0,6401.5,0.02):
    n=int(len(seg)//P)-1
    idx=(np.arange(6400)[None,:]*(P/6400)+(np.arange(n)*P)[:,None])
    fold=np.interp(idx.ravel(),np.arange(len(seg)),seg).reshape(n,6400)
    coh=np.var(fold.mean(axis=0))/np.var(fold)
    if best is None or coh>best[0]: best=(coh,P,fold.mean(axis=0),n)
coh,P,fold,n=best
print(f'period {P:.2f} samples ({n} periods), coherence {coh:.3f}')
Y=np.fft.fft(fold)[:256]/6400*512
H=Y[1:256]/X[1:256]
f=np.arange(1,256)*15.625
ph=np.unwrap(np.angle(H)); m=(f>200)&(f<2000); slope=np.polyfit(f[m],ph[m],1)
delay=-slope[0]/(2*np.pi)
print(f'pure delay {delay*1e3:.3f} ms (relative to the fill, arbitrary)')
Hc=H*np.exp(2j*np.pi*f*delay)
np.save(f'{tag}_H.npy', np.vstack([f, H.real, H.imag]))
for fr in (15.6,31,62,125,250,500,1000,1500,2000,2500,2750,3000,3250,3500,3750,3984):
    i=np.argmin(abs(f-fr)); print(f'{f[i]:7.1f} Hz |H| {abs(H[i]):.3f} Hz/unit  phase (delay removed) {np.degrees(np.angle(Hc[i])):7.1f} deg')
