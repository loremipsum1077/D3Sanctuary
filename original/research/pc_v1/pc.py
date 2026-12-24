from lib import *; from unicorn import *; from unicorn.x86_const import *
import sys
p=PC(); lo,hi=0x801000,0x801000+0xc63400
pe=p.pe
imps={}
for d in pe.DIRECTORY_ENTRY_IMPORT:
    for i in d.imports: imps[i.address - pe.OPTIONAL_HEADER.ImageBase + p.base]=(d.dll.decode(),(i.name or str(i.ordinal).encode()).decode())
class Emu:
    def __init__(s):
        s.mu=mu=Uc(UC_ARCH_X86,UC_MODE_32)
        size=(len(p.mem)+0xfff)&~0xfff
        mu.mem_map(p.base,size); mu.mem_write(p.base,bytes(p.mem))
        mu.mem_map(0x10000000,0x4000000); mu.mem_map(0x20000000,0x200000); mu.mem_map(0,0x10000)
        mu.mem_map(0x30000000,0x10000)
        # import stubs
        s.names={}
        for k,(a,n) in enumerate(imps.items()):
            st=0x30000000+16*k; s.names[st]=n; mu.mem_write(st,b'\xc3'); mu.mem_write(a,struct.pack('<I',st))
        mu.mem_write(0x3000f000,b'\xf4')
        mu.hook_add(UC_HOOK_CODE,s.stub,begin=0x30000000,end=0x3000efff)
        s.heap=0x10000000; s.calls=[]
        s.patch={}
    def stub(s,mu,a,sz,_):
        n=s.names.get(a); s.calls.append(n)
        esp=mu.reg_read(UC_X86_REG_ESP)
        if n and n[1] in('malloc','operator new'):
            pass
        mu.reg_write(UC_X86_REG_EAX,0)
    def call(s,f,args=(),ecx=0,limit=2_000_000):
        mu=s.mu; esp=0x20100000
        mu.mem_write(esp,struct.pack('<I',0x3000f000)+b''.join(struct.pack('<I',x&0xffffffff) for x in args))
        mu.reg_write(UC_X86_REG_ESP,esp); mu.reg_write(UC_X86_REG_EBP,0); mu.reg_write(UC_X86_REG_ECX,ecx)
        mu.emu_start(f,0x3000f000,count=limit)
        if mu.reg_read(UC_X86_REG_EIP)!=0x3000f000: raise RuntimeError('limit')
        return mu.reg_read(UC_X86_REG_EAX)
    def u(s,a): return struct.unpack('<I',s.mu.mem_read(a,4))[0]
    def i(s,a): return struct.unpack('<i',s.mu.mem_read(a,4))[0]
    def text(s,a):
        if not a: return None
        b=bytes(s.mu.mem_read(a,120)); return b[:b.find(b'\0')].decode('latin1')
def tables():
    r=[];o=0xc65000
    while o<0xed4000+0x27800:
        n=0
        while lo<=struct.unpack_from('<I',p.mem,o+4*n)[0]<hi: n+=1
        if n>200: r.append((p.base+o,n))
        o+=4*max(n,1)
    return r
if __name__=='__main__':
    print([(hex(a),n) for a,n in tables()])
