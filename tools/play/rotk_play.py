"""Plays a level of the game by itself, headless and without sound, to see that it can be finished.

    python tools/play/rotk_play.py <level 0-17> [--player n] [--state file] [--frames n] [--step n] [--tag t] [--save n]

It walks (nav.py), fights, uses what a level asks for (levels.py) and writes a log and save states to build/play. Infinite health,
infinite missiles and perfect attacks are on: it tests that the port can finish a level, not that a level is fair. Needs numpy, the
built rotk-headless.exe and the extracted disc in game/. A run ends at the results, on another level, or after --frames frames;
--state goes on from a save state, --step from a later step of the level's list. Windows only.
"""
import sys,math,time,struct,random,os
from game import *
from pack import names,load
from nav import Nav,nav
from levels import SPECIAL
LV='Hel01 Pat01 Pat03 Min02 Pel02 Bla01 Ise01 Min00 Min04 Osg01 She01 Cir00 Cra01 Fro03 Cir01 Pat02 Pal01 Pal02'.split()
ALLY={18,32,50,56,58,59,60,64,66,70,71,78,80,81,87,88}
ENEMY={20,21,26,35,36,37,38,40,41,42,43,44,45,46,47,24,52,53,55,61,73,74,76,3,29,79,82,77,69,83}
def ang(a,b): return math.hypot(a[0]-b[0],a[2]-b[2])
class Bot:
    def __init__(s,level,args,log,cheats='infinite_health,infinite_missiles,perfect_attacks',exe='rotk-headless.exe'):
        s.lv=level; s.log=open(log+'.txt','a'); s.g=Game(args,exe=exe,log=log+'.game',cheats=cheats)
        d=load(LV[level]); s.N=names(d); s.nav=Nav(d['coll'][0][1],[struct.unpack_from('<3f',p,16) for i,p in d['Cact'] if struct.unpack_from('<I',p,12)[0]==10])
        if s.nav.climb: s.log.write('%d ladder links\n'%(len(s.nav.climb)//2))
        s.tpos={}
        for i,p in d['Cact']:
            k=struct.unpack_from('<I',p,12)[0]
            if k in(2800,2801): s.tpos[tuple(round(x,1) for x in struct.unpack_from('<3f',p,16))]=s.N.get(i,str(i))
        s.once=set(); s.trig=[]; s.tscan=-9999; s.fired={}; s.ignore={}; s.goal=None; s.path=None; s.pat=-9999; s.hist=[]; s.last=0; s.seen=set(); s.dead=set(); s.rnd=random.Random(level); s.saveat=s.g.f; s.kills=0; s.manual=None; s.unstick=0; s.prog=s.g.f
    def say(s,t): 
        l='%6d %s'%(s.g.f,t); s.log.write(l+'\n'); s.log.flush()
        if s.verbose: print(l,flush=True)
    verbose=True
    def toward(s,p,q,mag=1.0):
        lx,_,lz=s.g.fl(0x2ac1a0,3); n=math.hypot(lx,lz) or 1; lx/=n; lz/=n   # the gameplay camera's left
        dx,dz=q[0]-p[0],q[2]-p[2]; n=math.hypot(dx,dz) or 1; dx/=n; dz/=n
        x=-(dx*lx+dz*lz); y=dx*-lz+dz*lx; m=127*mag/max(abs(x),abs(y),1e-3)
        return max(0,min(255,int(128+m*x))),max(0,min(255,int(128-m*y)))
    def actors(s):
        g=s.g; P=g.player(); a=P; out=[]; seen=set()
        # the list runs from the newest; find the head by the players' links once in a while
        a=s.head()
        LO,HI=0xc00000,0xf00000; M=g.mem(LO,HI-LO)
        while a and a not in seen and len(seen)<700:
            seen.add(a); b=M[a-LO:a-LO+0xe0] if LO<=a<HI-0x100 else g.mem(a,0xe0); w=struct.unpack('<56I',b); f=struct.unpack('<56f',b)
            out.append((a,w[0x74//4],w[0x78//4]&0xffff,f[12:15],struct.unpack('<i',b[0x90:0x94])[0],w[0x8c//4],w[0x78//4]>>16,w[0xd0//4])); a=w[0x60//4]
        return out
    def head(s): return s.g.u32(s.headat) if getattr(s,'headat',0) else s.g.player()
    def scan(s):
        g=s.g; s.tscan=g.f; m=g.mem(0x300000,0xd00000); i=0; o=[]; pat=struct.pack('<2I',0x1e5260,0x1e5770)
        while (i:=m.find(pat,i))>=0:
            if i%4==0:
                b=i-4; pos=struct.unpack_from('<3f',m,b+0x20); r=struct.unpack_from('<f',m,b+0x30)[0]; ptr=struct.unpack_from('<I',m,b+0x10)[0]
                if 0x100000<ptr<0x2000000:
                    t=g.u32(ptr)
                    if 0x100000<t<0x2000000: o.append((t,pos,r,s.tpos.get(tuple(round(x,1) for x in pos),'?')))
            i+=4
        s.trig=o
    def live(s):
        o=[]
        for t,pos,r,n in s.trig:
            w=struct.unpack('<16I',s.g.mem(t,64)); on=struct.unpack('<i',struct.pack('<I',w[2]))[0]
            kind=w[9]>>16; val=w[10]; pl=(kind==2 and val==99) or (kind==1 and val in(1,2)) or (kind==0 and val==30)
            f=w[14]
            if f and s.fired.get(t)!=f:
                if pl and n not in s.once: s.once.add(n); s.say('trigger %s fired'%n); s.prog=s.g.f
                s.fired[t]=f
            o.append(dict(t=t,pos=pos,r=r,name=n,on=on>0 and not w[8]&1,player=pl,fired=f,flags=w[8],cls=w[9]&0xffff,delay=w[11]))
        return o
    headat=GP+0x4654
    def hit(s,name,n=3,gap=3,st=(128,128)):
        b=0
        for x in name.split('+'): b|=B[x]
        s.g.step(b,st[0],st[1],n=n); s.g.step(0,st[0],st[1],n=gap)
    def walk(s,q,stop=1.0,n=4,extra=0):
        """a step along a path to q; True when there"""
        g=s.g; p=g.fl(g.player()+0x30,3)
        if ang(p,q)<stop and abs(p[1]-q[1])<2.5: s.hist=[]; return True
        if s.path is None or g.f-s.pat>90 or ang(s.goal,q)>1.5:
            s.goal=q; s.path,s.pd=s.nav.path(p,q); s.pat=g.f; s.pids=list(s.nav.ids)
        w=q
        if s.path and len(s.path)>1:
            k=min(range(len(s.path)),key=lambda i:ang(s.path[i],p)+abs(s.path[i][1]-p[1]))
            w=s.path[min(len(s.path)-1,k+3)]
            for j in range(k,min(len(s.path)-1,k+3)):
                l=s.nav.climb.get((s.pids[j],s.pids[j+1]))
                if l:
                    if ang(s.path[j],p)<1.3: s.climb(s.path[j],s.path[j+1],l); return False
                    w=s.path[j]; break
            if k+3>=len(s.path)-1 and s.pd<2: w=q
        x,y=s.toward(p,w); g.step(extra,x,y,n=n)
        # stuck: block the cell ahead and shake loose
        s.hist.append((g.f,g.fl(g.player()+0x30,3)))
        while s.hist and s.hist[0][0]<g.f-50: s.hist.pop(0)
        if g.f-s.hist[0][0]>=44 and ang(s.hist[0][1],s.hist[-1][1])<0.5 and s.friend(p) and getattr(s,'push',0)<14: s.push=getattr(s,'push',0)+1; s.hist=[]
        elif g.f-s.hist[0][0]>=44 and ang(s.hist[0][1],s.hist[-1][1])<0.5:
            s.push=0
            a=math.atan2(w[2]-p[2],w[0]-p[0]); 
            s.jam=[x for x in getattr(s,'jam',[]) if g.f-x[0]<900 and ang(x[1],p)<5]+[(g.f,p)]; c=len(s.jam)
            for d in (0.5,1.0): 
                s.nav.addblock(p[0]+d*math.cos(a),p[2]+d*math.sin(a),6*min(c,8),0.4+0.12*min(c-1,6))
            s.path=None; s.hist=[]; s.stuck=getattr(s,'stuck',0)+1
            t=s.rnd.random()*6.28; x,y=s.toward(p,(p[0]+math.cos(t),p[1],p[2]+math.sin(t))); 
            g.step(0 if s.quiet else s.rnd.choice([0,B['R1'],B['CROSS']]),x,y,n=14+min(50,6*(c-1)))
        return False
    def friend(s,p): return any(a[6]&0xffff==98 and ang(a[3],p)<4 for a in s.actors())
    def climb(s,u,v,l):
        """onto the ladder at its own start (or exit) point, then the stick held up (or down) until off it at the other end"""
        g=s.g; t=g.f; st,sp,ex,ru,up=l; a,z=(st,ex) if up else (ex,st); n=s.__dict__.setdefault('ladn',{})
        s.say('ladder at %.1f %.1f %.1f, %s'%(*st,'up' if up else 'down')); s.path=None; s.hist=[]; i=0
        while g.f-t<900 and g.state()==0:
            p=g.fl(g.player()+0x30,3)
            if abs(p[1]-z[1])<0.5 and ang(p,z)<1.6: g.step(n=20); s.say('  ladder done'); return
            if ang(p,a)>0.35 and abs(p[1]-a[1])<0.2 and i<60: i+=1; x,y=s.toward(p,a); g.step(0,x,y,n=3); continue
            i=0; b=s.toward(p,ru if not up and abs(p[1]-ex[1])<0.3 else ex)
            y0=p[1]
            for k in range(24):
                x,y=b if abs(p[1]-a[1])<0.2 else (128,0 if up else 255)
                g.step(0,x,y,n=4); p=g.fl(g.player()+0x30,3)
                if k>8 and abs(p[1]-z[1])<0.5: break
        k=(round(st[0]),up); n[k]=n.get(k,0)+1; s.say('  ladder failed at %.1f %.1f %.1f'%p); s.nav.addblock(u[0],u[2],25)
    def foes(s,A,p,rng,vert=2.5):
        o=[]
        for a in A:
            if (a[2] in ENEMY or s.lv==12 and a[2]==78) and a[4]>0 and a[0] not in s.ignore: 
                d=ang(a[3],p); 
                if d<rng and abs(a[3][1]-p[1])<vert: o.append((d,a))
        return sorted(o,key=lambda x:x[0])
    def fight(s,d,e,p):
        g=s.g
        if d>2.2:
            s.walk(e[3],2.0,n=3); return
        s.k=getattr(s,'k',0)+1; s.hit(('CROSS','CROSS','TRIANGLE')[s.k%3],3,7,s.toward(p,e[3]))
    def shoot(s,q,n=6,draw=42):
        """faces q, draws and looses n arrows (or axes, spells, stones)"""
        g=s.g; p=g.fl(g.player()+0x30,3); x,y=s.toward(p,q); g.step(0,x,y,n=3); g.step(B['L1'],n=draw)
        for i in range(n):
            g.step(B['L1']|B['CROSS'],n=4); g.step(B['L1'],n=16)
            if g.state(): return
        g.step(n=4)
    def run(s,maxf=60000,until=None):
        g=s.g; lh=None; foe=None; since=g.f; start=g.level(); laststate=None; bosshp={}
        endf=g.f+maxf
        while g.f<endf:
            st=g.state()
            if st!=laststate: s.say('state %x level %d'%(st,g.level())); laststate=st
            if st==2: return 'results'
            if g.level()!=start: return 'level %d'%g.level()
            if st!=0:
                if st in(0xd05,): s.hit('START',4,10)
                else: s.hit('CROSS',4,20)
                continue
            P=g.player()
            if not P: g.step(n=10); continue
            p=g.fl(P+0x30,3)
            if g.f-s.tscan>600: s.scan()
            if g.f-s.last>300:
                s.last=g.f; A=s.actors(); n=s.foes(A,p,500,500); 
                s.say('at %.1f %.1f %.1f hp %d foes %d near %s goal %s'%(*p,g.i32(P+0x90),len(n),['%s %.0fm hp%d'%(s.N.get(e[1],e[2]),d,e[4]) for d,e in n[:3]],s.what if hasattr(s,'what') else None))
                if s.autosave and g.f-s.saveat>s.autosave: s.saveat=g.f; g.save(s.pre+'_%d.st'%(g.f)); s.say('saved')
            if until and until(s,p): return 'until'
            if g.i32(P+0x90)<=0 and False: g.step(n=10); continue
            A=s.actors(); f=s.foes(A,p,s.reach); s.visit(p)
            for d,e in f:
                if e[0] not in s.seen: s.seen.add(e[0])
            for a in A:
                if a[0] in s.seen and a[4]<=0 and a[0] not in s.dead: s.dead.add(a[0]); s.kills+=1
                elif a[0] in s.dead and a[4]>0: s.dead.discard(a[0]); s.seen.discard(a[0])
            f0=g.f
            L=[a[0] for a in A if a[2]==10 and not a[5]&3]
            if L!=getattr(s,'ladl',None):
                s.ladl=L; s.nav.relink([tuple(g.fl(x+o,3) for o in(0x100,0x110,0x120,0x130)) for x in L]); s.path=None
            if s.lv in SPECIAL and SPECIAL[s.lv](s,A,p):
                if g.f==f0: g.step(n=4)
                continue
            s.rush=g.f-s.prog>s.patience and (g.f-s.prog-s.patience)%4200<2400
            if s.rush and s.explore(A,p): continue
            if f:
                d,e=f[0]; s.what='fight %s'%s.N.get(e[1],e[2])
                k=(e[0],e[4])
                if k!=foe: foe=k; since=g.f
                if g.f-since>240 and d>2.5 and g.f-getattr(s,'lastfl',-999)>120:
                    s.lastfl=g.f; s.nav.flood(p); s.far1=(e[0],s.nav.gap(e[3])[0]>2.5 or s.nav.D[s.nav.gap(e[3])[1]]>d*12+60)
                if d>2.5 and getattr(s,'far1',(0,0))==(e[0],True) and g.f-since<900: s.what='shoot '+s.what; s.shoot(e[3],5); continue
                if g.f-since>900: s.ignore[e[0]]=g.f; s.say('giving up on %s at %.1f %.1f %.1f d %.1f'%(s.N.get(e[1],e[2]),*e[3],d))
                s.fight(d,e,p); continue
            for k in [k for k,v in s.ignore.items() if g.f-v>2400]: del s.ignore[k]
            if s.explore(A,p): continue
            g.step(n=6)
        return 'time'
    far=40; quiet=False; lead=60; patience=3000; rush=False; autosave=0; pre=''; reach=14; tried=None; plan=None
    def explore(s,A,p):
        """no foe near: the nearest live trigger of the player's that has not fired and can be reached; then farther foes"""
        g=s.g; T=s.live()
        if s.tried is None: s.tried={}
        if s.plan:
            q=s.plan[0]
            s.what='plan %s'%(q,)
            if callable(q):
                if q(s,p): s.plan.pop(0)
                return True
            if s.walk(q,1.0): s.plan.pop(0); s.say('reached %s'%(q,))
            return True
        c=[]
        for t in T:
            if not(t['on'] and t['player']) or t['fired'] and not(s.rush and t['cls']==0xaf1): continue
            n=s.tried.get(t['t'],0)+(0.5 if t['fired'] else 0)-(1.5 if s.rush and t['cls']==0xaf1 else 0)
            c.append((ang(t['pos'],p)+3*abs(t['pos'][1]-p[1])+n*40,t))
        c.sort(key=lambda x:x[0])
        cur=getattr(s,'cur',None)
        if cur:
            m=[t for _,t in c if t['t']==cur[0]]
            if not m or g.f-cur[1]>cur[3]*(0.7 if s.rush else 1) or cur[2]>12:
                if m: s.tried[cur[0]]=s.tried.get(cur[0],0)+1; s.say('trigger %s not fired after %d tries, %.1f away'%(m[0]['name'],cur[2],ang(m[0]['pos'],p)))
                s.cur=cur=None
        if not cur and c:
            s.nav.flood(p); r=[]
            for _,t in c:
                d,i=s.nav.gap(t['pos']); r.append((s.nav.D[i]*0.5+40*s.tried.get(t['t'],0)-(60 if s.rush and t['cls']==0xaf1 else 0),d,t))
            r.sort(key=lambda x:x[0])
            for _,d,t in r:
                if d<max(2.5,t['r']): s.cur=cur=[t['t'],g.f,0,800+14*min(300,s.nav.D[s.nav.gap(t['pos'])[1]])]; s.say('goal %s at %.1f %.1f %.1f r %.1f flags %x'%(t['name'],*t['pos'],t['r'],t['flags'])); break
                else: s.tried[t['t']]=s.tried.get(t['t'],0)+0.2
        if cur:
            t=[t for _,t in c if t['t']==cur[0]][0]; s.what=t['name']
            if s.rush and ang(t['pos'],p)<4: s.hit('R1',3,3)
            if s.walk(t['pos'],0.7):
                s.hit(s.rnd.choice(['R1','R1','CROSS','L3']),6,14); cur[2]+=1
                a=s.rnd.random()*6.28; q=(p[0]+math.cos(a),p[1],p[2]+math.sin(a)); x,y=s.toward(p,q); g.step(0,x,y,n=8)
            return True
        if s.rush: return False
        f=s.foes(A,p,400,60)
        for d,e in f[:6]:
            pa,dd=s.nav.path(p,e[3])
            if dd<3 and s.nav.D[s.nav.gap(e[3])[1]]<160: s.what='far foe %s'%s.N.get(e[1],e[2]); s.walk(e[3],2); return True
        return s.roam(p,c)
    def visit(s,p):
        import numpy as np
        N=s.nav.pos
        if not hasattr(s,'vis'): s.vis=np.zeros(len(N),bool); s.rgoal=None
        s.vis|=(np.hypot(N[:,0]-p[0],N[:,2]-p[2])<3.5)&(np.abs(N[:,1]-p[1])<2)
    def roam(s,p,c):
        import numpy as np
        g=s.g; s.visit(p)
        r=s.rgoal
        if r is None or s.vis[r[0]] or g.f-r[1]>900:
            if r and not s.vis[r[0]]:
                N=s.nav.pos; q=N[r[0]]; s.vis|=(np.hypot(N[:,0]-q[0],N[:,2]-q[2])<1.5)
            s.nav.flood(p); d=np.where(s.vis|(s.nav.edge>0.5),np.inf,s.nav.D); i=int(np.argmin(d))
            if not np.isfinite(d[i]):
                if not getattr(s,'said',0) or g.f-s.said>3000:
                    s.said=g.f; s.say('everything reachable was visited (%d of %d); live triggers left: %s'%(s.vis.sum(),len(s.vis),['%s %.0f,%.0f,%.0f gap %.1f'%(t['name'],*t['pos'],s.nav.gap(t['pos'])[0]) for _,t in c[:12]]))
                    s.vis[:]=False; s.nav.extra[:]=0; s.nav.graph(); s.tried={}
                return False
            s.rgoal=r=(i,g.f); q=s.nav.pos[i]; pass
        s.what='roam'; s.walk(tuple(s.nav.pos[r[0]]),1.0); return True
if __name__=='__main__':
    import argparse
    a=argparse.ArgumentParser(); a.add_argument('level',type=int); a.add_argument('--player',type=int,default=0); a.add_argument('--state'); a.add_argument('--frames',type=int,default=30000); a.add_argument('--tag',default=''); a.add_argument('--save',type=int,default=0); a.add_argument('--step',type=int,default=0); a.add_argument('--kills',type=int,default=0); a.add_argument('--out',default=R+'build/play'); a.add_argument('--quiet',action='store_true')
    o=a.parse_args(); D=o.out.replace('\\','/').rstrip('/')+'/'; os.makedirs(D,exist_ok=True)
    pre=D+'l%d%s'%(o.level,o.tag); open(pre+'.txt','w').close()
    ar=['--level',str(o.level),'--player',str(o.player)]
    if o.state: ar+=['--load-state',o.state]
    b=Bot(o.level,ar,pre); b.pre=pre; b.kills=o.kills; b.step0=o.step; b.autosave=o.save; b.verbose=not o.quiet
    try:
        g=b.g
        while g.f<(20 if o.state else 340) or (not o.state and (g.state()!=0 or not g.player())):
            g.step(B['CROSS'] if g.f%60<6 and not o.state else 0)
            if g.f>4000: break
        r=b.run(o.frames); b.say('END %s kills %d'%(r,b.kills)); g.save(pre+'_end.st')
    except Dead as e:
        import traceback; b.say('DEAD %s'%e); traceback.print_exc()
    finally: b.g.quit()
