import sys,io,contextlib,random,struct,pickle; from where import WORK
with contextlib.redirect_stdout(io.StringIO()):
    import pch; import ps3x; import ps3d as q; import cmp2 as c2
e=pch.e; cpu=q.cpu; mem=q.mem
cpu.r[:]=[0]*32; cpu.cr[:]=[0]*8; cpu.r[1]=0xD0100000; cpu.r[2]=q.TOC; cpu.r[13]=0xD0308000
assert cpu.run(0x4f73d8,0x4f74cc,80_000_000,low=0x10200,high=0xc9e8e0,outside=q.ext)
N=2048
def pc(n,sz,raw):
    m,c,b,o=0x20010000,0x20008000,0x20020000,0x20030000
    e.mu.mem_write(m,bytes(sz+64)); e.mu.mem_write(b,raw); e.mu.mem_write(o,bytes(N+64))
    e.mu.mem_write(c,struct.pack('<4I',0x146a450,b,N*8,0))
    r=e.call(0xfeb070,(n,m,sz,c)); used=e.u(c+12); s=bytes(e.mu.mem_read(m,sz))
    e.mu.mem_write(m+4,struct.pack('<I',n))
    e.mu.mem_write(c,struct.pack('<4I',0x146a450,o,N*8,0))
    r2=e.call(0xfeaef0,(m,c)); u2=e.u(c+12)
    return r,used,s,r2,u2,bytes(e.mu.mem_read(o,(u2+7)//8))
def ps(n,sz,raw):
    m,c,b,o=0xD0210000,0xD0208000,0xD0220000,0xD0230000
    mem.write(m,bytes(sz+64)); mem.write(b,raw); mem.write(o,bytes(N+64))
    mem.write(c,struct.pack('>4I',0,b,N*8,0))
    r=q.call(0,(n,m,sz,c),entry=0x4eb8a8); used=q.r32(c+12); s=bytes(mem.read(m,sz))
    mem.write(m+4,struct.pack('>I',n))
    mem.write(c,struct.pack('>4I',0,o,N*8,0))
    r2=q.call(0,(m,c),entry=0x4eb6f0); u2=q.r32(c+12)
    return r,used,s,r2,u2,bytes(mem.read(o,(u2+7)//8))
if __name__=='__main__':
    A,At=c2.A,c2.At; B,Bt=c2.B,c2.Bt
    pn={};bn={}
    for n in A: pn.setdefault(At[A[n][0]][0],n)
    for n in B: bn.setdefault(Bt[B[n][0]][0],n)
    res={}
    for t in sorted(set(pn)&set(bn)):
        if len(sys.argv)>1 and t not in sys.argv[1:]: continue
        k='exact' if t in c2.exact else 'bounds' if t in c2.b else 'layout'
        random.seed(t); raw=bytes(random.randrange(256) for _ in range(N))
        try: x=pc(pn[t],A[pn[t]][1],raw)
        except Exception as z: x=('PCERR '+str(z)[:50],)
        try: y=ps(bn[t],B[bn[t]][1],raw)
        except Exception as z: y=('PS3ERR '+str(z)[:50],)
        if len(x)==1 or len(y)==1: v='err '+str(x[0])+' | '+str(y[0])
        elif x[1]==y[1] and x[4:]==y[4:] and x[0]==y[0] and x[3]==y[3]: v='same' if x[4] else 'same-empty'
        else: v='diff'
        res.setdefault((k,v),[]).append(t)
        if len(sys.argv)>1: print(t,x,y)
    for k in sorted(res): print(k,len(res[k]),res[k][:6])
