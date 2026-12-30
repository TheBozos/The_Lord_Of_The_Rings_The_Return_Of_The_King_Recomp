"""Finds the way over a level's ground (the pack's `coll`): a grid of 0.5 m, with links for ladders."""
import sys,struct,math,heapq
import numpy as np
from pack import load
C=0.5
class Nav:
    def __init__(s,p,ladders=()):
        s.ladders=ladders
        n=struct.unpack_from('<I',p,0x70)[0]; base=struct.unpack_from('<I',p,0x60)[0]-0x90
        off=struct.unpack_from('<I',p,0x6c)[0]-base
        t=np.frombuffer(p,dtype='<f4',count=n*24,offset=off).reshape(n,24)
        s.tri=t; v0,v1,v2=t[:,0:3],t[:,4:7],t[:,8:11]; nr=t[:,20:23]
        fl={}; wall={}
        for i in range(n):
            a,b,c=v0[i],v1[i],v2[i]; 
            L=max(np.linalg.norm(b-a),np.linalg.norm(c-a),np.linalg.norm(c-b)); k=min(400,max(1,int(math.ceil(L/0.2))))
            u,v=np.meshgrid(np.arange(k+1)/k,np.arange(k+1)/k); m=u+v<=1.0001; u=u[m][:,None]; v=v[m][:,None]
            P=a+(b-a)*u+(c-a)*v
            if abs(nr[i][1])>0.55:
                cx=np.floor(P[:,0]/C).astype(int); cz=np.floor(P[:,2]/C).astype(int)
                for x,z,y in set(zip(cx.tolist(),cz.tolist(),np.round(P[:,1],1).tolist())): fl.setdefault((x,z),[]).append(y)
            else:
                cx=np.floor(P[:,0]/C).astype(int); cz=np.floor(P[:,2]/C).astype(int)
                for x,z,y in set(zip(cx.tolist(),cz.tolist(),np.round(P[:,1]*2).astype(int).tolist())): wall.setdefault((x,z),set()).add(y)
        s.f={}; s.near={}
        for k,ys in fl.items():
            ys=sorted(ys); g=[[ys[0]]]
            for y in ys[1:]:
                if y-g[-1][-1]<=0.45: g[-1].append(y)
                else: g.append([y])
            o=[]
            for q in g:
                y=q[len(q)//2]; w=wall.get(k,())
                if any(h/2>q[-1]+0.55 and h/2<q[-1]+1.7 for h in w): continue
                if any(z>q[-1]+0.5 and z<q[-1]+1.4 for z in ys): continue
                o.append(y)
            if o: s.f[k]=o
        s.block={}; s.build()
    def cell(s,p,maxd=6):
        x,z=math.floor(p[0]/C),math.floor(p[2]/C); b=None
        for r in range(0,maxd+1):
            for dx in range(-r,r+1):
                for dz in range(-r,r+1):
                    if max(abs(dx),abs(dz))!=r: continue
                    for y in s.f.get((x+dx,z+dz),()):
                        c=r*C+abs(y-p[1])*2
                        if b is None or c<b[0]: b=(c,(x+dx,z+dz,y))
            if b and b[0]<r*C+0.8: break
        return b[1] if b else None
    def build(s):
        import scipy.sparse as sp
        s.nodes=[(x,z,y) for (x,z),ys in s.f.items() for y in ys]; s.idx={n:i for i,n in enumerate(s.nodes)}
        s.pos=np.array([((x+.5)*C,y,(z+.5)*C) for x,z,y in s.nodes]); f=s.f; I=[];J=[];W=[]
        s.edge=np.zeros(len(s.nodes))
        for i,(x,z,y) in enumerate(s.nodes):
            c=0
            for dx in (-1,0,1):
                for dz in (-1,0,1):
                    if not any(abs(q-y)<0.9 for q in f.get((x+dx,z+dz),())): c+=0.35
            s.edge[i]=c
        for i,(x,z,y) in enumerate(s.nodes):
            for dx,dz,d in ((1,0,1),(-1,0,1),(0,1,1),(0,-1,1),(1,1,1.414),(1,-1,1.414),(-1,1,1.414),(-1,-1,1.414)):
                for y2 in f.get((x+dx,z+dz),()):
                    dy=y2-y
                    if dy>0.55*d or dy<-2.5: continue
                    if d>1 and not (any(abs(q-y)<0.8 for q in f.get((x+dx,z),())) and any(abs(q-y)<0.8 for q in f.get((x,z+dz),()))): continue
                    j=s.idx[(x+dx,z+dz,y2)]; I.append(i);J.append(j);W.append(d+(4 if dy<-0.8 else 0)+s.edge[j])
        import scipy.sparse.csgraph as cg; from scipy.spatial import cKDTree
        n=len(s.nodes); k,lab=cg.connected_components(sp.csr_matrix((np.ones(len(I)),(I,J)),shape=(n,n)),directed=False); s.lab=lab
        size=np.bincount(lab); rim=np.nonzero((s.edge>0)&(size[lab]>12))[0]; q=s.pos[rim]*np.array([1,1.6,1]); best={}
        if len(rim):
            for a,b in cKDTree(q).query_pairs(6.0):
                a,b=rim[a],rim[b]
                if lab[a]==lab[b]: continue
                d=float(np.linalg.norm(s.pos[a]-s.pos[b])); key=(min(lab[a],lab[b]),max(lab[a],lab[b]),int(s.pos[a][0]//6),int(s.pos[a][2]//6))
                if key not in best or d<best[key][0]: best[key]=(d,a,b)
        s.leaps=set()
        for d,a,b in best.values():
            for u,v in ((a,b),(b,a)):
                if s.pos[v][1]-s.pos[u][1]<1.6: I.append(u);J.append(v);W.append(60+25*d); s.leaps.add((int(u),int(v)))
        s.climb={}
        for lp in s.ladders:
            h=np.hypot(s.pos[:,0]-lp[0],s.pos[:,2]-lp[2]); y=s.pos[:,1]
            lo=np.nonzero((h<2.5)&(np.abs(y-lp[1])<1.5))[0]
            if not len(lo): continue
            u=lo[np.argmin(h[lo]+np.abs(y[lo]-lp[1]))]; hi=np.nonzero((h<4)&(y>y[u]+2.5)&(size[lab]>12))[0]
            if not len(hi): continue
            v=hi[np.argmin(h[hi]+0.15*(y[hi]-y[u]))]
            for a,b in ((u,v),(v,u)): I.append(a);J.append(b);W.append(40); s.climb[(int(a),int(b))]=tuple(lp)
        s.I=np.array(I);s.J=np.array(J);s.W0=np.array(W,float); s.extra=np.zeros(len(s.nodes)); s.graph()
    def relink(s,L):
        """L: for each ladder its (start, step, exit, rung), read from the game: exact links in place of the guessed ones"""
        for k,(u,v) in enumerate(zip(s.I,s.J)):
            if (int(u),int(v)) in s.climb: s.W0[k]=1e8
        s.climb={}; I=[];J=[];W=[]
        for st,sp,ex,ru in L:
            du=np.hypot(s.pos[:,0]-st[0],s.pos[:,2]-st[2])+np.abs(s.pos[:,1]-st[1]); dv=np.hypot(s.pos[:,0]-ex[0],s.pos[:,2]-ex[2])+np.minimum(np.abs(s.pos[:,1]-ex[1]),np.abs(s.pos[:,1]-ru[1]-1.75))   # an exit's height can be short of the floor above the top rung
            u,v=int(np.argmin(du)),int(np.argmin(dv))
            if du[u]>2.5 or dv[v]>2.5 or u==v: continue
            I+=[u,v];J+=[v,u];W+=[40,40]; s.climb[(u,v)]=(st,sp,ex,ru,1); s.climb[(v,u)]=(st,sp,ex,ru,0)
        s.I=np.concatenate([s.I,np.array(I,int)]);s.J=np.concatenate([s.J,np.array(J,int)]);s.W0=np.concatenate([s.W0,np.array(W,float)]); s.graph()
    def graph(s):
        import scipy.sparse as sp
        n=len(s.nodes); s.G=sp.csr_matrix((s.W0+s.extra[s.J],(s.I,s.J)),shape=(n,n)); s.src=None
    def addblock(s,x,z,v,r=0.4):
        m=(np.abs(s.pos[:,0]-x)<r)&(np.abs(s.pos[:,2]-z)<r); s.extra[m]+=v; s.graph()
    def near1(s,p,w=2.0):
        d=np.hypot(s.pos[:,0]-p[0],s.pos[:,2]-p[2])+w*np.abs(s.pos[:,1]-p[1]); return int(np.argmin(d)),d
    def flood(s,p):
        from scipy.sparse.csgraph import dijkstra
        a,_=s.near1(p); 
        if s.src!=a: s.D,s.P=dijkstra(s.G,indices=a,return_predecessors=True); s.src=a
    def gap(s,b,w=1.5):
        """after flood: how near to b the walkable ground reached comes (m), at which node"""
        d=np.hypot(s.pos[:,0]-b[0],s.pos[:,2]-b[2])+w*np.abs(s.pos[:,1]-b[1]); d=np.where(np.isfinite(s.D),d,1e9); i=int(np.argmin(d)); return float(d[i]),i
    def path(s,a,b):
        s.flood(a); g,i=s.gap(b); o=[]
        ids=[]
        while i>=0: ids.append(int(i)); o.append(tuple(s.pos[i])); i=s.P[i]
        s.ids=ids[::-1]
        return o[::-1],g
def nav(level): return Nav(load(level)['coll'][0][1])
if __name__=='__main__':
    import time; t=time.time(); n=nav('HEL01'); print(len(n.f),time.time()-t)
    for b in ((51.1,29.6,107.3),(47.6,22.7,133.8),(6.7,19.6,151.5),(37,20.4,133)):
        t=time.time(); p,d=n.path((20,20,100),b); print(b,len(p),'%.1f'%d,p[-1],'%.2fs'%(time.time()-t))
