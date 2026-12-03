# Lector tolerante de script.bin: imprime secciones pedidas aunque haya corrupción en otras.
import sys,struct
d=open(sys.argv[1],'rb').read()
n=struct.unpack_from('<I',d,0)[0]
secs={}
for i in range(n):
    o=16+i*40; secs[d[o:o+32].split(b'\0')[0].decode(errors='replace')]=struct.unpack_from('<II',d,o+32)
def dec(x,t,w):
    if w==0: return ""
    if t==1: return str(struct.unpack_from('<I',x)[0])
    if t==2: return '"%s"'%x.split(b'\0')[0].decode(errors='replace')
    if t==4 and len(x)>=24:
        g=struct.unpack_from('<6i',x); f=lambda v:"default" if v==-1 else str(v)
        return "port:P%s%02d<%s><%s><%s><%s>"%(chr(64+g[0]) if 0<g[0]<27 else '?',g[1],f(g[2]),f(g[3]),f(g[4]),f(g[5]))
    if t==5: return "(gpio vacío)"
    return "tipo%d/%d"%(t,w)
for want in sys.argv[2:]:
    if want not in secs: print("no está",want); continue
    cnt,off=secs[want]; print("[%s]"%want)
    for j in range(cnt):
        e=off*4+j*40; k=d[e:e+32].split(b'\0')[0].decode(errors='replace')
        voff,pat=struct.unpack_from('<II',d,e+32); t,w=pat>>16,pat&0xffff
        print("%-18s = %s"%(k,dec(d[voff*4:voff*4+w*4],t,w)))
