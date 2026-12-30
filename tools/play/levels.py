# what some levels need that fighting and exploring does not give; each returns True when it has acted for this turn
import math
from game import B
EN={20,21,26,35,36,37,38,40,41,42,43,44,45,46,47,24,52,53,55,61,73,74,76,3,29,79,82,77,69,83}
def ang(a,b): return math.hypot(a[0]-b[0],a[2]-b[2])
def charged(s,q,n=1):
    """the charged shot (100 instead of 20): draw 20, hold cross 60, let go"""
    g=s.g; p=g.fl(g.player()+0x30,3); x,y=s.toward(p,q); g.step(0,x,y,n=3); g.step(B['L1'],n=20)
    for i in range(n): g.step(B['L1']|B['CROSS'],n=60); g.step(B['L1'],n=8)
def ballistas(s,A,p):
    """level 4: the mumak walks past the ballistas: be at one when a section of its howdah that still has its shield crosses the line"""
    g=s.g; m=[a for a in A if a[2]==79 and a[4]>0]
    if g.f-getattr(s,'mlog',0)>400:
        s.mlog=g.f; s.say('  beasts: '+', '.join('%s hp %d fl %x at %.0f,%.0f,%.0f'%(s.N.get(a[1]),a[4],a[5],*a[3]) for a in A if a[2] in(79,29,87,81,11)))
    wk=[a for a in A if s.N.get(a[1])=='FellBeast_WitchKing' and 0<a[4]<=100000 and a[5]<4]
    aw=[a for a in A if s.N.get(a[1])=='FellBeast_WitchKing' and a[5]>=4 and 0<a[4]<100000]
    if not aw: s.away=None
    elif getattr(s,'away',None) is None: s.away=g.f
    if aw and not wk and g.f-s.away>1500:
        s.what='wait for the Witch-king, damage %d'%(100000-aw[0][4]); q=(431,-2,310)
        if ang(p,q)>4: s.walk(q,2.5,n=4); return True
        so=[q for q in A if q[2] in(81,79) and q[4]>0 and not q[5]&2 and ang(q[3],p)<45]
        if so and g.f-s.away<3000: s.shoot(min(so,key=lambda q:ang(q[3],p))[3],2); return True
        g.step(n=6); return True
    if not m or wk:
        w=[a for a in A if s.N.get(a[1])=='FellBeast_WitchKing' and 0<a[4]<=100000]
        mer=[a for a in A if a[2]==87]
        if not w or not mer: return False
        w=w[0]; s.what='the Witch-king, damage %d, flags %x'%(100000-w[4],w[5]); q=(431,-2,310)
        if ang(p,q)>4: s.walk(q,2.5,n=4); return True
        if w[5]&3: g.step(n=6); return True
        charged(s,w[3]); return True
    m=m[0]; x=m[3][0]; old=getattr(s,'mx',None)
    if old is None or old[0]!=m[1]: s.shot={}; s.mx=old=(m[1],[(g.f,x)]); s.say('mumak %s at %.0f %.0f'%(s.N.get(m[1]),x,m[3][2]))
    h=old[1]; h.append((g.f,x)); 
    while h[0][0]<g.f-400: h.pop(0)
    v=(x-h[0][1])/max(1,g.f-h[0][0]); v=v if abs(v)>0.008 else (0.0155 if x-h[0][1]>0.3 else -0.0155)
    T={t['name']:t for t in s.live() if t['name'].startswith('V_Trig_Ballista')}; c=[]
    sh=[a for a in A if a[2]==81 and a[4]>0 and ang(a[3],m[3])<14] or [m]
    for a in A:
        if a[2]!=17: continue
        n=s.N.get(a[1]); f=g.fl(a[0]+0x20,3); dz=m[3][2]-a[3][2]; t=T.get('V_Trig_'+n)
        if dz*f[2]<0 or abs(dz)>32: continue
        ready=0
        if not t or not t['on']:
            ready=s.shot.get(n,-9999)+1810-g.f
            if ready<-60: continue
            q0=g.fl(a[0]+0x30,3); t=dict(pos=(q0[0]+0.2*(1 if f[2]>0 else -1),q0[1],q0[2]-4.8*f[2]))
        walk=ang(p,t['pos'])*8
        for q in sh:
            w=(a[3][0]-q[3][0])/v-1.6/abs(v)   # frames until the time to fire
            if q is m: w=0 if abs(a[3][0]-m[3][0])<4.5 else w-150
            w=max(w,ready) if ready>0 and w>ready-(200 if q is m else 40) else w
            if ready>w: continue
            if w>-25 and w+20>walk: c.append((w,n,t,q,f[2]))
    best=min(c,key=lambda k:k[0]) if c else None
    soft=[q for q in A if q[2] in(81,79) and q[4]>0 and not q[5]&2 and ang(q[3],m[3])<14]
    if soft and (not best or best[0]>260) and ang(p,m[3])<45:
        q=min(soft,key=lambda q:ang(q[3],p)); s.what='arrows at %s hp %d'%(s.N.get(q[1]),q[4]); 
        charged(s,q[3],1 if not best or best[0]<430 else 2); return True
    if not best: s.what='no ballista in time'; return False
    w,n,t,q,f=best; s.what='ballista %s for %s, %d frames to go'%(n,s.N.get(q[1]),w)
    s.quiet=True; r=s.walk(t['pos'],0.8); s.quiet=False
    if not r: return True
    if w<14:
        x_,y_=s.toward(p,(p[0],0,p[2]+5*f)); g.step(0,x_,y_,n=3); g.step(n=5); s.hit('R1',8,40)
        n2=sum(1 for a in s.actors() if a[2]==81 and a[4]>0); s.shot[n]=g.f; s.say('fired %s, mumak at %.1f %.1f, hp %d, shields %d -> %d'%(n,x,m[3][2],m[4],len(sh),n2))
    else: g.step(n=4 if w<40 else 6)
    return True

def gollum(s,A,p):
    """level 12: quick blows drive Gollum back; at the edge he totters: a fierce blow throws him over, then the killing move at the ledge (six times)"""
    g=s.g; G=[a for a in A if a[2] in(78,88) and a[4]>0]
    if not G: return False
    e=min(G,key=lambda a:ang(a[3],p)); d=ang(e[3],p); N=s.nav.pos
    import numpy as np
    if not hasattr(s,'rim'):
        r=N[(s.nav.edge>1)]; s.rim=r; s.mid=N.mean(axis=0); s.glog=0; s.gd=0
    j=int(np.argmin(np.hypot(s.rim[:,0]-e[3][0],s.rim[:,2]-e[3][2]))); w=s.rim[j]; dw=float(np.hypot(w[0]-e[3][0],w[2]-e[3][2]))
    ani=g.u32(e[0]+0x74c)
    if g.f-s.glog>150: s.glog=g.f; s.say('  Gollum hp %d fl %x move %x at %.1f %.1f %.1f, edge %.1f off, me %.1f away'%(e[4],e[5],ani,*e[3],dw,d))
    # stand on the inner side of him, on the line edge - Gollum - me
    dx,dz=(e[3][0]-w[0])/(dw or 1),(e[3][2]-w[2])/(dw or 1)
    if dw<0.7: q=s.mid-np.array(e[3]); n=math.hypot(q[0],q[2]) or 1; dx,dz=q[0]/n,q[2]/n
    q=(e[3][0]+dx*1.6,e[3][1],e[3][2]+dz*1.6)
    if d>2.4 or (ang(p,q)>1.6 and s.g.f-getattr(s,'side',0)>240):
        s.quiet=True; r=s.walk(q,1.0,n=3); s.quiet=False
        if r: s.side=s.g.f
        return True
    x=s.toward(p,e[3]); s.gd+=1
    if dw<1.6: b=('TRIANGLE','CROSS','R2','TRIANGLE','SQUARE','R2')[s.gd%6]
    else: b='CROSS'
    s.hit(b,3,7 if b=='CROSS' else 14,x); return True
def use(s,A,p,name,times,tmo):
    """walks to a visual trigger and presses the action button, facing the thing it belongs to; True when it has fired often enough"""
    g=s.g; st=s.ust
    if st is None or st[0]!=name: s.ust=st=[name,g.f,0,0]; s.say('step: use %s x%d'%(name,times))
    t=[t for t in s.live() if t['name']==name]
    if g.f-st[1]>tmo: s.say('  gave up on %s after %d uses'%(name,st[2])); return True
    if not t: s.scan(); g.step(n=6); return g.f-st[1]>400
    t=t[0]; s.what='use %s (%d)'%(name,st[2])
    f=[e for d,e in s.foes(A,p,5)]
    if f and ang(f[0][3],p)<(4 if s.lv==3 else 3) and ((g.f//240)%4!=0 if s.lv==3 else (g.f//240)%3==0): s.fight(ang(f[0][3],p),f[0],p); return False
    c=[e for d,e in s.foes(A,p,2.3)]
    if c and (g.f//90)%2: s.hit(('TRIANGLE','CROSS')[(g.f//30)%2],3,9,s.toward(p,c[0][3])); return False
    s.quiet=True; r=s.walk(t['pos'],max(0.7,t['r']-0.15) if t['r']<2 else 1.0); s.quiet=False
    if not r: return False
    if not t['on']: g.step(n=8); return False
    o=[a for a in A if a[2] in(17,27,6,15,10,65) and ang(a[3],p)<7]; o.sort(key=lambda a:(a[2] not in(17,27),ang(a[3],p)))
    if st[3]<6: s.say('  at %s, press %d, facing %s'%(name,st[3],[(o[0][2],[round(v,1) for v in o[0][3]])] if o else None))
    st[3]+=1; k=int(st[3]); a=(math.atan2(o[0][3][2]-p[2],o[0][3][0]-p[0]) if o else 0)+(0,0,1.57,-1.57,3.14)[k%5]
    x,y=s.toward(p,(p[0]+math.cos(a),0,p[2]+math.sin(a))); g.step(0,x,y,n=3); g.step(n=4); s.hit('CIRCLE' if t['flags']&0x100 else 'R1',8,24)
    u=[u for u in s.live() if u['name']==name]
    if u and (u[0]['fired']!=t['fired'] or not u[0]['on']): st[2]+=1; s.prog=g.f; s.say('  used %s (%d)'%(name,st[2])); g.step(n=40); g.save(s.pre+'_used_'+name+'.st')
    return st[2]>=times
def burn(s,A,p,name):
    """takes the nearest torch (action beside it), carries it to the web and throws it (action again)"""
    g=s.g; W=[a for a in A if s.N.get(a[1])==name]
    if not hasattr(s,'bn'): s.bn={}
    st=s.bn.setdefault(name,[0,None,g.f,None])
    if W and ang(W[0][3],p)>7: st[1]=None   # its flags change with the distance too: only beside it do they tell that it burnt
    if not W or (st[1] is not None and W[0][5]!=st[1]) or g.f-st[2]>9000: s.say('  %s: %s after %d throws'%(name,'burnt' if not W or W[0][5]!=st[1] else 'given up',st[0])); return True
    w=W[0]; st[1]=w[5]; T=[a for a in A if a[2]==15 and abs(a[3][1]-p[1])<3]; s.prog=g.f
    held=[a for a in T if st[3]==a[0] and ang(a[3],p)<2.2]
    f=s.foes(A,p,3)
    if not held:
        st[3]=None
        if f and (g.f//150)%3!=2: s.fight(f[0][0],f[0][1],p); return False
        s.nav.flood(p); T=[a for a in T if s.nav.gap(a[3])[0]<2.5 and a[0] not in s.__dict__.setdefault('spent',set())]
        if not T: s.spent=set(); g.step(n=20); return False
        t=min(T,key=lambda a:s.nav.D[s.nav.gap(a[3])[1]]); s.what='to a torch'; s.quiet=True; r=s.walk(t[3],1.3,n=3); s.quiet=False
        if getattr(s,'tt',(0,0))[0]!=t[0]: s.tt=(t[0],g.f)
        elif g.f-s.tt[1]>1500: s.spent.add(t[0])
        if r:
            for k in range(4):
                g.step(0,*s.toward(p,t[3]),n=3); g.step(n=2); g.step(B['R1'],n=8); g.step(n=45)
                n=[a for a in s.actors() if a[0]==t[0]]
                if n and ang(n[0][3],t[3])>0.15: st[3]=t[0]; s.say('  took %s'%s.N.get(t[1])); break
            else: s.spent.add(t[0])
        return False
    s.what='with a torch to %s'%name
    s.quiet=True; r=ang(p,w[3])<4.5 or s.walk(w[3],4.5,n=3); s.quiet=False
    if r: g.step(0,*s.toward(p,w[3]),n=5); g.step(B['R1'],n=8); g.step(n=60); st[0]+=1; st[3]=None; s.say('  threw at %s from %.1f'%(name,ang(p,w[3])))
    return False
def steps(s,A,p):
    L=STEPS.get(s.lv)
    if not L: return False
    if not hasattr(s,'stepi'): s.stepi=getattr(s,'step0',0); s.ust=None; s.stept=s.g.f
    if s.stepi>=len(L): return False
    q=L[s.stepi]; done=False
    if q[0]=='use': done=use(s,A,p,q[1],q[2],q[3] if len(q)>3 else 3000)
    elif q[0]=='go':
        f=s.foes(A,p,3)
        s.what='go to %s'%(q[1],)
        if f and len(q)<3: s.fight(f[0][0],f[0][1],p)
        else: done=s.walk(q[1],1.2)
        if s.g.f-s.stept>6000: s.say('  cannot reach %s'%(q[1],)); done=True
    elif q[0]=='clear':
        f=s.foes(A,p,q[1]); s.what='clear %dm: %d'%(q[1],len(f))
        if not f or s.g.f-s.stept>q[2]: done=True
        else: s.fight(f[0][0],f[0][1],p)
    elif q[0]=='burn': done=burn(s,A,p,q[1])
    elif q[0]=='explore':
        if s.g.f-s.stept<q[1]: return False
        done=True
    if done: s.stepi+=1; s.ust=None; s.stept=s.g.f; s.path=None; s.say('step %d of %d done'%(s.stepi,len(L)))
    return True
STEPS={
 3:[('use','V_trig_cat_troll',1),('use','V_trig_cat_tower_2',2),('use','V_trig_cat_tower_1',2),('go',(60,6.5,-14)),('clear',15,3000),
    ('use','V_trig_GateWinchA_1',2,2500),('use','vtrig_oil_1',10,6000),('use','vtrig_oil_2',4,3000),('use','V_trig_GateWinchA_1',6,5000),('go',(36,-3.5,-28))],
}

CHAMP={36,40,43,55}
def gate(s,A,p):
    """level 5: the Mouth of Sauron first; then the champions (six count), else whoever is nearest to the most hurt companion"""
    g=s.g; F=[a for a in A if a[1] in(10,11,12) and a[6]&0xff==98 and a[4]>0]
    if g.f-getattr(s,'mlog',0)>400:
        s.mlog=g.f; s.say('  companions %s, foes %s, Nazgul %s'%([a[4] for a in F],{t:sum(1 for a in A if a[2]==t and a[4]>0) for t in(83,36,40,43,55,20,21,37,52)},[(a[4],'%x'%a[5],[round(v) for v in a[3]]) for a in A if a[2] in(82,2)]))
    E=[(ang(a[3],p),a) for d,a in s.foes(A,p,45,5)]
    N=[a for a in A if a[2]==82 and a[4]>0 and not a[5]&3]
    if N and (not E or min(d for d,_ in E)>6):
        n=min(N,key=lambda a:ang(a[3],p)); s.what='shoot the Nazgul, hp %d'%n[4]; s.shoot(n[3],6); return True
    if not E: return False
    def rank(q):
        d,a=q; r=d
        if a[2]==83: r-=200
        if a[2] in CHAMP: r-=9
        if F and a[2]!=83:
            w=min(F,key=lambda f:f[4]); r+=ang(a[3],w[3])*(1.2 if w[4]<200 else 0.4)
        return r
    d,e=min(E,key=rank); s.what='fight %s hp %d'%(s.N.get(e[1]),e[4]); s.prog=g.f
    if not hasattr(s,'gt'): s.gt=(0,0)
    if s.gt[0]!=e[0] : s.gt=(e[0],g.f)
    if d>2.2: s.walk(e[3],2.0,n=3); return True
    s.k=getattr(s,'k',0)+1
    s.hit(('TRIANGLE','CROSS','CROSS','TRIANGLE')[s.k%4] if e[2] in CHAMP else ('CROSS','CROSS','TRIANGLE')[s.k%3],3,7,s.toward(p,e[3])); return True
def kotd(s,A,p):
    """level 15: strike the King when he is up and near, clear his dead when he is away, else shoot him"""
    g=s.g; K=[a for a in A if a[2]==77 and a[4]>0]
    if not K: return False
    k=K[0]; d=ang(k[3],p)
    if g.f-getattr(s,'mlog',0)>300: s.mlog=g.f; s.say('  the King hp %d fl %x move %x at %.0f %.0f %.0f, %.0f away'%(k[4],k[5],g.u32(k[0]+0x74c),*k[3],d))
    f=[q for q in s.foes(A,p,9) if q[1][2]!=77]
    if not f and k[5]&2:
        s.nav.flood(p); f=[q for q in s.foes(A,p,70,20) if q[1][2]!=77 and s.nav.gap(q[1][3])[0]<2.5]
        if f: s.what='to the dead archers'; e=f[0][1]; (s.walk(e[3],2.0,n=3) if f[0][0]>2.2 else s.fight(f[0][0],e,p)); return True
        f=[q for q in s.foes(A,p,70,20) if q[1][2]!=77]
        if f and (g.f//400)%3==2:   # shots from one place may never reach them: change it
            q=f[(g.f//1200)%len(f)][1]; s.what='nearer to the dead archers'; s.walk(q[3],3,n=4); return True
        if f: s.what='shoot the dead archers'; s.shoot(f[0][1][3],5); return True
    if f and not(d<3 and not k[5]&3): s.what='fight the dead'; s.fight(f[0][0],f[0][1],p); return True
    if d<2.6 and abs(k[3][1]-p[1])<2.5:
        s.k=getattr(s,'k',0)+1; s.what='strike the King'; s.hit(('CROSS','CROSS','TRIANGLE')[s.k%3],3,7,s.toward(p,k[3])); return True
    s.nav.flood(p); reach=s.nav.gap(k[3])[0]<2.5
    if reach and d<40 and (g.f//600)%2==0: s.what='to the King'; s.walk(k[3],2.2,n=3); return True
    s.what='shoot the King'; s.shoot(k[3],5); return True
STEPS[11]=[('use','ALT_VisualTrigger',1),('use','Ballista_VisualTrigger',1),('explore',6000)]

OPP={3:['V_trig_cat_troll','V_trig_cat_tower_2','V_trig_cat_tower_1','V_trig_GateWinchA_1'],
 7:['CatVisTrigger'],9:['GatePad'],
 11:['ALT_VisualTrigger','Ballista_VisualTrigger','Ballista_trigger','DB2_VisualTrigger','VisualTrigger1'],
 14:['VisualTrigger1','VisualTrigger2','VisualTrigger']}
def devices(s,A,p):
    """uses the level's own devices (catapults, winches, oil, bells) whenever the game has switched one on and it can be reached; otherwise the usual play goes on"""
    g=s.g
    if not hasattr(s,'cool'): s.cool={}; s.dev=None; s.ust=None
    if s.dev is None:
        if g.f-getattr(s,'devt',-999)<60: return False
        s.devt=g.f; s.nav.flood(p)
        c=[]; cnt=s.__dict__.setdefault('devn',{})
        for n in OPP.get(s.lv,[]):
            if s.cool.get(n,0)>g.f or cnt.get(n,0)>=(99 if s.lv in(3,7) else 3): continue
            for t in s.live():
                if t['name']==n and t['on']:
                    gp,i=s.nav.gap(t['pos'])
                    if gp<2.5 and s.nav.D[i]<1e6: c.append((float(s.nav.D[i]),n))
        if c: s.dev=min(c)[1]; s.ust=None; s.devb=(4000 if s.lv==3 and p[1]<9 else 1500)+20*min(c)[0]
        if s.dev is None: return False
    t0=s.ust[2] if s.ust else 0
    if use(s,A,p,s.dev,1,s.devb):
        ok=s.ust[2]>0; s.devn[s.dev]=s.devn.get(s.dev,0)+ok; s.cool[s.dev]=g.f+(200 if ok else 2500); s.dev=None; s.path=None
    return True

def gorbag(s,A,p):
    """level 14: blows break his shield, then the war pikes (action beside one, facing him) and blows hurt him"""
    g=s.g; G=[a for a in A if a[2]==61 and a[4]>0]
    if not G: return False
    e=G[0]; d=ang(e[3],p); m=g.u32(e[0]+0x74c); k=(e[4],e[5])
    if k!=getattr(s,'gk',None): s.gk=k; s.say('  Gorbag hp %d fl %x move %x, %.1f away, last did %s'%(e[4],e[5],m,d,getattr(s,'did',None)))
    pk=[t for t in s.live() if t['name'].startswith('VisualTrigger') and t['on'] and ang(t['pos'],e[3])<9]
    n=getattr(s,'gn',0); s.gn=n+1; s.prog=g.f
    if pk and e[5]&2 and d<12:
        t=min(pk,key=lambda t:ang(t['pos'],p)); s.quiet=True; r=s.walk(t['pos'],0.7,n=3); s.quiet=False
        if r: g.step(0,*s.toward(p,e[3]),n=3); s.hit('R1',8,20,s.toward(p,e[3])); s.did='pike'
        return True
    if d>2.0: s.walk(e[3],1.8,n=3); return True
    b=('TRIANGLE','TRIANGLE','CROSS','CROSS','TRIANGLE','SQUARE')[n%6]; s.did=b; s.hit(b,3,12 if b!='CROSS' else 7,s.toward(p,e[3])); return True

OPP[7]=['CHladTrig0%d'%i for i in range(1,9)]
def wall(s,A,p):
    """level 7: ladders are kicked down (circle); a siege tower takes about fourteen missiles from the wall's end near it, or the catapult when it comes from the left"""
    g=s.g; T=[a for a in A if (s.N.get(a[1]) or '').startswith('Siege0')]
    k=[(s.N[a[1]][-1],a[4],'%x'%a[5]) for a in T]
    if k!=getattr(s,'tk',None): s.tk=k; s.say('  towers %s'%[(n,h,f,[round(v) for v in a[3]]) for (n,h,f),a in zip(k,T)])
    if any(n=='1' and h<=0 for n,h,f in k): s.down=True
    if getattr(s,'down',False) or any((s.N.get(a[1]) or '').startswith('AfterOrc') for a in A): return steps(s,A,p)
    T=[a for a in T if a[4]>0 and not a[5]&3]
    lad=[t for t in s.live() if t['name'].startswith('CHlad') and t['on']]
    OPP[7]=['CHladTrig0%d'%i for i in range(1,9)]+(['CatVisTrigger'] if T and T[0][3][0]<0 else [])
    if not hasattr(s,'dev'): s.dev=None
    if s.dev or not T or len(lad)>=5:
        if devices(s,A,p): return True
    if not T: return False
    s.prog=g.f; e=min(T,key=lambda a:ang(a[3],p)); d=ang(e[3],p)
    f=s.foes(A,p,7 if d<30 else 3)
    if f and (g.f//150)%5!=4: s.what='clear before %s'%s.N[e[1]]; s.fight(f[0][0],f[0][1],p); return True
    s.what='shoot %s hp %d, %.0f away'%(s.N[e[1]],e[4],d); q=(46.5 if e[3][0]>0 else -46.5,19.8,8)
    if d>28 and ang(q,p)>2.5: s.walk(q,1.5,n=3); return True
    s.shoot(e[3],6,draw=30); return True

def gate3(s,A,p):
    """level 3: catapults below; on the wall arrows at the war elephant (plates, then riders, then body), then the winch, and oil on the troll"""
    g=s.g; e=[t for t in s.live() if t['name']=='trig_IGC_level_end_win' and t['on']]
    if e:
        f=s.foes(A,p,2.5); s.what='out through the gate'; s.prog=g.f
        if f and (g.f//90)%2: s.fight(f[0][0],f[0][1],p); return True
        s.walk(e[0]['pos'],1.0); return True
    if p[1]<9: OPP[3]=['V_trig_cat_troll','V_trig_cat_tower_2','V_trig_cat_tower_1']
    else:
        OPP[3]=[]
        if not hasattr(s,'cr'): s.cr=0; s.oil=0; s.crn=0
        if p[0]>52 and any(a[6]&0xffff==98 and ang(a[3],p)<4 for a in A): s.what='along the ledge'; g.step(0,*s.toward(p,(50,11,-12)),n=8); return True
        M=[a for a in A if a[2] in(81,50,79) and a[4]>0 and not a[5]&3 and ang(a[3],p)<60]
        k=sorted((s.N.get(a[1],'?'),a[4],'%x'%a[5]) for a in A if a[2] in(81,79) and a[4]>0)
        if k!=getattr(s,'mk',None): s.mk=k; s.say('  elephant %s'%k)
        if M:
            e=min(M,key=lambda a:({81:0,50:20,79:10}[a[2]]+ang(a[3],p))); s.prog=g.f; s.what='shoot %s hp %d'%(s.N.get(e[1]),e[4])
            f=s.foes(A,p,3)
            if f and (g.f//200)%2: s.fight(f[0][0],f[0][1],p); return True
            if ang(e[3],p)>26 and g.f-getattr(s,'mw',-999)>700:
                if not hasattr(s,'mw0'): s.mw0=g.f
                if g.f-s.mw0<500 and not s.walk((42,13,-18),1.5): return True
                s.mw=g.f; del s.mw0
            s.shoot((e[3][0],e[3][1]+1,e[3][2]),5); return True
        f=s.foes(A,p,4)
        if f and (g.f//150)%3!=2: s.fight(f[0][0],f[0][1],p); return True
        # the winch; when it does not answer, or the troll holds the gate, the oil
        w=[t for t in s.live() if t['name']=='V_trig_GateWinchA_1']; s.prog=g.f; s.quiet=True
        if w and w[0]['on'] and s.oil<=0:
            s.what='winch (%d)'%s.crn; k=[a for a in A if a[2]==27][0]
            if s.walk(w[0]['pos'],1.0,n=3): g.step(0,*s.toward(p,k[3]),n=3); g.step(n=2); s.hit('R1',8,30); s.crn+=1; s.oil=6 if s.crn%30==0 else 0; s.say('  winch %d, %s'%(s.crn,[(s.N.get(a[1]),a[4],'%x'%a[5]) for a in A if 'roll' in (s.N.get(a[1]) or '') and a[4]>0]))
        else:
            t=[t for t in s.live() if t['name'].startswith('trig_HotOil') and t['on']]
            if t:
                t=min(t,key=lambda t:ang(t['pos'],p)); q=(t['pos'][0],13.0,t['pos'][2]-1.4); s.what='oil (%d)'%s.oil
                if s.walk(q,0.6,n=3): g.step(0,*s.toward(p,t['pos']),n=6); s.hit('R1',8,30); s.oil-=1
            else: g.step(n=8)
        s.quiet=False; return True
    return devices(s,A,p)
def cirith(s,A,p):
    """level 11: once nobody is left near, up the far ladder to Retreat_Trigger, where the eighty orcs' scene plays; then the ballista"""
    if not hasattr(s,'dev'): devices(s,A,p)
    if s.devn.get('Ballista_trigger',0)+s.devn.get('Ballista_VisualTrigger',0)>0 and p[1]>12:
        t=[t for t in s.live() if t['name']=='End_level_Trigger']
        if t:
            f=s.foes(A,p,2.2); s.what='run to End_level_Trigger'; s.prog=s.g.f
            if f and (s.g.f//60)%3==0: s.fight(f[0][0],f[0][1],p); return True
            s.quiet=True; s.walk(t[0]['pos'],0.5); s.quiet=False; return True
    if s.g.f>getattr(s,'rtw',0) and not s.dev and s.kills>=getattr(s,'rtk',70) and not s.foes(A,p,14):
        t=[t for t in s.live() if t['name']=='Retreat_Trigger']
        if t:
            s.what='to Retreat_Trigger'; s.prog=s.g.f
            if s.walk(t[0]['pos'],0.8): s.say('  at Retreat_Trigger, on %s'%t[0]['on']); s.g.step(n=240); s.rtw=s.g.f+4000
            return True
    return devices(s,A,p)
OPP[11]=['VisualTrigger1','ALT_VisualTrigger','DB2_VisualTrigger','Ballista_VisualTrigger','Ballista_trigger']

STEPS[9]=[('go',(-22,17.5,-83),1),('go',(-68,20.5,-127),1),('use','PushBellPad',1,4000)]+[('go',q,1) for q in ((-58.2,11.4,-146),(-45.2,15.4,-152.8),(-36.8,15.4,-179),(-61.8,17.4,-181),(-82,21.3,-206),(-80.2,21.3,-234),(-80.8,-6.4,-238),(-59.8,-6.5,-286))]+[('use','GatePad',4,6000),('explore',5000)]
STEPS[7]=[('go',(-26,18.5,3)),('go',(-32,14.8,-1)),('go',(-47,6.5,-17)),('go',(-27,3.3,-26)),('go',(-17,4,-32)),('explore',9000)]
STEPS[10]=[('go',(-35.8,-2.5,4.8)),('go',(-38,2.8,-14.8)),('use','vTrig_land_slide',1,2500),('go',(-49.8,-1,18)),('burn','WebBarrier_spider1'),('go',(-28.8,1.2,58.8)),('go',(-36.8,4,67.8)),('go',(-37.8,8.6,83.8)),('go',(-29,7,98)),('go',(-21,13,84)),('explore',9000)]
def shelob(s,A,p):
    """level 10: the way there, then Shelob: before her head, fierce blows; her brood when she is away"""
    g=s.g; S=[a for a in A if a[2]==73 and a[4]>0]
    k=[(a[4],'%x'%a[5]) for a in S]
    if k!=getattr(s,'sk',None) and g.f-getattr(s,'skt',0)>90: s.sk=k; s.skt=g.f; s.say('  Shelob %s'%k)
    if not getattr(s,'onway',False):   # fight on until the first place of the list is near
        s.onway=getattr(s,'step0',0)>0 or ang(p,STEPS[10][0][1])<14
        if not s.onway: return False
    if not S or ang(S[0][3],p)>32: return steps(s,A,p) if not getattr(s,'met',False) else False
    s.met=True; s.prog=g.f; e=S[0]; d=ang(e[3],p); f=[q for q in s.foes(A,p,12) if q[1][2]!=73]
    if e[5]&3 or d>14 or e[3][1]>p[1]+3:
        f=f or [q for q in s.foes(A,p,40) if q[1][2]!=73]
        if f: s.what='her brood'; s.fight(f[0][0],f[0][1],p) if f[0][0]<2.5 else s.walk(f[0][1][3],2.0,n=3); return True
        if e[5]&3: g.step(n=10); return True
        if e[3][1]>p[1]+3: s.what='shoot Shelob, hp %d'%e[4]; s.shoot(e[3],4); return True
    z=g.fl(e[0]+0x20,3); h=(e[3][0]+z[0]*3.2,e[3][1],e[3][2]+z[2]*3.2); s.what='Shelob hp %d fl %x'%(e[4],e[5])
    if ang(h,p)>1.6 and (g.f//400)%4!=3: s.walk(h,1.2,n=3); return True
    n=s.__dict__.setdefault('sn',0); s.sn+=1
    s.hit(('TRIANGLE','CROSS','TRIANGLE','SQUARE','TRIANGLE','R2')[n%6],3,12,s.toward(p,e[3])); return True

def osgiliath(s,A,p):
    """level 9: the way through by its zones; at the water gate the orcs first, then the wheel without a pause, and out as soon as it is open"""
    g=s.g
    if ang(p,(-57,0,-290))>16 or p[1]>0: return steps(s,A,p)
    s.prog=g.f; t=[t for t in s.live() if t['name']=='GatePad']
    f=s.foes(A,p,5)
    if f and t and t[0]['on']: s.what='guards at the gate'; s.fight(f[0][0],f[0][1],p); return True
    s.quiet=True
    if t and t[0]['on']:
        s.what='the wheel'
        if s.walk(t[0]['pos'],0.7,n=2): k=[a for a in A if a[2]==27]; g.step(0,*s.toward(p,(k[0][3] if k else (-56.4,0,-289.5))),n=2); g.step(B['R1'],n=4); g.step(n=4)
    else: s.what='out'; g.step(0,*s.toward(p,(-55.5,0,-297)),n=6)
    s.quiet=False; return True

def dam(s,A,p):
    """level 6: at the dam the Ent breaks the strut while ten attackers or fewer are about him: shoot and fight them from the near bank, and hit the strut"""
    g=s.g; D=[a for a in A if s.N.get(a[1])=='DamStrut' and a[4]>0]
    if not D or p[2]<-222 or p[0]<370: return False
    d=D[0]; E=[a for a in A if a[4]>0 and not a[5]&3 and a[2] in EN and ang(a[3],(388,0,-180))<34 and 'Tower' not in (s.N.get(a[1]) or '')]
    if g.f-getattr(s,'dl',0)>500: s.dl=g.f; s.say('  dam strut %d, attackers %d'%(d[4],len(E)))
    s.prog=g.f; f=s.foes(A,p,4)
    if f and (getattr(s,'atdam',False) or f[0][0]<2.5) and (g.f//200)%4: s.what='fight at the dam'; s.fight(f[0][0],f[0][1],p); return True
    q=(389.5,26,-152)
    if ang(p,q)>9 and not getattr(s,'atdam',False):
        if ang(p,q)>25 and g.f%5000>3000: return False   # the way is not open yet: fight and explore for a while
        s.what='to the dam bank'; s.walk(q,3,n=3)
        if ang(p,q)<10 or (ang(p,q)<25 and g.f-s.__dict__.setdefault('dt',g.f)>4000): s.atdam=True; s.say('  at the bank %.0f away'%ang(p,q))
        return True
    if not E and g.f-s.__dict__.setdefault('dmv',-9999)>1500:
        # round the triggers that bring the next attackers
        L=[(389.2,21,-168),(389.5,26,-151)]; s.what='along the dam'
        if s.walk(L[s.__dict__.setdefault('di',0)%2],1.5,n=3): s.di+=1; s.dmv=g.f if s.di%2==0 else s.dmv
        return True
    if E: e=min(E,key=lambda a:ang(a[3],p)); s.what='shoot %s'%s.N.get(e[1]); s.shoot(e[3],4); return True
    s.what='shoot the strut'; s.shoot(d[3],5); return True
SPECIAL={6:dam,10:shelob,4:ballistas,12:gollum,5:gate,15:kotd,3:gate3,7:wall,9:osgiliath,11:cirith,14:gorbag}
