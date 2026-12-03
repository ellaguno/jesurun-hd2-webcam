# Encuentra la semilla del randomizador (15 bits) que mejor desaleatoriza un fragmento crudo.
import sys, numpy as np
def step1(st): return ((st>>1)|(((st^(st>>1))&1)<<14))&0x7fff
# secuencia completa del LFSR
N=32767; seq=np.zeros(N,dtype=np.uint16); st=1
pos={}
for i in range(N): seq[i]=st; pos[st]=i; st=step1(st)
idx8=(np.arange(1024)*8)
def best(chunk, top=3):
    c=np.frombuffer(chunk,dtype=np.uint8)
    scores=np.empty(N,dtype=np.int32)
    for k0 in range(0,N,2048):
        ks=np.arange(k0,min(N,k0+2048))
        m=(seq[(ks[:,None]+idx8[None,:])%N]&0xff).astype(np.uint8)
        scores[ks]=((m^c[None,:])==0).sum(1)
    o=np.argsort(-scores)[:top]
    return [(hex(int(seq[k])),int(scores[k]),int(k)) for k in o]
if __name__=="__main__":
    data=open(sys.argv[1],'rb').read(); off=int(sys.argv[2])
    print(best(data[off:off+1024]))
