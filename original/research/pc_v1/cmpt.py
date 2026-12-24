from where import WORK
import pickle,difflib
from collections import Counter
A,At=pickle.load(open(WORK+'pc.pkl','rb')); B,Bt=pickle.load(open(WORK+'ps3.pkl','rb'))
def sig(t,d,seen=()):
    n,fs=t[d]
    return (n,tuple((sig(t,w[1],seen+(d,)) if w[1] not in seen else 'rec', t[w[7]][0] if t.get(w[7]) and t[w[7]][0]!='DT_NULL' and w[7] not in seen and not t[w[7]][1] else (sig(t,w[7],seen+(d,)) if w[7] and w[7] not in seen else None), tuple(w[3:7]),tuple(w[8:35])) for w in fs))
print([ [hex(x) for x in w] for w in At[A[60][0]][1]][:3])
a=[At[A[n][0]][0] for n in sorted(A)]; b=[Bt[B[n][0]][0] for n in sorted(B)]
print(Counter(a).most_common(3))
sa={}; sb={}
for d in At: sa.setdefault(At[d][0],[]).append(d)
for d in Bt: sb.setdefault(Bt[d][0],[]).append(d)
com=[n for n in sa if n in sb]
print('types pc',len(sa),'ps3',len(sb),'common',len(com), 'dupnames',[n for n in sa if len(sa[n])>1][:5])
print('pc only',[n for n in sa if n not in sb]); print('ps3 only',[n for n in sb if n not in sa])
print('-----')
def short(t,w): return (t[w[1]][0], t[w[7]][0] if t.get(w[7]) else None, tuple(w[3:7]), tuple(w[8:23]))
def fields(t,d): return [short(t,w) for w in t[d][1]]
same=[];diff=[]
for n in com:
    x=fields(At,sa[n][0]); y=fields(Bt,sb[n][0])
    (same if x==y else diff).append(n)
print('same fields',len(same),'diff',len(diff))
c=Counter()
for n in diff:
    x=fields(At,sa[n][0]); y=fields(Bt,sb[n][0])
    xs=[f[0] for f in x]; ys=[f[0] for f in y]
    if xs!=ys: print('LAYOUT',n,len(xs),len(ys)); continue
    for i,(p,q) in enumerate(zip(x,y)):
        if p!=q:
            for k in range(4):
                if p[k]!=q[k]:
                    if k<2: c[(k,p[k],q[k])]+=1
                    else:
                        for j,(u,v) in enumerate(zip(p[k],q[k])):
                            if u!=v: c[('w',j+(3 if k==2 else 8),hex(u) if j!=99 else 0,hex(v))]+=1
print(c.most_common(40))
for n in ('PlayerActorSetInitialMessage',''):
    if n in sb: print(n,sb[n],[ [hex(q) for q in w[:12]] for w in Bt[sb[n][0]][1]][:3])
