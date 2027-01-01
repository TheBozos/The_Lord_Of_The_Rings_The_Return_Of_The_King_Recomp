#!/usr/bin/env python3
"""Offline mesh converter for The Lord of the Rings: The Return of the King (SLUS-20770).

From TLOTR_TTA_Recomp's tools/tta_meshes.py (The Bozos), whose engine family this is: the node walk, the VIF replay, the
static batches, the skin and shadow batches are that tool's. This game's differences:
  * the container is 'OBF ' 0x104 (0x105 there), the pack reader rotk_scp.py;
  * a skin's 'BONE' header is 8 bytes shorter: no scale (+0x18 there), the section count at +0x18, the table at +0x1c;
  * no instanced terrain (type 21) and no water (type 19): the shader table 0x288b60 ends at 18;
  * a texture is not looked up by its id here (the ids are short names, reused from pack to pack) but by the TEX0 the
    game writes when it loads the mesh: each batch carries where that TEX0 is in the payload. In a static batch it is the
    A+D write itself; in a skin it is through the section's material table, whose entries the game turns into pointers to
    {u64 id, u64 TEX0, u64 TEX1} (seen in RAM: 0x10a87f8+0x18 -> 0x2fd7e8);
  * a mesh is recognised in memory by its header and its content, not by resource type and index.

    python tools/rotk_meshes.py <game dir> <out dir> [--only SUBSTR ...] [--jobs N]

Output: <n>.mesh, one per distinct payload; meshes.idx: 'ROTI', u32 count, per mesh {u32 n, u32 node count, u32 size word
(HEAD +0x14), u32 slot count, u32 payload size}; index.txt, for people. A mesh, little endian:
    header : 'ROTM' u32 version (2), u32 node count, char[4] type, u32 index, u32 payload size
    node   : u32 record offset, i8 shader type, u8 kind (0 static, 2 nothing to draw, 3 skinned), u16 node#, u32 batch
             count, the geometry {u32 offset in the payload, u32 length, u32 block count, the CRC-32 of each 64-byte
             block}, then the batches; kind 3 instead: u32 section count, per section {u32 section index (its bit in the
             visibility mask), u32 batch count, batches}
    batch  : u64 texture id, u32 where the TEX0 is in the payload (bit 31: a pointer to {id, TEX0, TEX1}; 0xffffffff
             none), u16 GS PRIM (bit 15: a shadow volume), u8 colour mode (0 RGBA, 2 RGBA animated: shader type 4), u8
             register count, u32 vertex count, registers {u8 GS register, 7 pad, u64 value} (0xf0 / 0xf1 the shader-5
             parameter, 0xf2 the payload offset of the TEX1), vertices {f32 x, y, z, f32 s, t, u32 colour, u8 adc, 3 pad};
             colour mode 2: then per vertex {i16 delta[4], u8 weight index, 3 pad}
    skinned vertex: {f32 position[3], f32 normal[3], f32 s, t, u32 rgba, u8 bone[4], f32 weight[4], u8 adc, 7 pad}
"""
import argparse
import hashlib
import multiprocessing
import os
import struct
import sys
import time
import zlib
from collections import Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rotk_scp as scp_reader  # noqa: E402

MESH_TYPES = ('ter ', 'Cobj', 'scbm')
VERSION = 2
FINGERPRINT = 64  # bytes a block: the game writes pointers into a skin's tables, and in a small prop a larger block has some

# ----------------------------------------------------------------------------------------
# LLObj node tree (0x13ecd0)


def walk_nodes(p):
    if p[:4] != b'OBF ' or p[8:12] != b'HEAD':
        raise ValueError('not an OBF container')
    count = struct.unpack_from('<h', p, 0x10)[0]
    slots = struct.unpack_from('<I', p, 0x18)[0]
    cur = 0x80 + slots * 16
    nodes = []
    stack = [1]  # children still to read at each depth (root: one node)
    while stack:
        if stack[-1] == 0:
            stack.pop()
            continue
        stack[-1] -= 1
        rec = cur + 8
        if p[cur:cur + 4] != b'ELHE':
            raise ValueError('record chunk 0x%x is %r' % (cur, p[cur:cur + 4]))
        cur += 0x100
        nch, inl = struct.unpack_from('<hh', p, rec)
        gsz = struct.unpack_from('<I', p, rec + 4)[0]
        n = dict(num=len(nodes), rec=rec, depth=len(stack) - 1, children=nch, gsz=gsz,
                 stype=struct.unpack_from('<b', p, rec + 0x88)[0], inst=p[rec + 0x8b],
                 param=struct.unpack_from('<h', p, rec + 0x8c)[0], geo=None, geo_end=None)
        if inl:
            cur += 8 + struct.unpack_from('<I', p, cur + 4)[0]
        if gsz:
            size = struct.unpack_from('<I', p, cur + 4)[0]
            n['geo'], n['geo_end'] = cur + 0x80, cur + 8 + size
            g = p[n['geo']:n['geo_end']]
            n['fingerprint'] = (n['geo'], len(g), [zlib.crc32(g[i:i + FINGERPRINT]) for i in range(0, len(g), FINGERPRINT)])
            cur += 8 + size
        n.setdefault('fingerprint', (0, 0, []))
        nodes.append(n)
        if nch:
            stack.append(nch)
    if len(nodes) != count or cur != len(p):
        raise ValueError('tree: %d nodes (HEAD %d), end 0x%x of 0x%x' % (len(nodes), count, cur, len(p)))
    return nodes


# ----------------------------------------------------------------------------------------
# VIF1 model: just enough to replay the UNPACKs of one batch into VU1 data memory


UNPACK_SIZE = {0: 4, 1: 2, 2: 1, 4: 8, 5: 4, 6: 2, 8: 12, 9: 6, 10: 3, 12: 16, 13: 8, 14: 4, 15: 2}
UNPACK_NAME = {0: 'S-32', 1: 'S-16', 2: 'S-8', 4: 'V2-32', 5: 'V2-16', 6: 'V2-8', 8: 'V3-32', 9: 'V3-16',
               10: 'V3-8', 12: 'V4-32', 13: 'V4-16', 14: 'V4-8', 15: 'V4-5'}


class Unpack:
    __slots__ = ('uid', 'vt', 'addr', 'num', 'usn', 'masked')

    def __init__(self, uid, vt, addr, num, usn, masked):
        self.uid, self.vt, self.addr, self.num, self.usn, self.masked = uid, vt, addr, num, usn, masked


def _elements(vt, usn, data, cnt):
    """cnt vectors of the unpack as lists of u32."""
    vn, vl = (vt >> 2) & 3, vt & 3
    comps = vn + 1
    out = []
    if vt == 15:
        for i in range(cnt):
            v = struct.unpack_from('<H', data, i * 2)[0]
            out.append([(v & 31) << 3, ((v >> 5) & 31) << 3, ((v >> 10) & 31) << 3, (v >> 15) << 7])
        return out
    if vl == 0:
        vals = struct.unpack_from('<%dI' % (cnt * comps), data)
    elif vl == 1:
        vals = struct.unpack_from('<%d%s' % (cnt * comps, 'H' if usn else 'h'), data)
        vals = [v & 0xffffffff for v in vals]
    else:
        vals = struct.unpack_from('<%d%s' % (cnt * comps, 'B' if usn else 'b'), data)
        vals = [v & 0xffffffff for v in vals]
    for i in range(cnt):
        e = list(vals[i * comps:(i + 1) * comps])
        if comps == 1:
            e = e * 4
        else:
            e += [0] * (4 - comps)  # V2/V3: missing fields are left as written (here: 0) unless masked
        out.append(e)
    return out


class Batch:
    """One MSCNT worth of VU1 data memory (TOPS-relative), plus the GS state seen in DIRECTs."""

    def __init__(self):
        self.mem = {}      # qword addr -> [x, y, z, w] u32
        self.writer = {}   # qword addr -> Unpack
        self.src = {}      # qword addr -> its offset in the payload (a plain V4-32 unpack's copy), else absent


def vif_batches(p, a, e, warn):
    """Replay a VIF1 stream; yield (Batch, direct_writes) per MSCNT (direct writes: (reg, value))."""
    cl = wl = 1
    mask = 0
    mode = 0
    row = [0, 0, 0, 0]
    col = [0, 0, 0, 0]
    b = Batch()
    direct = []
    uid = 0
    while a + 4 <= e:
        w = struct.unpack_from('<I', p, a)[0]
        cmd, num, imm = (w >> 24) & 0x7f, (w >> 16) & 0xff, w & 0xffff
        a += 4
        if cmd >= 0x60:
            vt = cmd & 0xf
            if vt not in UNPACK_SIZE:
                raise ValueError('UNPACK format 0x%x at 0x%x' % (vt, a - 4))
            n = num or 256
            cnt = n if wl <= cl else cl * (n // wl) + min(n % wl, cl)
            size = (UNPACK_SIZE[vt] * cnt + 3) & ~3
            if wl > cl:
                warn('STCYCL filling write %d/%d' % (cl, wl))
            usn, masked = bool(imm & 0x4000), bool(cmd & 0x10)
            u = Unpack(uid, vt, imm & 0x3ff, n, usn, masked)
            uid += 1
            for i, v in enumerate(_elements(vt, usn, p[a:a + size], cnt)):
                addr = (u.addr + (i // wl) * cl + i % wl if wl < cl else u.addr + i) & 0x3ff  # skipping write
                old = b.mem.get(addr, [0, 0, 0, 0])
                cyc = min(i % max(wl, 1), 3)  # the write cycle selects the mask row and the column
                m = (mask >> (8 * cyc)) & 0xff if masked else 0
                outv = []
                for f in range(4):
                    sel = (m >> (2 * f)) & 3 if masked else 0
                    if sel == 0:
                        x = v[f]
                        if mode == 1:
                            x = (x + row[f]) & 0xffffffff
                        elif mode == 2:
                            x = (x + row[f]) & 0xffffffff
                            row[f] = x
                    elif sel == 1:
                        x = row[f]
                    elif sel == 2:
                        x = col[cyc]
                    else:
                        x = old[f]
                    outv.append(x)
                b.mem[addr] = outv
                b.writer[addr] = u
                if vt == 12 and not masked and mode == 0:
                    b.src[addr] = a + i * 16
                else:
                    b.src.pop(addr, None)
            a += size
        elif cmd == 0x01:
            cl, wl = imm & 0xff, imm >> 8
        elif cmd == 0x05:
            mode = imm & 3
        elif cmd == 0x20:
            mask = struct.unpack_from('<I', p, a)[0]
            a += 4
        elif cmd == 0x30:
            row = list(struct.unpack_from('<4I', p, a))
            a += 16
        elif cmd == 0x31:
            col = list(struct.unpack_from('<4I', p, a))
            a += 16
        elif cmd in (0x50, 0x51):
            n = imm or 65536
            direct += gif_ad(p, a, a + n * 16)
            a += n * 16
        elif cmd in (0x14, 0x15, 0x17):
            b.end = a  # stream offset just after the MSCNT
            yield b, direct
            b, direct = Batch(), []
        elif cmd == 0x4a:
            a = (a + 7) & ~7
            a += (num or 256) * 8
        elif cmd in (0x00, 0x02, 0x03, 0x04, 0x06, 0x07, 0x10, 0x11, 0x13):
            pass
        else:
            raise ValueError('VIF code 0x%08x at 0x%x' % (w, a - 4))
    if b.mem:
        warn('UNPACKs after the last MSCNT')


def gif_ad(p, a, e):
    """A+D register writes of PACKED GIF packets in [a, e)."""
    out = []
    while a + 16 <= e:
        lo, hi = struct.unpack_from('<QQ', p, a)
        nloop, eop = lo & 0x7fff, lo >> 15 & 1
        nreg = (lo >> 60) or 16
        flg = lo >> 58 & 3
        a += 16
        if flg == 0 and nreg == 1 and (hi & 0xf) == 0xe:
            for i in range(nloop):
                v, r = struct.unpack_from('<QQ', p, a + i * 16)
                out.append((r & 0xff, v, a + i * 16))
            a += nloop * 16
        else:
            a += nloop * nreg * 16 if flg == 0 else 0
        if eop:
            break
    return out


# ----------------------------------------------------------------------------------------
# batch interpretation (what the VU1 programs read)


def f32(u):
    return struct.unpack('<f', struct.pack('<I', u & 0xffffffff))[0]


def s32(u):
    return u - (1 << 32) if u & 0x80000000 else u


NO_TEXTURE = 0xffffffff
THROUGH_POINTER = 0x80000000


class GsState:
    def __init__(self):
        self.tex0 = 0
        self.source = NO_TEXTURE  # where in the payload the TEX0 in force is
        self.prmode = 0
        self.prmodecont = 1
        self.carried = []  # A+D writes that ended a packet: they take effect before the next one's draw

    def apply(self, writes):
        for r, v, *at in writes:
            if r in (0x06, 0x07):
                self.tex0 = v
                self.source = at[0] if at else NO_TEXTURE
            elif r == 0x1b:
                self.prmode = v & 0x7ff
            elif r == 0x1a:
                self.prmodecont = v & 1


def effective_prim(tag_prim, gs):
    if gs.prmodecont:
        return tag_prim & 0x7ff
    return (tag_prim & 7) | (gs.prmode & 0x7f8)


def read_tags(b, warn, gs, at=0):
    """The next PRIM tag from VU address at (TOPS-relative), after any A+D blocks.
    Yields one (ad_writes, prim, nloop, data_addr, eop). A+D writes after the packet's last draw go to the next
    packet's first one, as the GS keeps its registers (Rohan's sky switches TEX0 that way: issue #60)."""
    pending, gs.carried = gs.carried, []
    for _ in range(64):
        if at not in b.mem:
            warn('no GIF tag at VU %d' % at)
            return
        x, y, z, w = b.mem[at]
        nloop, eop = x & 0x7fff, x >> 15 & 1
        if (y >> 28) == 1 and (z & 0xf) == 0xe and not (y >> 26) & 3:  # A+D block
            for i in range(nloop):
                q = b.mem.get(at + 1 + i)
                if q is None:
                    warn('A+D data missing')
                    break
                source = [b.src[at + 1 + i]] if (at + 1 + i) in b.src else []
                pending.append((q[2] & 0xff, q[0] | (q[1] << 32), *source))
                # TEX1: 0 on the disc, the game writes the real one into the payload when it loads the mesh (mip levels,
                # filters, LOD: 0xffffffc00000016c on Rohan's ground). Its place, as pseudo-register 0xf2, for the
                # runtime to read it there (issue #24).
                if (q[2] & 0xff) == 0x14 and (at + 1 + i) in b.src:
                    pending.append((0xf2, b.src[at + 1 + i]))
            at += 1 + nloop
            if eop:
                gs.carried = pending
                return
            continue
        prim = (y >> 15) & 0x7ff if (y >> 14) & 1 else 0
        yield pending, prim, nloop, at + 1, eop
        pending = []
        return


def arrays_after(b, start, n):
    """The vertex arrays after a PRIM tag: runs of n qwords written by one UNPACK each."""
    out, at = [], start
    if n <= 0:
        return out, at
    tag_writer = b.writer.get(start - 1)
    if tag_writer is not None and b.writer.get(at) is tag_writer:
        at += 1  # parameter qword unpacked with the tag (types 4/5: UV scroll, colour animation)
    while True:
        u = b.writer.get(at)
        if u is None or u is tag_writer or u.addr != at or u.num != n or u.vt not in (4, 5, 8, 12, 14):
            break
        out.append((u, at))
        at += n
    return out, at


def static_batches(b, gs, warn):
    """Set-0/1 programs: [A+D] PRIM [param] pos[n] st[n] colour[n] (extra[n]); loops to EOP."""
    at = 0
    res = []
    for _ in range(32):
        tags = list(read_tags(b, warn, gs, at))
        if not tags:
            break
        ad, prim, n, start, eop = tags[0]
        gs.apply(ad)
        arrays, end = arrays_after(b, start, n)
        # The parameter qword unpacked with the tag (set 1's program 0x58, shader type 5: the texture animation, s/t +=
        # floor(frac(P.xy x time) x P.z) x P.w), kept as two pseudo-registers 0xf0 = (x, y), 0xf1 = (z, w).
        param = []
        tag_writer = b.writer.get(start - 1)
        if n > 0 and tag_writer is not None and b.writer.get(start) is tag_writer:
            q = b.mem[start]
            param = [(0xf0, q[0] | q[1] << 32), (0xf1, q[2] | q[3] << 32)]
        pos = st = colour = delta = None
        for u, base in arrays:
            if pos is None and u.vt in (8, 12):
                pos = (u, base)
            elif st is None and u.vt in (4, 5):
                st = (u, base)
            elif colour is None and u.vt == 14:
                colour = (u, base)
            elif delta is None and colour is not None and u.vt == 14:
                delta = (u, base)
        if pos is None:
            warn('batch without positions (%s)' % ','.join(UNPACK_NAME[u.vt] for u, _ in arrays))
            break
        verts = []
        for i in range(n):
            q = b.mem[pos[1] + i]
            x, y, z = f32(q[0]), f32(q[1]), f32(q[2])
            if st is None:
                s = t = 0.0
            elif st[0].vt == 5:
                tq = b.mem[st[1] + i]
                s, t = s32(tq[0]) / 4096.0, s32(tq[1]) / 4096.0
            else:
                tq = b.mem[st[1] + i]
                s, t = f32(tq[0]), f32(tq[1])
            if colour is None:
                rgba, adc = 0x80808080, 0
            else:
                c = b.mem[colour[1] + i]
                rgba = (c[0] & 0xff) | (c[1] & 0xff) << 8 | (c[2] & 0xff) << 16 | (c[3] & 0xff) << 24
                adc = c[0] & 1
            verts.append((x, y, z, s, t, rgba, adc))
        # Shader type 4 (set 0's program 0x3b38: the flames, Cobj 19-21): a fourth array, unpacked through STROW
        # 8388608.0 (offset mode), animates the colour: RGBA = colour + (delta - VU 130.y) x VU (4 + i).w, VU 130.y =
        # 8388608 + 128 (DS+0x534) and i = the position's w (MTIR). Kept per vertex: the delta as the float's
        # integer part over 8388608 (the byte, signed or not as unpacked), and i.
        extra = []
        if delta is not None:
            for i in range(n):
                d = b.mem[delta[1] + i]
                q = b.mem[pos[1] + i]
                ds = [int(f32(w) - 8388608.0) for w in d]
                index = q[3] & 0xffff if pos[0].vt == 12 else 0
                if index > 3:
                    warn('type-4 weight index %d' % index)
                extra.append((*ds, min(index, 3)))
        res.append(dict(tex=gs.tex0, source=gs.source, prim=effective_prim(prim, gs), cmode=2 if extra else 0, regs=ad + param,
                        verts=verts, extra=extra, layout=' '.join(UNPACK_NAME[u.vt] for u, _ in arrays)))
        if eop:
            break
        at = end
    return res


# ----------------------------------------------------------------------------------------
# a resource


def convert_resource(p, warn):
    nodes = walk_nodes(p)
    for n in nodes:
        n['kind'], n['batches'] = 2, []
        if not n['geo']:
            continue
        if n['stype'] == 17:
            n['sections'] = skin_sections(p, n, warn)
            n['kind'] = 3
        else:
            gs = GsState()
            for b, direct in vif_batches(p, n['geo'], n['geo_end'], warn):
                gs.apply(direct)
                n['batches'] += static_batches(b, gs, warn)
            n['kind'] = 0
    return nodes


# ----------------------------------------------------------------------------------------
# type 17 WeightedSkin (The Third Age's batch layout; its addresses in the comments below)

def skin_chunks(p, s, e):
    """The part's byte stream (0x21d9f8): per DMA chunk (VIF qword count, material index or None,
    [(skeleton bone index, VU palette offset)])."""
    out, o = [], s
    while o < e:
        b0 = p[o]
        o += 1
        cnt, mat, ents = b0 & 0x7f, None, []
        if b0 & 0x80:
            b1 = p[o]
            o += 1
            if b1 & 0x80:
                mat = p[o]
                o += 1
            if b1 & 0x40:
                cnt |= p[o] << 7
                o += 1
            for _ in range(b1 & 0x1f):
                if b1 & 0x20:
                    ents.append(((p[o] << 8) | p[o + 1], p[o + 2]))
                    o += 3
                else:
                    ents.append((p[o], p[o + 1]))
                    o += 2
        out.append((cnt, mat, ents))
    if o != e:
        raise ValueError('skin byte stream ends at +%d of %d' % (o - s, e - s))
    return out


def _s(x, bits=16):
    x &= (1 << bits) - 1
    return x - (1 << bits) if x >> (bits - 1) else x


SKIN_STATS = Counter()


def skin_batch(b, palette, cache, prev, scale, tex, source, warn):
    """One MSCNT: q0 = (output count, vertex end | 0x8000, ..), q1.y = vertex start | 0x8000; vertices
    are 3 qwords {normal x y z (x1024), w}, {position x y z (/1024 x geometry scale), w = blended-matrix
    cache slot (| flag)}, {colour (V4-8, 0x80 = 1.0)}; normal.w: 0x8000 | record address = blend the record's bones
    (and keep the result in the cache slot), 0x8000 alone = as the previous vertex, < 0x8000 = the
    matrix cached at that slot (possibly by an earlier batch: the cache persists in VU memory). The VU sees
    w ^ 0x8000 (MTIR / ILW of the unpacked float 8224 + w/1024), so in the raw data: normal.w 0x8000 = no
    rebuild, 0x8000 | n = blend record n, n < 0x8000 = load slot n (VU 211 + n, 7 qwords); a blend is
    stored to slot position.w only when position.w lacks bit 15; influence records are 2 V4-8
    qwords {4 palette offsets (< 0 unused), 4 weights * 127}; output entries from TOP+3, one per GS
    vertex: {s, t (/1024), source vertex address | 0x8000, output slot * 3 | 0x8000 = drawn} in [3, vertex start);
    entries [3, q1.z) are one per vertex in order, [q1.z, q1.w) repeat vertices of this batch, and
    [q1.w, vertex start) name vertices of the previous batch (still in VU memory). prev: that batch's
    vertices; returns (batch, vertices) or (None, None)."""
    m = b.mem
    pscale = scale / 1024.0  # (row 8224.0 + v/1024) - VU35.x 8224.0, then * VU33.w = BONE+0x18
    if 0 not in m or 1 not in m:
        warn('skin batch without header')
        return None, None
    nout = m[0][0] & 0x7fff
    vstart, vend, pfirst = m[1][1] & 0x3ff, m[0][1] & 0x3ff, m[1][3] & 0x3ff
    if pfirst == 0:  # q1.w = 0x8000: no entry names the previous batch
        pfirst = vstart
    if m[0][0] & 0x8000 or vend < vstart or vstart > 0x80 or not 3 <= pfirst <= vstart:
        warn('skin batch layout (not the 0x378 program)')
        return None, None
    verts = {}
    infl = ((0, 0, 0, 0), (1.0, 0.0, 0.0, 0.0))
    for a in range(vstart, vend, 3):
        if a not in m or a + 1 not in m:
            warn('skin vertex missing')
            return None, None
        nq, pq = m[a], m[a + 1]
        ptr, cslot = nq[3] & 0xffff, pq[3] & 0x7fff
        if not ptr & 0x8000:
            if ptr not in cache:
                warn('skin matrix cache slot never filled')
                return None, None
            infl = cache[ptr]
        elif ptr & 0x7fff:
            ptr &= 0x7fff
            rec, wts = m.get(ptr & 0x3ff), m.get((ptr + 1) & 0x3ff)
            if rec is None or wts is None:
                warn('skin influence record missing')
                return None, None
            bones, ws = [], []
            for k in range(4):
                off = _s(rec[k], 8)
                if off < 0:
                    bones.append(0)
                    ws.append(0.0)
                    continue
                if off not in palette:
                    warn('palette offset without bone')
                bones.append(palette.get(off, 0))
                ws.append(_s(wts[k], 8) / 127.0)
            tot = sum(ws)
            if tot > 0:
                # The records' weights are rounded independently (64 + 64 = 128 of 127): the VU blends with that
                # sum (a 1/127 too large blended matrix, +0.8% of the vertex's model-space distance from the
                # origin), which tears lips and eyelids apart in close-ups; the converted weights sum to 1.
                ws = [w / tot for w in ws]
            infl = (tuple(bones), tuple(ws))
            if not pq[3] & 0x8000:
                # 0x16e0 stores the blended matrix only when position.w, as the VU reads it (ILW of the
                # float 8224 + w/1024, i.e. w ^ 0x8000), is negative: raw w without bit 15. A raw w with bit 15
                # keeps the slot as it is (another vertex's matrix may still be cached there).
                cache[cslot] = infl
            SKIN_STATS['influences %d' % sum(1 for x in ws if x)] += 1
        nx, ny, nz = (_s(x) / 1024.0 for x in nq[:3])
        ln = (nx * nx + ny * ny + nz * nz) ** 0.5 or 1.0
        # The third qword is the vertex's colour (V4-8, 0x80 = 1.0): the lighting code (0x5c0..0x668) loads it
        # (lq -4(vi2) one vertex behind), ITOF0, multiplies it by the light and clamps it to 255. Baked shading
        # (greys, greens): not a VU scratch slot.
        cq = m.get(a + 2)
        colour = 0x80808080 if cq is None else sum(min(max(int(cq[k]), 0), 255) << (8 * k) for k in range(4))
        verts[a] = ((_s(pq[0]) * pscale, _s(pq[1]) * pscale, _s(pq[2]) * pscale),
                    (nx / ln, ny / ln, nz / ln), infl, colour)
    out = [None] * nout
    for e in range(3, vstart):  # entries fill [3, vertex start); the last ones may repeat (padding)
        q = m.get(e)
        if q is None:
            warn('skin output entry missing')
            return None, None
        src, slot = q[2] & 0x3ff, (q[3] & 0x7fff) // 3
        if slot >= nout:
            continue  # padding entry
        vv = (verts if e < pfirst else prev or {}).get(src)
        if vv is None:
            warn('skin output entry out of range')
            return None, None
        pos, nrm, (bones, ws), colour = vv
        out[slot] = pos + nrm + (_s(q[0]) / 1024.0, _s(q[1]) / 1024.0, colour) + bones + ws + (
            0 if q[3] & 0x8000 else 1,)
    if any(v is None for v in out):
        warn('skin output slot not filled')
        return None, None
    return dict(tex=tex, source=source, prim=0x7c, cmode=0, regs=[], verts=out, skin=True), verts


def shadow_batch(b, palette, cache, scale, warn):
    """A shadow-volume part's batch (the type-18 pass, set 5's program 0x178; the VU sees every 16-bit field
    ^ 0x8000, the row offset of the unpack): q0 = (vertex count, strip length, face count, edge-entry count),
    q1 = (influence records, strip start, faces start, edge entries start); vertices at q2, 2 qwords each
    {x, y, z (/1024 x scale), w: 0 = keep the current influence, else take the next record (2 V4-8 qwords
    {4 palette offsets, 4 weights * 127}, as the skin's)}; the strip: per entry .w = a vertex address, bit 15 =
    no triangle ending there (the first two included); faces: (.x, .y, .z) vertex addresses. The edge entries
    ({v0, face, face, v1}: which strip/list triangles share an edge, for the silhouette) are not needed for
    closed prisms. Returns the triangles as a skinned list batch (prim 0x8003: a shadow volume, not drawn
    as a surface), every vertex (pos, normal 0, st 0, rgba, bones, weights, adc 0)."""
    m = b.mem
    def vu(x):
        return (x ^ 0x8000) & 0xffff
    if 0 not in m or 1 not in m:
        return None
    nverts, nstrip, nfaces = vu(m[0][0]), vu(m[0][1]), vu(m[0][2])
    rec, strip0, faces0 = vu(m[1][0]), vu(m[1][1]), vu(m[1][2])
    pscale = scale / 1024.0
    verts, infl = {}, ((0, 0, 0, 0), (1.0, 0.0, 0.0, 0.0))
    for k in range(nverts):
        a = 2 + 2 * k
        q = m.get(a)
        if q is None:
            warn('shadow vertex missing')
            return None
        wv = _s(vu(q[3]))
        if wv > 0:  # 0x12d0: the matrix cached at VU 159 + w (stored by this or an earlier batch)
            if 159 + wv not in cache:
                warn('shadow matrix cache slot never filled')
                return None
            infl = cache[159 + wv]
        elif wv < 0:  # 0xe30: blend the next record; 0x1288 caches it at VU 160 + (-w - 2) when -w - 2 >= 0
            r, w = m.get(rec), m.get(rec + 1)
            rec += 2
            if r is None or w is None:
                warn('shadow influence record missing')
                return None
            bones, ws = [], []
            for j in range(4):
                off = _s(r[j], 8)
                if off < 0:
                    bones.append(0)
                    ws.append(0.0)
                    continue
                bones.append(palette.get(off, 0))
                ws.append(_s(w[j], 8) / 127.0)
            tot = sum(ws) or 1.0
            infl = (tuple(bones), tuple(x / tot for x in ws))
            if -wv - 2 >= 0:
                cache[158 - wv] = infl
        verts[a] = ((_s(q[0]) * pscale, _s(q[1]) * pscale, _s(q[2]) * pscale), infl)
    tris = []
    ring = []
    for e in range(strip0, strip0 + nstrip):
        q = m.get(e)
        if q is None:
            warn('shadow strip entry missing')
            return None
        a = vu(q[3])
        ring = (ring + [a & 0x3ff])[-3:]
        if not a & 0x8000 and len(ring) == 3:
            tris.append(tuple(ring))
    for e in range(faces0, faces0 + nfaces):
        q = m.get(e)
        if q is None:
            warn('shadow face missing')
            return None
        tris.append(tuple(vu(q[j]) & 0x3ff for j in range(3)))
    out = []
    for t in tris:
        if any(a not in verts for a in t):
            warn('shadow triangle names no vertex')
            return None
        for a in t:
            pos, (bones, ws) = verts[a]
            out.append(pos + (0.0, 0.0, 0.0, 0.0, 0.0, 0x80808080) + bones + ws + (0,))
    SKIN_STATS['shadow triangles'] += len(tris)
    return dict(tex=0, source=NO_TEXTURE, prim=0x8003, cmode=0, regs=[], verts=out, skin=True)


def skin_sections(p, n, warn):
    """[(section index, [batches])] of a type-17 geometry: 'BONE' at +8, +0x18 section count, +0x1c the offset of the table
    of section offsets (0x180690 reads both). A section of kind 1: {u32 1, material count, material table, byte stream
    length, byte stream, VIF length, VIF stream}, offsets from the geometry's start; a material is a 16-byte name."""
    B = n['geo']
    if p[B + 8:B + 12] != b'ENOB':
        warn('type 17 without BONE header')
        return []
    scale = 1.0
    cnt, toff = struct.unpack_from('<II', p, B + 0x18)
    res = []
    for si, o in enumerate(struct.unpack_from('<%dI' % cnt, p, B + toff)):
        if p[B + o] != 1:
            continue
        nmat, arr, blen, woff, vlen, voff = struct.unpack_from('<6I', p, B + o + 4)
        names = [p[B + so:B + so + 16].split(bytes(1))[0] for so in struct.unpack_from('<%dI' % nmat, p, B + arr)]
        ids = [struct.unpack('<Q', x[:8].ljust(8, bytes(1)))[0] for x in names]
        starts, q = [], 0
        for c in skin_chunks(p, B + woff, B + woff + blen):
            starts.append((B + voff + q * 16, c))
            q += c[0]
        palette, cache, prev, mat, k, batches = {}, {}, None, None, 0, []
        shadow_cache = {}
        for b, _ in vif_batches(p, B + voff, B + voff + vlen, warn):
            while k < len(starts) and starts[k][0] < b.end:
                _, (_, m_, ents) = starts[k]
                if m_ is not None:
                    mat = m_
                for idx, slot in ents:
                    if idx > 255:
                        warn('skeleton bone index > 255')
                    palette[slot] = idx
                    SKIN_STATS['max bone'] = max(SKIN_STATS['max bone'], idx)
                k += 1
            known = mat is not None and mat < len(ids)
            tex, source = (ids[mat], (B + arr + mat * 4) | THROUGH_POINTER) if known else (0, NO_TEXTURE)
            if 0 in b.mem and b.mem[0][0] & 0x8000:  # the shadow-volume layout (raw bit 15: VU count < 0x8000)
                bt = shadow_batch(b, palette, shadow_cache, scale, warn)
                if bt:
                    batches.append(bt)
                continue
            bt, prev = skin_batch(b, palette, cache, prev, scale, tex, source, warn)
            if bt:
                batches.append(bt)
        res.append((si, batches))
    return res


def pack_resource(rtype, idx, payload_size, nodes):
    out = bytearray(b'ROTM' + struct.pack('<II', VERSION, len(nodes)) + rtype.encode('latin1') +
                    struct.pack('<II', idx, payload_size))
    for n in nodes:
        geo, glen, blocks = n['fingerprint']
        out += struct.pack('<IbBHI', n['rec'], n['stype'], n['kind'], n['num'], len(n['batches']))
        out += struct.pack('<III%dI' % len(blocks), geo, glen, len(blocks), *blocks)
        if n['kind'] == 3:
            out += struct.pack('<I', len(n['sections']))
            for si, bts in n['sections']:
                out += struct.pack('<II', si, len(bts))
                for bt in bts:
                    pack_batch(out, bt)
            continue
        for bt in n['batches']:
            pack_batch(out, bt)
    return bytes(out)


def pack_batch(out, bt):
    regs = [r for r in bt['regs'] if r[0] not in (0x06, 0x07)]
    out += struct.pack('<QIHBBI', bt['tex'], bt['source'], bt['prim'], bt['cmode'], len(regs), len(bt['verts']))
    for r in regs:
        out += struct.pack('<B7xQ', r[0], r[1])
    if bt.get('skin'):
        for v in bt['verts']:
            out += struct.pack('<8fI4B4fB7x', *v)
    else:
        for v in bt['verts']:
            out += struct.pack('<5fIB3x', *v)
        for e in bt.get('extra', []):
            out += struct.pack('<4hB3x', *e)


# ----------------------------------------------------------------------------------------
# driver


def convert_pack(path):
    """Every mesh of a pack: [(type, index, sha1, header words, payload size, file bytes, note)], its warnings."""
    warnings, found, seen = Counter(), [], set()
    with open(path, 'rb') as f:
        data = f.read()
    for r in scp_reader.resources(data):
        if r['type'] not in MESH_TYPES:
            continue
        p = scp_reader.payload(r)
        digest = hashlib.sha1(p).digest()
        if digest in seen:
            continue
        seen.add(digest)
        try:
            nodes = convert_resource(p, lambda m, t=r['type']: warnings.update(['%s: %s' % (t, m)]))
        except Exception as ex:  # noqa: BLE001
            warnings['FAILED %s %d: %r' % (r['type'], r['idx'], ex)] += 1
            continue
        batches = sum(len(n['batches']) if n['kind'] != 3 else sum(len(b) for _, b in n['sections']) for n in nodes)
        note = 'nodes %d batches %d shaders %s' % (len(nodes), batches,
                                                   ','.join(str(x) for x in sorted({n['stype'] for n in nodes if n['geo']})))
        found.append((r['type'], r['idx'], digest, struct.unpack_from('<HxxII', p, 0x10), len(p),
                      pack_resource(r['type'], r['idx'], len(p), nodes), note))
    return path, found, warnings


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('game')
    ap.add_argument('out')
    ap.add_argument('--only', nargs='*', help='only .SCP files whose path contains one of these')
    ap.add_argument('--jobs', type=int, default=min(4, os.cpu_count() or 1))
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    packs = sorted(os.path.join(d, f) for d, _, fs in os.walk(args.game) for f in fs if f.upper().endswith('.SCP'))
    if args.only:
        packs = [p for p in packs if any(s.lower() in p.replace('\\', '/').lower() for s in args.only)]
    t0, known, index, notes, warnings, total = time.time(), {}, [], [], Counter(), 0
    with multiprocessing.Pool(args.jobs) as pool:
        for path, found, warned in pool.imap(convert_pack, packs):
            warnings += warned
            rel = os.path.relpath(path, args.game).replace('\\', '/')
            for rtype, idx, digest, head, size, blob, note in found:
                if digest not in known:
                    known[digest] = len(index)
                    with open(os.path.join(args.out, '%05d.mesh' % len(index)), 'wb') as f:
                        f.write(blob)
                    total += len(blob)
                    index.append((len(index), head[0], head[1], head[2], size))
                notes.append('%05d.mesh %s/(%s,%d) %d %s' % (known[digest], rel, rtype, idx, size, note))
    with open(os.path.join(args.out, 'meshes.idx'), 'wb') as f:
        f.write(b'ROTI' + struct.pack('<I', len(index)) + b''.join(struct.pack('<5I', *e) for e in index))
    with open(os.path.join(args.out, 'index.txt'), 'w', newline='\n') as f:
        f.write('# file, pack/(type,index), payload size, content\n' + '\n'.join(notes) + '\n')
        f.write(''.join('# %6d %s\n' % (c, m) for m, c in warnings.most_common()))
    print('%d meshes, %.1f MiB, %d kinds of warning, %.0f s' % (len(index), total / 1048576.0, len(warnings), time.time() - t0))
    for m, c in warnings.most_common(8):
        print('  %d x %s' % (c, m))
    failed = [m for m in warnings if m.startswith('FAILED')]
    if failed or not index:  # never a game with holes in its scenery: the build stops here
        os.remove(os.path.join(args.out, 'meshes.idx'))
        sys.exit('%d meshes could not be converted: %s' % (len(failed), '; '.join(failed[:4]) or 'no .SCP archive in ' + args.game))


if __name__ == '__main__':
    main()
