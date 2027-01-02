"""Runs the headless game with --remote and reads its memory. Windows only (ReadProcessMemory)."""
import subprocess,ctypes,struct,os,sys,math,re
from ctypes import wintypes as W
R=os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','..')).replace('\\','/')+'/'
B=dict(SELECT=1,L3=2,R3=4,START=8,UP=16,RIGHT=32,DOWN=64,LEFT=128,L2=256,R2=512,L1=1024,R1=2048,TRIANGLE=4096,CIRCLE=8192,CROSS=16384,SQUARE=32768)
k32=ctypes.WinDLL('kernel32',use_last_error=True)
k32.ReadProcessMemory.argtypes=[W.HANDLE,ctypes.c_void_p,ctypes.c_void_p,ctypes.c_size_t,ctypes.POINTER(ctypes.c_size_t)]
GP=0x2a9470
class Dead(Exception): pass
class Game:
    def __init__(s,args,exe='rotk-headless.exe',log=None,cheats=None):
        e=dict(os.environ); e['SDL_AUDIO_DRIVER']='dummy'
        if cheats: e['ROTK_CHEATS']=cheats
        s.log=open(log,'w') if log else None
        s.p=subprocess.Popen([R+'build/bozo/'+exe,'--remote','--frames','0','--skip-movies']+args,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,cwd=R,env=e,creationflags=0x08000000)
        s.args=args
        s.f=0; s.lines=[]; s.wait()
    def wait(s):
        while 1:
            l=s.p.stdout.readline()
            if not l: raise Dead('ended rc=%s: %s'%(s.p.wait(),' | '.join(s.lines[-8:])))
            l=l.decode('latin1').rstrip()
            a=re.search(r'@ (\d+) (\d{6,})$',l) # another thread's line can be cut by it
            if a: s.f=int(a[1]); s.base=int(a[2]); return
            s.lines.append('%d %s'%(s.f,l)); 
            if s.log: s.log.write('%d %s\n'%(s.f,l)); s.log.flush()
    def rcwait(s):
        try: return s.p.wait(15)
        except Exception: return 'alive'
    def cmd(s,t): s.p.stdin.write((t+'\n').encode()); s.p.stdin.flush()
    def step(s,buttons=0,lx=128,ly=128,n=1,rx=128,ry=128):
        s.cmd('p %x %d %d %d %d %d'%(buttons,lx,ly,rx,ry,n)); s.wait()
    def press(s,name,n=6,gap=6):
        b=0
        for x in name.split('+'): b|=B[x]
        s.step(b,n=n); s.step(n=gap)
    def save(s,path): s.cmd('s '+path); s.step(n=2)
    def load(s,path): s.cmd('l '+path); s.step(n=2)
    def quit(s):
        try: s.cmd('q'); s.p.wait(20)
        except Exception: s.p.kill()
    def mem(s,a,n):
        b=ctypes.create_string_buffer(n); g=ctypes.c_size_t()
        if not k32.ReadProcessMemory(int(s.p._handle),s.base+(a&0x1ffffff),b,n,ctypes.byref(g)): raise Dead('read %x rc=%s'%(a,s.p.poll() if s.p.poll() is not None else s.rcwait()))
        return b.raw
    def u32(s,a): return struct.unpack('<I',s.mem(a,4))[0]
    def i32(s,a): return struct.unpack('<i',s.mem(a,4))[0]
    def fl(s,a,n=1):
        v=struct.unpack('<%df'%n,s.mem(a,4*n)); return v[0] if n==1 else v
    def state(s): return s.u32(GP-0x3074)
    def level(s): return s.u32(GP-0x30dc)
    def player(s,i=0): return s.u32(GP+0x4638+4*i)
