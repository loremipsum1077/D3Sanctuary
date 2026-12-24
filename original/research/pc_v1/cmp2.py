import io,contextlib
with contextlib.redirect_stdout(io.StringIO()): from cmpt import *
sw=lambda v:((v>>16)|(v<<16))&0xffffffff
def fl(t,d,be):
    o=[]
    for w in t[d][1]:
        w11=sw(w[11]) if be else w[11]
        o.append((t[w[1]][0], t[w[7]][0] if t.get(w[7]) else None, w[4],w[5],w[6],w[8],w[9],w[10],w11)+tuple(w[12:19]))
    return o
N=['type','sub','min','max','flags','w8','w9','w10','bits','w12','w13','w14','w15','w16','w17','w18']
exact=[];b=[];lay=[]
D={}
for n in com:
    x=fl(At,sa[n][0],0); y=fl(Bt,sb[n][0],1)
    if x==y: exact.append(n); continue
    if [(p[0],p[1]) for p in x]!=[(p[0],p[1]) for p in y]: lay.append(n); D[n]=(x,y); continue
    df=[(i,N[k],p[k],q[k]) for i,(p,q) in enumerate(zip(x,y)) for k in range(16) if p[k]!=q[k]]
    b.append(n); D[n]=df
print('exact',len(exact),'bounds only',len(b),'layout',len(lay))
if __name__=='__main__':
    for n in b: print(n,D[n][:5])
    for n in lay:
        x,y=D[n]; print('LAYOUT',n); print('  PC ',[(p[0][3:],p[1][3:] if p[1]!='DT_NULL' else '',p[8]) for p in x]); print('  PS3',[(p[0][3:],p[1][3:] if p[1]!='DT_NULL' else '',p[8]) for p in y])
