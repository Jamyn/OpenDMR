import numpy as np, json, sys
from scipy import signal
tag = sys.argv[1] if len(sys.argv) > 1 else 'step15'
FS=2_000_000
x=np.fromfile(f'{tag}.iq',dtype=np.int8).astype(np.float32); iq=(x[0::2]+1j*x[1::2])/128; iq-=iq.mean()
bb=iq*np.exp(-2j*np.pi*106.0e3*np.arange(len(iq))/FS)
y=signal.sosfiltfilt(signal.butter(6,30e3,fs=FS,output='sos'),bb)[::20]; fs=100_000
inst=np.angle(y[1:]*np.conj(y[:-1]))*fs/(2*np.pi)
inst=signal.sosfiltfilt(signal.butter(4,6000,fs=fs,output='sos'),inst)
blk=2000; p=np.abs(iq[:len(iq)//blk*blk].reshape(-1,blk)).mean(axis=1); start=np.argmax(p>0.02)*blk/FS
log=json.load(open(f'{tag}_log.json')); base=log[0][0]
k=[i for i,l in enumerate(log) if l[1]=='stairs'][0]
t1=log[k][0]-base+start+0.1; t2=log[k+1][0]-base+start-0.3
seg=inst[int(t1*fs):int(t2*fs)]
best=None
for P in np.arange(6399.0,6401.5,0.02):
    n=int(len(seg)//P)-1
    idx=(np.arange(6400)[None,:]*(P/6400)+(np.arange(n)*P)[:,None])
    fold=np.interp(idx.ravel(),np.arange(len(seg)),seg).reshape(n,6400)
    coh=np.var(fold.mean(axis=0))/np.var(fold)
    if best is None or coh>best[0]: best=(coh,P,fold.mean(axis=0),n)
coh,P,fold,n=best
q=np.load('stair_units.npy')
qi=q[(np.arange(6400)/12.5).astype(int)].astype(float)
c=[np.dot(np.roll(qi,L)-qi.mean(),fold-fold.mean()) for L in range(6400)]
L=int(np.argmax(c)); qa=np.roll(qi,L)
steps=np.where(np.diff(np.concatenate([qa,qa[:1]]))!=0)[0]+1
print(f'{n} periods, coherence {coh:.3f}, {len(steps)} steps')
rows=[]
for s0 in steps:
    s0%=6400
    a=np.mean(np.take(fold,range(s0-40,s0-5),mode='wrap')); b=np.mean(np.take(fold,range(s0+20,s0+50),mode='wrap'))
    lo=qa[(s0-1)%6400]; hi=qa[s0]
    rows.append((lo,hi,b-a,(b-a)/(hi-lo)))
for r in rows: print(f'  {r[0]:6.0f} -> {r[1]:6.0f}: jump {r[2]:8.1f} Hz  local slope {r[3]:.3f} Hz/unit')
np.save(f'{tag}_rows.npy', np.array(rows))
