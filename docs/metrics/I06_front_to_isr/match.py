import numpy as np,re,sys
npz,uart=sys.argv[1],sys.argv[2]; F=5e5
d=np.load(npz)
def ed(b,v): e=d[f'd{b}']; return e[e[:,1]==v,0]/F
react=ed(0,1); b1=ed(1,0); pir=ed(7,1); cam_on=ed(4,1); cam_off=ed(4,0)
# analyzer events: first trigger edge after previous react
trig=sorted([(t,'b1') for t in b1]+[(t,'pir') for t in pir])
A=[];prev=-1;ti=0
for r in react:
    cand=[x for x in trig if prev<x[0]<r]
    if cand: A.append((r,cand[0][1],(r-cand[0][0])*1e3,cand[0][0]))
    prev=r
# uart pairs
ev=[(int(m[1])/1e6,m[2]) for m in re.finditer(r'EVT t_us=(\d+) name=(\w+)',open(uart,errors='replace').read())]
U=[];p={}
for t,n in ev:
    if n in('btn_b1_press','pir_trig'): p[n]=t
    if n=='btn_b1_handled' and 'btn_b1_press' in p: U.append((t,'b1',(t-p.pop('btn_b1_press'))*1e3))
    if n=='pir_handled' and 'pir_trig' in p: U.append((t,'pir',(t-p.pop('pir_trig'))*1e3))
ut=np.array([u[0] for u in U])
best=None
for a in A[:10]:
    for u in U:
        if u[1]!=a[1]: continue
        off=u[0]-a[0]; k=sum(1 for x in A if np.min(np.abs(ut-(x[0]+off)))<0.01)
        if best is None or k>best[0]: best=(k,off)
k,off=best
# refine drift linear
res={'b1':[],'pir':[]}
for x in A:
    i=np.argmin(np.abs(ut-(x[0]+off)))
    if abs(ut[i]-(x[0]+off))<0.01 and U[i][1]==x[1]:
        incap=any(a<=x[3]<=b for a,b in zip(cam_on,cam_off))
        res[x[1]].append((x[2]-U[i][2],x[2],U[i][2],incap,x[3]))
print(npz,'analyzer events',len(A),'uart pairs',len(U),'matched',k)
for typ,r in res.items():
    f=np.array([q[0] for q in r])*1e3  # us
    ic=np.array([q[0] for q in r if q[3]])*1e3; nc=np.array([q[0] for q in r if not q[3]])*1e3
    print(f' {typ}: n={len(f)} front->ISR us min {f.min():.1f} median {np.median(f):.1f} p95 {np.percentile(f,95):.1f} max {f.max():.1f}')
    if len(ic): print(f'    during capture n={len(ic)} median {np.median(ic):.1f} max {ic.max():.1f}')
    if len(nc): print(f'    outside capture n={len(nc)} median {np.median(nc):.1f} max {nc.max():.1f}')
    neg=[q for q in r if q[0]*1e3< -5]; 
    if neg: print('    NEG',[(round(q[0]*1e3,1),round(q[4],3)) for q in neg[:5]])
    top=sorted(r,key=lambda q:-q[0])[:3]; print('    top',[(round(q[0]*1e3,1),round(q[4],3),q[3]) for q in top])
for typ,r in res.items():
    f=np.array([q[0] for q in r])*1e3
    print(typ,'>100us',int((f>100).sum()),'of',len(f),'; >1000us',int((f>1000).sum()), '; |x|<=20us',int((np.abs(f)<=20).sum()))
