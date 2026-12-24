from where import WORK
from game import *
import pickle
from convert import CONVERT
assert ps3attr()
num=pickle.load(open(WORK+'nummap.pkl','rb'))
inv={v:k for k,v in PA.items()}
NAMES=c2.B; PCT=c2.At
puts=[]; P=0x8e6ec0; st=cpu.decode(P,mem.load(P,4)); pad=[]
def put():
    # text starts on a whole byte; the filler before it is added again by pack()
    if pad: pad.clear()
    else: puts.append((cpu.r[4]&0xffffffff,cpu.r[5]&0xffffffff))
    st()
cpu.cache[P]=(put,0)
T=0x8e7220; tst=cpu.decode(T,mem.load(T,4))
def puttext():
    pad.append(1); puts.append((bytes(mem.read(cpu.r[4],cpu.r[5])),TEXT)); tst()
TEXT='text'; cpu.cache[T]=(puttext,0)
feed=None; seq=[]; err=[]
def ret(mu,esp,n): mu.reg_write(UC_X86_REG_EAX,0); mu.reg_write(UC_X86_REG_ESP,esp+4+4*n); mu.reg_write(UC_X86_REG_EIP,e.u(esp))
def get(mu,a,sz,_):
    if feed is None: return
    esp=mu.reg_read(UC_X86_REG_ESP); c=mu.reg_read(UC_X86_REG_ECX); boolean=a==0x1079500
    bits=1 if boolean else e.u(esp+8)
    if not bits: v=0
    elif feed:
        v,w=feed.pop(0)
        if w!=bits: diff.append((len(seq),w,bits))
        if w==TEXT: err.append('unexpected text'); v=0
        if v>>bits: err.append(f'value {v} needs more than {bits} bits')
    else: v=0; err.append('PC wants more fields')
    seq.append((v,bits)); mu.mem_write(e.u(esp+4),struct.pack('<I',v)); mu.mem_write(c+12,struct.pack('<I',e.u(c+12)+bits)); ret(mu,esp,1 if boolean else 2)
def gettext(mu,a,sz,_):
    if feed is None: return
    esp=mu.reg_read(UC_X86_REG_ESP); c=mu.reg_read(UC_X86_REG_ECX); n=e.u(esp+8)
    v,w=feed.pop(0) if feed else (b'',TEXT)
    if w!=TEXT or len(v)!=n: err.append(f'PC wants {n} bytes of text'); v=bytes(n)
    seq.append((v,TEXT)); mu.mem_write(e.u(esp+4),v+b'\0'); ret(mu,esp,2)
e.mu.hook_add(UC_HOOK_CODE,gettext,begin=0x1079060,end=0x1079060)
diff=[]
for a in (0x10792e0,0x1079500): e.mu.hook_add(UC_HOOK_CODE,get,begin=a,end=a)
def pack(ps,pc):
    b=bytearray(0x10000); u=0
    for x,n in ps:
        if n==TEXT: u=(u+7)&~7; b[u>>3:(u>>3)+len(x)]=x; u+=8*len(x); continue
        while n:
            p=u&7; k=min(8-p,n); n-=k; v=(x>>n)&((1<<k)-1); b[u>>3]|=v<<(p if pc else 8-p-k); u+=k
    return u,bytes(b[:(u+7)//8])
def ps3enc(raw):
    m,c,o=0xD0210000,0xD0208000,0xD0230000
    mem.write(m,raw+bytes(64)); mem.write(o,bytes(0xffff)); mem.write(c,struct.pack('>4I',0,o,0xffff*8,0)); puts.clear(); pad.clear()
    r=q.call(0,(m,c),entry=0x4eb6f0,limit=20_000_000); u=q.r32(c+12); return r,u,bytes(mem.read(o,(u+7)//8))
e.mu.mem_map(0x24000000,0x100000)
def pcdec(n,data,size):
    m,c,b=0x24000000,0x24080000,0x24090000
    e.mu.mem_write(m,bytes(0x20000)); e.mu.mem_write(b,data+bytes(64)); e.mu.mem_write(c,struct.pack('<4I',0x146a450,b,len(data)*8 if feed is None else 1<<20,0))
    r=e.call(0xfeb070,(n,m,size,c),limit=50_000_000); return r,e.u(c+12),bytes(e.mu.mem_read(m,size))
def translate(raw):
    """-> (status, pc bytes, detail)"""
    global feed
    n=struct.unpack_from('>I',raw,4)[0]
    if n not in num: return 'no PC message',None,''
    if len(raw)>12 and c2.Bt[c2.B[n][0]][0]=='GenericBlobMessage':
        # a byte count, then that many bytes; the same on both sides
        k=struct.unpack_from('>I',raw,8)[0]; pn=num[n]
        if len(raw)!=12+k: return 'odd blob size',None,f'{len(raw)} {k}'
        u,b=pack([(pn,9),(k,32),(raw[12:],TEXT)],1); r,u2,s=pcdec(pn,b,12+k)
        good=not r and u2==u and s[12:]==raw[12:]
        return ('ok' if good else 'PC rejects'),b,s if good else f'r={r} {u2}/{u}'
    lost=[]
    if n==74:
        # leave out attributes the PC does not have
        k=struct.unpack_from('>I',raw,12)[0]; rows=[raw[16+16*i:32+16*i] for i in range(k)]
        name=lambda x: PB[struct.unpack_from('>I',x,8)[0]]
        keep=[x for x in rows if name(x) in inv]; lost=[name(x) for x in rows if name(x) not in inv]
        if lost and keep: raw=raw[:12]+struct.pack('>I',len(keep))+b''.join(keep)+raw[16+16*len(keep):]
    r,u,b=ps3enc(raw)
    if not r: return 'PS3 encode failed',None,''
    if pack(puts,0)!=(u,b): return 'not captured',None,''
    ps=list(puts); pn=num[n]
    if ps[0]!=(n,9): return 'header?',None,str(ps[0])
    ps=[(pn,9)]+(CONVERT[n](ps[2:],raw) if n in CONVERT else ps[2:])
    if n in (73,74):
        cnt=1 if n==73 else struct.unpack_from('>I',raw,12)[0]; miss=[]; k=0
        for i,(v,w) in enumerate(ps):
            if k<cnt and w==10 and i>1:
                nm=PB[v]; k+=1
                if nm not in inv: miss.append(nm); continue
                ps[i]=(inv[nm],10)
        if miss: return 'PS3-only attribute',None,','.join(miss)
    feed=list(ps); seq.clear(); err.clear(); diff.clear()
    size=c2.A[pn][1]
    try: r,_,_=pcdec(pn,b'',size); left=len(feed)
    finally: feed=None
    if err or left or r: return 'layout differs',None,f'{err[:2]} left={left} r={r} widths={diff[:4]}'
    u2,b2=pack(seq,1); r,u3,s=pcdec(pn,b2,size)
    if r or u3!=u2: return 'PC rejects',b2,f'r={r} {u3}/{u2}'
    return ('ok, converted' if n in CONVERT or lost else 'ok, resized' if diff else 'ok'),b2,s
if __name__=='__main__':
    for nm in ('Hitpoints_Cur','Level','Attribute_Timer'):
        i=[k for k,v in PB.items() if v==nm][0]
        x=struct.pack('>HHIiIIII',28,0,73,5,0,0xffffffff,i,struct.unpack('>I',struct.pack('>f',40.0))[0] if 'Hit' in nm else 3); t=translate(x); print(nm,i,inv[nm],t[0],t[1],t[2])
    print(translate(struct.pack('>HHI',12,0,144)+struct.pack('>I',500)), num[144])
    print(translate(struct.pack('>HHIII',16,0,57,500,7)[:12]))
