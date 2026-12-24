import sys,pickle; from where import WORK
side=sys.argv[1]
if side=='pc':
    from pch import *
    R=e.u; T=e.text; look=lambda n:lookup(n)
    known={d for n in range(1,0x175) for d in [lookup(n)[0]] if isinstance(d,int) and d}
else:
    import ps3x; from ps3d import *
    R=r32; T=txt; look=ps3x.look
    cpu.r[:]=[0]*32; cpu.cr[:]=[0]*8; cpu.r[1]=0xD0100000; cpu.r[2]=TOC; cpu.r[13]=0xD0308000
    assert cpu.run(0x4f73d8,0x4f74cc,80_000_000,low=0x10200,high=0xc9e8e0,outside=ext); print(hex(r32(0xD0100070)))
types={}
def nm(d): return T(R(d+4)) if d else None
def walk(d):
    if d in types or not d: return
    types[d]=None; F=R(d+0xc); fs=[]
    if F:
        for i in range(400):
            w=[R(F+140*i+4*k) for k in range(35)]
            if not w[0]: break   # null
            fs.append(w)
            if nm(w[1])=='DT_NULL': break
        else: raise Exception(nm(d))
    types[d]=(nm(d),fs)
    for w in fs: walk(w[1]); walk(w[7])
ms={}
for n in range(1,0x180):
    r=look(n)
    if isinstance(r[0],int) and r[0] and (side=='pc' or r[2]): ms[n]=r; walk(r[0])
pickle.dump((ms,types),open(WORK+side+'.pkl','wb')); print(side,len(ms),len(types))
