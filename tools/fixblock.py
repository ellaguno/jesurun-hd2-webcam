# Repara páginas que el driver devolvió crudas: busca su semilla y las desaleatoriza.
import sys, numpy as np
sys.path.insert(0, sys.argv[1]); import seedfind as sf
d=bytearray(open(sys.argv[2],'rb').read()); P=8192
p0,p1=int(sys.argv[4]),int(sys.argv[5])
def zr(b): return b.count(0)/len(b)
for p in range(p0,p1):
    pg=bytes(d[p*P:(p+1)*P])
    bad=[c for c in range(8) if zr(pg[c*1024:(c+1)*1024])<0.05 and pg[c*1024:(c+1)*1024].count(255)<900]
    if not bad: continue
    # semilla a partir del fragmento malo con más estructura posible
    best=max((sf.best(pg[c*1024:(c+1)*1024],1)[0] for c in bad[:2]), key=lambda x:x[1])
    k=best[2]
    m=(sf.seq[(k+sf.idx8)%sf.N]&0xff).astype(np.uint8).tobytes()
    for c in bad:
        o=p*P+c*1024; d[o:o+1024]=bytes(a^b for a,b in zip(d[o:o+1024],m))
    print("pag",p,"malos",bad,"semilla",best[0],"ceros",best[1])
open(sys.argv[3],'wb').write(d)
