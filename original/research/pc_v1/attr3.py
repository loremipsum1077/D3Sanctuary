import sys; from where import WORK
from lib import *; from ps3 import u as pu, text as pt
import pickle
p=PC(); code=bytes(p.mem[0x1000:0xc64400]); A={}
i=-1
while (i:=code.find(b'\xc7\x05',i+1))>=0:
    d,v=struct.unpack_from('<II',code,i+2)
    if 0x16e4c14<=d<0x16e4c14+40*1200 and (d-0x16e4c14)%40==0:
        t=p.text(v)
        if t: A[(d-0x16e4c14)//40]=t
A[0]='Axe_Bad_Data'
B={i:pt(pu(0xE9AB90+40*i)) for i in range(909)}
print(len(A),max(A),[i for i in range(max(A)+1) if i not in A][:20])
sa,sb=set(A.values()),set(B.values())
print('shared',len(sa&sb),'PC only',sorted(sa-sb)); print('PS3 only',sorted(sb-sa))
print('same id',sum(B.get(i)==v for i,v in A.items()))
