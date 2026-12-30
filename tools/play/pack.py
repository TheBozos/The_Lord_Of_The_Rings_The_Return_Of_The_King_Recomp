"""Reads a level pack of the user's own disc."""
import sys,glob,struct,os
R=os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','..')
sys.path.insert(0,os.path.join(R,'tools'))
import rotk_scp as S
def load(name):
    f=[x for x in glob.glob(os.path.join(R,'game','DATA','GAME','*','*.SCP')) if os.path.basename(x).upper()==name.upper()+'.SCP'][0]
    d={}
    for r in S.resources(open(f,'rb').read()): d.setdefault(r['type'],[]).append((r['idx'],S.payload(r)))
    return d
def names(d):
    p=d['Cnam'][0][1]; n=struct.unpack_from('<I',p,12)[0]; return {struct.unpack_from('<I',p,16+32*i)[0]:p[20+32*i:48+32*i].split(b'\0')[0].decode('latin1') for i in range(n)}
