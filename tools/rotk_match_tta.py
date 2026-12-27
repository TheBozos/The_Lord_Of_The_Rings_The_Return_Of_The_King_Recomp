#!/usr/bin/env python3
"""rotk_match_tta.py <SLUS_207.70> <SLUS_210.27> --tta-symbols <map> --out <tsv> [--engine BozoEngine]

How much of this game's code is The Third Age's, function by function. Both executables are stripped, so this is not the
symbol matcher (which needs a reference with names): it reuses its ELF reader and its masking (jal/j targets, lui
immediates and the low halves that use them, $gp offsets), and pairs functions of the two games:
  exact   the masked code is equal and unique on both sides (8 words or more)
  dup     the masked code is equal but shared by several functions (counted, never paired)
  graph   called at the same place by a pair already made, shape at least 0.70 alike (the callee's place is the evidence)
  string  the only two functions that use a same string, shape at least 0.60 alike
  near    the same shape neighbourhood: best shape score at least 0.90, clearly above the second, 24 words or more
Addresses only come out; no code of either game is written.
"""
import argparse, bisect, difflib, os, sys
from collections import Counter, defaultdict

ap = argparse.ArgumentParser()
ap.add_argument('rotk'); ap.add_argument('tta'); ap.add_argument('--tta-symbols'); ap.add_argument('--out', required=True)
ap.add_argument('--rotk-text-end', type=lambda s: int(s, 0), default=0)
ap.add_argument('--engine', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'BozoEngine'))
a = ap.parse_args()
sys.path.insert(0, os.path.join(a.engine, 'tools', 'symbolmap'))
import bozo_symbolmap as sm


class Game:
    def __init__(self, path, end=0):
        self.elf = sm.Elf(path)
        if end:  # one segment holds code and data here: only the code is code
            lo, hi = self.elf.code[0]
            self.elf.code = [(lo, end)]
        self.t = sm.Target(self.elf)
        weak = {s for s in self.t.starts if s not in self.t.strong}
        # A function starts at a call target, a taken address, or after a return's padding. Branch-only j targets inside
        # a function (weak, not after jr ra) would cut it: keep only those after a return.
        keep = []
        for s in self.t.starts:
            if s in self.t.strong:
                keep.append(s); continue
            k = s - 4
            while self.elf.word(k) == 0 and s - k < 32:
                k -= 4
            if self.elf.word(k - 4) == sm.JR_RA or self.elf.word(k) == sm.JR_RA:
                keep.append(s)
        self.t.starts = keep
        self.t.ends = {}
        for lo, hi in self.elf.code:
            seq = [s for s in keep if lo <= s < hi]
            for x, y in zip(seq, seq[1:] + [hi]):
                self.t.ends[x] = y
        self.b = {s: self.t.body(s) for s in keep if self.t.ends.get(s)}
        self.words = {s: len(b.masked) for s, b in self.b.items()}


R, T = Game(a.rotk, a.rotk_text_end), Game(a.tta)
names = {}
if a.tta_symbols:
    for line in open(a.tta_symbols):
        p = line.split('#')[0].split()
        if len(p) == 2:
            names[int(p[1], 16)] = p[0]

pair, how, back = {}, {}, {}
def ratio(x, y):
    s = difflib.SequenceMatcher(None, x, y, autojunk=False)
    if s.real_quick_ratio() < .6 or s.quick_ratio() < .6:
        return 0.0
    return s.ratio()
def add(r, t, tier, score):
    if r in pair or t in back: return False
    pair[r], back[t], how[r] = t, r, (tier, score); return True

ix, iy = defaultdict(list), defaultdict(list)
for g, idx in ((R, ix), (T, iy)):
    for s, b in g.b.items(): idx[tuple(b.masked)].append(s)
dup = set()
for sig, rs in ix.items():
    ts = iy.get(sig)
    if not ts: continue
    if len(rs) == 1 and len(ts) == 1 and len(sig) >= 8: add(rs[0], ts[0], 'exact', 1.0)
    else: dup.update(rs)

sr, st = defaultdict(set), defaultdict(set)
for g, idx in ((R, sr), (T, st)):
    for s, b in g.b.items():
        for x in b.strings: idx[x.replace('\\', '/').split('/')[-1] if x.endswith(('.c', '.cpp')) else x].add(s)
for x, rs in sr.items():
    ts = st.get(x, ())
    if len(rs) == 1 and len(ts) == 1:
        r, t = next(iter(rs)), next(iter(ts))
        q = ratio(R.b[r].shape, T.b[t].shape)
        if q >= .60: add(r, t, 'string', q)

def graph():
    todo = list(pair)
    while todo:
        new = []
        for r in todo:
            rc, tc = R.b[r].calls, T.b[pair[r]].calls
            if len(rc) != len(tc):
                mk = lambda c, g: [('p', pair.get(x) if g is R else (x if x in back else None)) for x in c]
                s = difflib.SequenceMatcher(None, mk(rc, R), mk(tc, T), autojunk=False); cand = []
                for tag, i1, i2, j1, j2 in s.get_opcodes():
                    if i2 - i1 == j2 - j1: cand += zip(rc[i1:i2], tc[j1:j2])
            else: cand = zip(rc, tc)
            for x, y in cand:
                if x in R.b and y in T.b and x not in pair and y not in back:
                    n, m = R.words[x], T.words[y]
                    if min(n, m) < 4 or max(n, m) > 2.5 * min(n, m): continue
                    q = ratio(R.b[x].shape, T.b[y].shape)
                    if q >= (.70 if min(n, m) >= 12 else .90) and add(x, y, 'graph', q): new.append(x)
        todo = new
graph()
by = sorted((n, s) for s, n in T.words.items()); keys = [n for n, _ in by]
hist = {s: Counter(b.shape) for s, b in T.b.items()}
for r in sorted(R.b, key=lambda s: -R.words[s]):
    n = R.words[r]
    if r in pair or n < 24: continue
    h, best = Counter(R.b[r].shape), []
    for m, t in by[bisect.bisect_left(keys, int(n * .8)):bisect.bisect_right(keys, int(n * 1.25))]:
        if t in back: continue
        q = 2 * sum((h & hist[t]).values()) / (n + m)
        if q >= .88: best.append((q, t))
    best = sorted(((ratio(R.b[r].shape, T.b[t].shape), t) for _, t in sorted(best, reverse=True)[:12]), reverse=True)
    if best and best[0][0] >= .90 and (len(best) == 1 or best[0][0] - best[1][0] >= .05): add(r, best[0][1], 'near', best[0][0])
graph()

total, tw = len(R.b), sum(R.words.values())
print(f'ROTK: {total} functions, {tw * 4} bytes of code; TTA: {len(T.b)} functions, {sum(T.words.values()) * 4} bytes')
acc = accw = 0
for tier in ('exact', 'string', 'graph', 'near'):
    xs = [r for r in pair if how[r][0] == tier]; w = sum(R.words[r] for r in xs); acc += len(xs); accw += w
    print(f'  {tier:7}{len(xs):6} functions {len(xs) / total:6.1%}  {w * 4:8} bytes {w / tw:6.1%}')
ds = [r for r in dup if r not in pair]; w = sum(R.words[r] for r in ds)
print(f'  paired {acc:6} functions {acc / total:6.1%}  {accw * 4:8} bytes {accw / tw:6.1%}')
print(f'  dup    {len(ds):6} functions {len(ds) / total:6.1%}  {w * 4:8} bytes {w / tw:6.1%}  (equal code, several places)')
hi = [r for r in pair if how[r][1] >= .9]
print(f'  of the paired, shape >= 0.90: {len(hi)} functions, {sum(R.words[r] for r in hi) / tw:.1%} of the bytes')
with open(a.out, 'w', newline='\n') as f:
    f.write('# rotk\ttta\ttier\tshape\twords_rotk\twords_tta\ttta_name\n')
    for r in sorted(pair):
        t = pair[r]; f.write(f'{r:#x}\t{t:#x}\t{how[r][0]}\t{how[r][1]:.2f}\t{R.words[r]}\t{T.words[t]}\t{names.get(t, "")}\n')
