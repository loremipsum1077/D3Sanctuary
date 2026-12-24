"""Read files from the PC game's MPQ archives (unpatched files only)."""
import struct,zlib,bz2,sys
CT=[0]*0x500; s=0x100001
for i in range(256):
    j=i
    for _ in range(5):
        s=(s*125+3)%0x2AAAAB; a=(s&0xffff)<<16; s=(s*125+3)%0x2AAAAB; CT[j]=a|(s&0xffff); j+=256
def H(st,t):
    a,b=0x7FED7FED,0xEEEEEEEE
    for c in st.upper().replace('/','\\').encode(): 
        a=(CT[(t<<8)+c]^(a+b))&0xffffffff; b=(c+a+b+(b<<5)+3)&0xffffffff
    return a
def dec(d,k):
    n=len(d)//4; w=list(struct.unpack('<%dI'%n,d[:n*4])); b=0xEEEEEEEE
    for i in range(n):
        b=(b+CT[0x400+(k&255)])&0xffffffff; v=w[i]^((k+b)&0xffffffff); w[i]=v
        k=((((~k&0xffffffff)<<21)+0x11111111)&0xffffffff)|(k>>11); b=(v+b+(b<<5)+3)&0xffffffff
    return struct.pack('<%dI'%n,*w)+d[n*4:]
def unc(d):
    t=d[0]; d=d[1:]
    if t==2: return zlib.decompress(d)
    if t==0x10: return bz2.decompress(d)
    raise ValueError('comp %x'%t)
class MPQ:
    def __init__(s,p):
        s.f=open(p,'rb'); h=s.f.read(208); s.ver=struct.unpack_from('<H',h,12)[0]; s.ss=512<<struct.unpack_from('<H',h,14)[0]
        ho,bo,hn,bn=struct.unpack_from('<4I',h,16); hc=hn*16; bc=bn*16
        if s.ver>=3: hc,bc=struct.unpack_from('<QQ',h,0x44)
        s.dbg=(hn,bn,hc,bc)
        s.hash=s.tab(ho,hc,hn*16,H('(hash table)',3)); s.block=s.tab(bo,bc,bn*16,H('(block table)',3)); s.hn=hn; s.bn=bn
    def tab(s,o,c,n,k):
        s.f.seek(o); d=dec(s.f.read(c),k)
        return unc(d) if c<n else d
    def entry(s,name):
        i=H(name,0)%s.hn; a,b=H(name,1),H(name,2)
        for j in range(s.hn):
            x=struct.unpack_from('<IIHHI',s.hash,((i+j)%s.hn)*16)
            if x[4]==0xffffffff: return None
            if x[0]==a and x[1]==b: return struct.unpack_from('<4I',s.block,x[4]*16)
    def read(s,name):
        e=s.entry(name)
        if not e: return None
        o,c,n,fl=e; s.f.seek(o); hdr=b''
        if fl&0x100000: # patch file: TPatchInfo
            hl,_,n=struct.unpack('<III',s.f.read(12)); s.f.seek(o+hl); o+=hl; c-=hl
        d=s.f.read(c)
        key=None
        if fl&0x10000:
            key=H(name.replace('/','\\').split('\\')[-1],3)
            if fl&0x20000: key=((key+e[0])^e[2])&0xffffffff
        if fl&0x1000000: r=dec(d[:c],key) if key is not None else d; return r if c>=n else unc(r)
        if not fl&0x200: return d[:n]
        ns=(n+s.ss-1)//s.ss; m=ns+1+(1 if fl&0x4000000 else 0); t=d[:m*4]
        if key is not None: t=dec(t,key-1&0xffffffff)
        t=struct.unpack('<%dI'%m,t); out=[]
        for i in range(ns):
            q=d[t[i]:t[i+1]]; 
            if key is not None: q=dec(q,key+i&0xffffffff)
            w=min(s.ss,n-i*s.ss); out.append(unc(q) if len(q)<w else q)
        return b''.join(out)
