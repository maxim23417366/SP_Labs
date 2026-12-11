import zipfile,numpy as np,sys,re
f=sys.argv[1]; z=zipfile.ZipFile(f)
names=sorted([n for n in z.namelist() if n.startswith('logic-1-')],key=lambda s:int(s.split('-')[-1]))
out={b:[] for b in range(8)}; off=0; prev=None
for n in names:
    a=np.frombuffer(z.read(n),dtype=np.uint8)
    if prev is not None: a2=np.concatenate(([prev],a))
    else: a2=a
    x=np.bitwise_xor(a2[1:],a2[:-1]); idx=np.nonzero(x)[0]
    base=off-(0 if prev is None else 1)+ (0 if prev is not None else 0)
    for b in range(8):
        m=(x[idx]>>b)&1; sel=idx[m==1]
        newv=(a2[sel+1]>>b)&1
        out[b].append(np.stack([sel+1+off-(1 if prev is not None else 0),newv],1))
    off+=len(a); prev=a[-1]
np.savez(sys.argv[2],**{f'd{b}':np.concatenate(out[b]) for b in range(8)},total=off)
print(f,off/5e5,'s',{b:len(np.concatenate(out[b])) for b in range(8)})
