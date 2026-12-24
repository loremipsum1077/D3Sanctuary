import sys; from where import WORK
import io,contextlib,re
with contextlib.redirect_stdout(io.StringIO()): from pcd import *
mu=e.mu
sp=0x20100000; bp=sp+0xa0+12
def cs(a):
    b=bytes(mu.mem_read(a,2000)); return b[:b.find(b'\0')]
def stub(mu,a,sz,_):
    n=e.names.get(a)
    if not n: return
    esp=mu.reg_read(UC_X86_REG_ESP); A=lambda i:e.u(esp+4+4*i); n=n[1]; v=0
    if n=='strlen': v=len(cs(A(0)))
    elif n=='memset': mu.mem_write(A(0),bytes([A(1)&255])*A(2)); v=A(0)
    elif n=='memcpy': mu.mem_write(A(0),bytes(mu.mem_read(A(1),A(2)))); v=A(0)
    elif n=='strchr':
        s=cs(A(0)); i=s.find(bytes([A(1)&255])); v=A(0)+i if i>=0 else 0
    elif n=='_vsnprintf':
        va=A(3); 
        def f(m):
            global k; x=e.u(va+4*k); k+=1
            if m[0]==b'%s': return cs(x)
            if m[0]==b'%d': return str(x-(x>>31<<32)).encode()
            raise SystemExit(m[0])
        global k; k=0
        s=re.sub(rb'%[^a-z]*[a-z]',f,cs(A(2))); mu.mem_write(A(0),s+b'\0'); v=len(s); fm.add(cs(A(2)))
    else: other.add(n)
    mu.reg_write(UC_X86_REG_EAX,v)
fm=set(); other=set(); e.stub=lambda *a:None
mu.hook_add(UC_HOOK_CODE,stub,begin=0x30000000,end=0x3000efff)
def fullhash():
    mu.reg_write(UC_X86_REG_ESP,sp); mu.reg_write(UC_X86_REG_EBP,bp); mu.reg_write(UC_X86_REG_EBX,0)
    mu.emu_start(0xfe8a40,0xfe8b04,count=200_000_000); return e.u(bp-0x94)
H=fullhash()
if __name__=='__main__': print('PC hash',hex(H),fm,other)
