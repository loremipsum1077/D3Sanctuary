import sys; from where import WORK
from pc import *; import zlib,pickle
e=Emu(); ok=bad=0; errs={}
for start,end in ((0x1465e08,0x1469af8),):
    a=start
    while a<end:
        f=p.u(a); a+=4
        if not(lo<=f<hi): continue
        try: e.call(f,limit=400000); ok+=1
        except Exception as x: bad+=1; errs[str(x)]=errs.get(str(x),0)+1
print(ok,bad,errs)
def lookup(n):
    o=0x20001000; e.mu.mem_write(o,bytes(16))
    try: e.call(0xfe9520,(n,o,o+4,o+8))
    except Exception as x: return ('err',str(x))
    return e.u(o),e.u(o+4),e.text(e.u(o+8)) if e.u(o+8) else None
ms={}
for n in range(1,0x175):
    r=lookup(n)
    if r[0]=="err": continue
    if r[0]: ms[n]=r
print(len(ms)); 
for n in (1,2,3,15,100): print(n,[ms.get(n)], ms.get(n) and e.text(e.u(ms[n][0]+4)))
d=ms[100][0]; print([hex(e.u(d+4*i)) for i in range(11)])
f=e.u(d+0xc)
print([hex(e.u(f+4*i)) for i in range(80)])
f=e.u(ms[100][0]+0xc)
for k in range(3): print([hex(e.u(f+4*i)) for i in range(k*35,k*35+35)])
