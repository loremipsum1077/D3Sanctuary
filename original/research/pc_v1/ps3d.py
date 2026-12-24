import sys,time; from where import WORK
from ps3 import *
import ppu
def fill(n):
    return rd(n<<12,4096) if any(v<=(n<<12)+4095 and (n<<12)<v+m for v,o,f,m,_ in segs) else bytes(4096)
def fill2(n):
    a=n<<12; out=bytearray(4096)
    for v,o,f,m,_ in segs:
        if f and v<a+4096 and a<v+f:
            s=max(a,v); e=min(a+4096,v+f); out[s-a:e-a]=d[o+s-v:o+e-v]
    return bytes(out)
class G(ppu.Memory):
    def write(self,a,data):
        if not (0xe70000<=a<0x103d000 or 0xD0000000<=a<0xD1000000): raise ppu.Fault('wild write',a)
        ppu.Memory.write(self,a,data)
    def store(self,a,size,v): self.write(a,(v&(1<<8*size)-1).to_bytes(size,'big'))
mem=G(fill2); mem.track=False
cpu=ppu.Cpu(mem)
STOP=0x4
stats={'ok':0,'bad':{}}
def call(opd,args=(),limit=3_000_000,entry=None,stop=STOP,setup=None):
    cpu.r[:]=[0]*32; cpu.cr[:]=[0]*8
    cpu.r[1]=0xD0100000; cpu.r[13]=0xD0308000
    f=entry or mem.load(opd,4); cpu.r[2]=mem.load(opd+4,4) if opd else TOC
    for i,x in enumerate(args): cpu.r[3+i]=x
    if setup: setup()
    cpu.lr=STOP
    if not cpu.run(f,stop,limit,low=0x10200,high=0xc9e8e0,outside=ext): raise RuntimeError('limit')
    return cpu.r[3]
heap=[0xD0400000]
def ext(c):
    c.r[3]=0; c.pc=c.lr
TOC=mem.load(mem.load(0xe70004,4)+4,4)
def init(order):
    n=0xccc//4; L=[mem.load(0xe70000+4*i,4) for i in range(1,n)]
    L=[x for x in L if x and x!=0xffffffff]
    if order=='rev': L=L[::-1]
    for x in L:
        try: call(x,limit=400000); stats['ok']+=1
        except Exception as e: k=type(e).__name__+' '+str(e)[:60]; stats['bad'].setdefault(k,[]).append(hex(mem.load(x,4)))
r32=lambda a: mem.load(a,4)
def txt(a):
    b=mem.read(a,120); return b[:b.find(b'\0')].decode('latin1')
