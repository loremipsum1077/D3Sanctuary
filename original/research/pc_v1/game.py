# attribute codecs ready on both sides
import sys; sys.argv=sys.argv[:1]+sys.argv[1:]
from wire import *
import io,contextlib
with contextlib.redirect_stdout(io.StringIO()): from attr3 import A as PA,B as PB
from unicorn.x86_const import *
from unicorn import UC_HOOK_CODE
heap=[0x12000000]
def new(mu,a,sz,_):
    esp=mu.reg_read(UC_X86_REG_ESP); n=e.u(esp+4); r=heap[0]; heap[0]+=(n+15)&~15
    mu.reg_write(UC_X86_REG_EAX,r); mu.reg_write(UC_X86_REG_ESP,esp+4); mu.reg_write(UC_X86_REG_EIP,e.u(esp))
h=e.mu.hook_add(UC_HOOK_CODE,new,begin=0x1046e60,end=0x1046e60)
e.call(0x1425f10,limit=20_000_000)
ph=[0xD0800000]
def pnew(size=lambda:cpu.r[3]):
    n=size()&0xffffffff; cpu.r[3]=ph[0]; ph[0]+=(n+15)&~15; cpu.pc=cpu.lr
cpu.cache[0x8e6544]=(pnew,0)
bad=[int(x,16) for v in q.stats['bad'].values() for x in v]
def ps3attr():
    # static initialisers that failed before for lack of an allocator
    n=0xccc//4; L=[mem.load(0xe70000+4*i,4) for i in range(1,n)]
    badset=set(bad)
    for x in L:
        if x and x!=0xffffffff and mem.load(x,4) in badset:
            f=mem.load(x,4)
            if not 0x44d000<=f<0x470000: continue
            try: q.call(x,limit=6_000_000)
            except Exception as z: print('init',hex(f),str(z)[:60])
            if q.r32(0xE9AB94+40*5): return f
