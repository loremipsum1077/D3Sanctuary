from ps3d import *; import pickle
init('fwd')
def account_types():
    # this file's initialiser needs an allocator, and a name lookup the types do not use
    room=[0xD0700000]
    def skip(): cpu.r[3]=0; cpu.pc=cpu.lr
    def new(): n=cpu.r[3]&0xffffffff; cpu.r[3]=room[0]; room[0]+=(n+15)&~15; cpu.pc=cpu.lr
    old=dict(cpu.cache); cpu.cache.update({0x8cffe8:(skip,0),0x8e6544:(new,0)})
    for i in range(1,0xccc//4):
        x=mem.load(0xe70000+4*i,4)
        if x and x!=0xffffffff and mem.load(x,4)==0x4fb760: call(x,limit=400000)
    cpu.cache.clear(); cpu.cache.update(old)
account_types()
S=0xD0200000
def look(n):
    for i in range(4): mem.store(S+4*i,4,0)
    call(0,(n,S,S+4,S+8),entry=0x4e7548); return r32(S),r32(S+4),txt(r32(S+8)) if r32(S+8) else None
if __name__=='__main__':
    m=look(100); dd=m[0]; F=r32(dd+0xc)
    for k in range(4): print([hex(r32(F+4*i)) for i in range(k*20,k*20+20)])
    # run bit counts + hash loop
    def setup(): pass
    mem.store(0xD0100000+0x150,8,STOP)
    cpu.r[:]=[0]*32; cpu.cr[:]=[0]*8; cpu.r[1]=0xD0100000; cpu.r[2]=TOC; cpu.r[13]=0xD0308000
    ok=cpu.run(0x4f73d8,0x4f74cc,80_000_000,low=0x10200,high=0xc9e8e0,outside=ext)
    print('PS3 hash',ok,hex(r32(0xD0100070)))
    print([hex(r32(F+4*i)) for i in range(20)])
