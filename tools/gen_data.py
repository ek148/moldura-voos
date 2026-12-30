"""Gera src/core/data_*.inc a partir de airports.json e world.json do projeto web."""
import json,sys,unicodedata
src,out=sys.argv[1:3]
a=json.load(open(src+'/airports.json',encoding='utf8'))
def lat1(s):
    r=''
    for c in s:
        if ord(c)<256: r+=c
        elif c in '–—': r+='-'
        elif c in '’‘': r+="'"
        else:
            d=unicodedata.normalize('NFD',c)[0]; r+=d if ord(d)<256 else ''
    return r
with open(out+'/data_airports.inc','w',encoding='utf8') as f:
    for k in sorted(a):
        c,_,la,lo,_=a[k]
        if len(k)==3: f.write('{"%s",%d,%d,"%s"},\n'%(k,round(la*100),round(lo*100),lat1(c)[:28].replace('\\','').replace('"','')))
w=json.load(open(src+'/world.json'))
def simp(p,t):
    if len(p)<5: return p
    keep=[0]*len(p); keep[0]=keep[-1]=1; st=[(0,len(p)-1)]
    if p[0]==p[-1]:
        m=max(range(len(p)),key=lambda i:(p[i][0]-p[0][0])**2+(p[i][1]-p[0][1])**2); keep[m]=1; st=[(0,m),(m,len(p)-1)]
    while st:
        i,j=st.pop()
        if j-i<2: continue
        (x0,y0),(x1,y1)=p[i],p[j]; dx,dy=x1-x0,y1-y0; L=(dx*dx+dy*dy)**.5 or 1e-9
        b,m=0,i
        for k in range(i+1,j):
            d=abs(dy*(p[k][0]-x0)-dx*(p[k][1]-y0))/L
            if d>b: b,m=d,k
        if b>t: keep[m]=1; st+=[(i,m),(m,j)]
    return [q for q,k in zip(p,keep) if k]
n=0
with open(out+'/data_world.inc','w') as f:
    f.write('// comprimento, depois lon,lat em centésimos de grau; comprimento negativo = fronteira\n')
    for rings,sg in (([r for p in w['polys'] for r in p],1),(w['lines'],-1)):
        for r in rings:
            s=simp(r,.025)
            if sg==1 and len(s)<4: s=r
            f.write('%d,'%(sg*len(s))+','.join('%d,%d'%(round(x*100),round(y*100)) for x,y in s)+',\n'); n+=len(s)
    f.write('0\n')
print('pontos',n)
