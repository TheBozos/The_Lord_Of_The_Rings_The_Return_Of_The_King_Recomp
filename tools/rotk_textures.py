#!/usr/bin/env python3
"""Offline texture converter for The Lord of the Rings: The Return of the King (SLUS-20770).

Reads the player's extracted disc (never committed) and writes every texture of every texture group (resources 'txfe',
'txfs', 'txfg', 'txfz', 'txfi', 'txfx', and the executable's own) as linear RGBA. From TLOTR_TTA_Recomp's
tools/tta_textures.py (The Bozos): the GS layouts, the group parser and the decoder are that tool's, unchanged; the pack
reader is this game's (rotk_scp.py), the group's version is 0x210 (0x212 there) and ids are 8-character names here
("border", "circle"), so the same name can be another picture in another pack.

    python tools/rotk_textures.py <game dir> <out dir> [--only SUBSTR ...]

Texture group ('TXF ', u32 0x210), chunks {4CC, u32 size}:
    'HEAD' 8:  u16 blocks (256-byte units), u16 n_tex, u16 n_clut, u8 w/64, u8 h/32
    'LOCA' 0x18: zero on disc (the runtime's pointers: 0x1d0860 fills them)
    'TXHE' n_tex*0x50: texture records; 'CLHE' n_clut*0xc: CLUT records
    'TXDA' blocks*256: the pixel block, uploaded as one PSMCT32 image

Output: <n>.rgba, 'ROTX', u16 width, u16 height, u32 flags (bit0: some alpha != 0x80), u32 0, RGBA bytes with the GS's
alpha (0x80 = opaque); identical pictures share one file. index.txt has a line per record:
    <hash of the group's records and pixel block>  <record>  <file>  <name>  <pack>/(type,index)  <offset>  <psm> <w> <h>
The hash (FNV-1a over 64-bit words, see group_hash) is what the game has in memory at upload time, so a picture is found by
its content, wherever the game loaded it.
"""
import argparse
import glob
import hashlib
import os
import struct
import sys
import time
from operator import itemgetter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rotk_scp  # noqa: E402

# ----------------------------------------------------------------------------------------
# GS local memory model (layouts per the GS User's Manual: pages of 32 blocks of 256 bytes,
# blocks of 4 columns of 64 bytes). Written from the documented arrangement.

# PSMCT32: page 64x32, block 8x8; PSMT8 uses the same block arrangement (page 128x64, block 16x16)
BLOCK32 = ((0, 1, 4, 5, 16, 17, 20, 21),
           (2, 3, 6, 7, 18, 19, 22, 23),
           (8, 9, 12, 13, 24, 25, 28, 29),
           (10, 11, 14, 15, 26, 27, 30, 31))
# PSMCT16: page 64x64, block 16x8; PSMT4 uses the same arrangement (page 128x128, block 32x16)
BLOCK16 = ((0, 2, 8, 10), (1, 3, 9, 11), (4, 6, 12, 14), (5, 7, 13, 15),
           (16, 18, 24, 26), (17, 19, 25, 27), (20, 22, 28, 30), (21, 23, 29, 31))
BLOCK16S = ((0, 2, 16, 18), (1, 3, 17, 19), (8, 10, 24, 26), (9, 11, 25, 27),
            (4, 6, 20, 22), (5, 7, 21, 23), (12, 14, 28, 30), (13, 15, 29, 31))
# word order inside a PSMCT32 column (8x2 pixels)
COL32 = ((0, 1, 4, 5, 8, 9, 12, 13), (2, 3, 6, 7, 10, 11, 14, 15))

# (page w, page h, block w, block h, block table, units per byte) ; units: 1 = byte, 2 = nibble
# Addresses below are in "units": words for CT32, halfwords for CT16, bytes for T8, nibbles for T4.


def _in_page_ct32(x, y):  # word index inside a page (2048 words)
    blk = BLOCK32[y >> 3][x >> 3]
    return blk * 64 + ((y & 7) >> 1) * 16 + COL32[y & 1][x & 7]


def _in_page_ct16(x, y, table):  # halfword index inside a page (4096)
    blk = table[y >> 3][x >> 4]
    w = COL32[y & 1][x & 7]
    return blk * 128 + ((y & 7) >> 1) * 32 + w * 2 + ((x >> 3) & 1)


def _in_page_t8(x, y):  # byte index inside a page (8192)
    blk = BLOCK32[y >> 4][x >> 4]
    col = (y & 15) >> 2
    swap = ((y >> 1) & 1) ^ ((y >> 2) & 1)
    w = COL32[y & 1][((x & 7) + 4 * swap) & 7]
    k = ((y >> 1) & 1) + ((x >> 3) & 1) * 2
    return blk * 256 + col * 64 + w * 4 + k


def _in_page_t4(x, y):  # nibble index inside a page (16384)
    blk = BLOCK16[y >> 4][x >> 5]
    col = (y & 15) >> 2
    swap = ((y >> 1) & 1) ^ ((y >> 2) & 1)
    w = COL32[y & 1][((x & 7) + 4 * swap) & 7]
    k = ((y >> 1) & 1) + ((x >> 3) & 3) * 2
    return blk * 512 + col * 128 + w * 8 + k


# psm -> (page w, page h, unit fn, units per page, unit kind)
PSM_INFO = {
    0x00: (64, 32, _in_page_ct32, 'ct32'),
    0x01: (64, 32, _in_page_ct32, 'ct24'),
    0x1b: (64, 32, _in_page_ct32, 't8h'),
    0x24: (64, 32, _in_page_ct32, 't4hl'),
    0x2c: (64, 32, _in_page_ct32, 't4hh'),
    0x02: (64, 64, lambda x, y: _in_page_ct16(x, y, BLOCK16), 'ct16'),
    0x0a: (64, 64, lambda x, y: _in_page_ct16(x, y, BLOCK16S), 'ct16'),
    0x13: (128, 64, _in_page_t8, 't8'),
    0x14: (128, 128, _in_page_t4, 't4'),
}
PSM_NAME = {0x00: 'CT32', 0x01: 'CT24', 0x02: 'CT16', 0x0a: 'CT16S', 0x13: 'T8', 0x14: 'T4',
            0x1b: 'T8H', 0x24: 'T4HL', 0x2c: 'T4HH'}

_tile_cache = {}


def _tile(psm, w, h):
    """Row-major unit indices (relative to the page start) for a w x h crop of one page."""
    key = (psm, w, h)
    t = _tile_cache.get(key)
    if t is None:
        fn = PSM_INFO[psm][2]
        t = [fn(x, y) for y in range(h) for x in range(w)]
        _tile_cache[key] = t
    return t


class GSMem:
    """GS local memory holding one group's pixel block, written as PSMCT32 at DBP 0."""

    def __init__(self, pixels, width, height):
        dbw = width // 64
        pages_x, pages_y = width // 64, height // 32
        npages = pages_x * pages_y
        self.words = [0] * (npages * 2048 + 2048 * 4)  # slack for reads past the end
        src = memoryview(pixels).cast('I') if len(pixels) % 4 == 0 else None
        perm = _tile(0, 64, 32)
        for py in range(pages_y):
            for px in range(pages_x):
                page_base = (py * dbw + px) * 2048
                # gather the page's 64x32 source rectangle row by row
                rows = []
                for yy in range(32):
                    s = ((py * 32 + yy) * width + px * 64)
                    rows.extend(src[s:s + 64])
                for i, v in zip(perm, rows):
                    self.words[page_base + i] = v
        self.nwords = len(self.words)
        self._bytes = None
        self._nibbles = None

    def bytes(self):
        if self._bytes is None:
            import array
            a = array.array('I', self.words)
            if sys.byteorder != 'little':
                a.byteswap()
            self._bytes = a.tobytes()
        return self._bytes

    def nibbles(self):
        if self._nibbles is None:
            b = self.bytes()
            lo = b.translate(bytes(i & 15 for i in range(256)))
            hi = b.translate(bytes(i >> 4 for i in range(256)))
            n = bytearray(len(b) * 2)
            n[0::2] = lo
            n[1::2] = hi
            self._nibbles = bytes(n)
        return self._nibbles

    def read_units(self, psm, tbp, tbw, w, h):
        """Return a flat list (row-major) of unit values for a w x h image at tbp/tbw."""
        pw, ph, _, kind = PSM_INFO[psm]
        if kind in ('ct32', 'ct24', 't8h', 't4hl', 't4hh'):
            src, upp, ubp = self.words, 2048, 64        # units per page / per block
        elif kind == 'ct16':
            src, upp, ubp = None, 4096, 128
        elif kind == 't8':
            src, upp, ubp = self.bytes(), 8192, 256
        else:
            src, upp, ubp = self.nibbles(), 16384, 512
        if kind == 'ct16':
            b = self.bytes()
            src = memoryview(b).cast('H')
        pages_per_row = max(1, tbw * 64 // pw)
        out = [None] * (w * h)
        tw, th = min(w, pw), min(h, ph)
        tile = _tile(psm, tw, th)
        limit = len(src)
        for pr in range((h + ph - 1) // ph):
            for pc in range((w + pw - 1) // pw):
                base = (tbp + (pr * pages_per_row + pc) * 32) * ubp
                if base + upp > limit:
                    vals = [src[(base + i) % limit] for i in tile]
                else:
                    vals = itemgetter(*tile)(src[base:base + upp]) if len(tile) > 1 else (src[base + tile[0]],)
                for y in range(th):
                    d = (pr * ph + y) * w + pc * pw
                    out[d:d + tw] = vals[y * tw:(y + 1) * tw]
        return out, kind


def _ct32_rgba(v):
    return struct.pack('<I', v)


def read_clut(mem, cbp, n_entries, csa=0):
    """CSM1 CT32 CLUT -> list of 4-byte RGBA entries (index order)."""
    if n_entries == 256:
        img, _ = mem.read_units(0x00, cbp, 1, 16, 16)
        pal = []
        for i in range(256):
            p = (i & 0xE7) | ((i & 0x08) << 1) | ((i & 0x10) >> 1)
            pal.append(struct.pack('<I', img[p]))
        return pal
    # 16 entries: an 8x2 CT32 rectangle at CBP. CSA (2 in one group, MIN04 (txfe,103)) only says which 16 entries of
    # the CLUT buffer they are loaded into, and the texels are looked up through the same ones.
    img, _ = mem.read_units(0x00, cbp, 1, 8, 2)
    return [struct.pack('<I', v) for v in img]


# ----------------------------------------------------------------------------------------
# texture groups


def parse_group(p):
    if p[:4] != b'TXF ':
        raise ValueError('not a TXF group: %r' % p[:4])
    o = 8
    ch = {}
    while o + 8 <= len(p):
        tag = p[o:o + 4].decode('latin1')
        sz = struct.unpack_from('<I', p, o + 4)[0]
        ch[tag] = (o + 8, sz)
        o += 8 + sz
        if tag == 'TXDA':
            break
    ho, _ = ch['HEAD']
    blocks, ntex, nclut, bw64, bh32 = struct.unpack_from('<HHHBB', p, ho)
    to, tsz = ch['TXHE']
    co, csz = ch['CLHE']
    do, dsz = ch['TXDA']
    assert tsz >= ntex * 0x50 and csz >= nclut * 0xc, 'record table sizes'  # chunks padded to 16
    assert dsz == blocks * 256 == bw64 * 64 * bh32 * 32 * 4, 'pixel block size'
    recs = []
    for i in range(ntex):
        r = p[to + i * 0x50:to + (i + 1) * 0x50]
        tid = struct.unpack_from('<Q', r, 0)[0]
        tbp, tbw = struct.unpack_from('<HH', r, 0x10)
        psm, mips, _, lw, lh = r[0x3c], r[0x3d], r[0x3e], r[0x3f], r[0x40]
        clut = struct.unpack_from('<H', r, 0x46)[0]
        recs.append(dict(id=tid, tbp=tbp, tbw=tbw, psm=psm, mips=mips, lw=lw, lh=lh, clut=clut, raw=r))
    cluts = []
    for i in range(nclut):
        c = struct.unpack_from('<6H', p, co + i * 12)
        cluts.append(dict(qwc=c[2], cbp=c[3], n=c[4], csa=c[5], raw=c))
    return dict(blocks=blocks, w=bw64 * 64, h=bh32 * 32, recs=recs, cluts=cluts,
                pixels=p[do:do + dsz])


def decode_texture(mem, rec, cluts):
    w, h = 1 << rec['lw'], 1 << rec['lh']
    psm = rec['psm']
    if psm not in PSM_INFO:
        raise ValueError('unsupported PSM 0x%x' % psm)
    vals, kind = mem.read_units(psm, rec['tbp'], rec['tbw'], w, h)
    if kind in ('ct32', 'ct24'):
        import array
        a = array.array('I', vals)
        if sys.byteorder != 'little':
            a.byteswap()
        rgba = a.tobytes()
        if kind == 'ct24':
            m = bytearray(rgba)
            m[3::4] = b'\x80' * (w * h)
            rgba = bytes(m)
        return w, h, rgba, None
    if kind == 'ct16':
        out = bytearray()
        for v in vals:
            out += bytes(((v & 31) << 3, ((v >> 5) & 31) << 3, ((v >> 10) & 31) << 3,
                          0x80 if v & 0x8000 else 0))
        return w, h, bytes(out), None
    if kind == 't8h':
        idx = [v >> 24 for v in vals]
    elif kind == 't4hl':
        idx = [(v >> 24) & 15 for v in vals]
    elif kind == 't4hh':
        idx = [v >> 28 for v in vals]
    else:
        idx = vals
    if rec['clut'] == 0xffff:
        raise ValueError('indexed texture without CLUT')
    c = cluts[rec['clut']]
    n = 256 if kind in ('t8', 't8h') else 16
    pal = read_clut(mem, c['cbp'], n, c['csa'])
    return w, h, b''.join(map(pal.__getitem__, idx)), c


# ----------------------------------------------------------------------------------------
# driver


def write_rgba(path, w, h, rgba):
    flags = 1 if rgba[3::4].strip(b'\x80') else 0
    with open(path, 'wb') as f:
        f.write(b'ROTX' + struct.pack('<HHII', w, h, flags, 0))
        f.write(rgba)


TXF_MAGIC = b'TXF ' + struct.pack('<I', 0x210)


def find_groups(payload):
    """Yield (offset, bytes) of every 'TXF ' container inside a payload (any alignment)."""
    o = payload.find(TXF_MAGIC)
    while o >= 0:
        e = o + 8
        ok = False
        while e + 8 <= len(payload):
            tag = payload[e:e + 4]
            e += 8 + struct.unpack_from('<I', payload, e + 4)[0]
            if tag == b'TXDA':
                ok = e <= len(payload)
                break
        if ok:
            yield o, payload[o:e]
            o = payload.find(TXF_MAGIC, e)
        else:
            o = payload.find(TXF_MAGIC, o + 4)


def group_hash(g):
    """FNV-1a over the pixel block's u64 words, then its size: rotk_2d.cpp's groupHash. The pixel
    block is the one part the game never writes to (it relocates the records)."""
    px, h = g['pixels'], 0xcbf29ce484222325
    for (v,) in struct.iter_unpack('<Q', px):
        h = (h ^ v) * 0x100000001b3 & 0xffffffffffffffff
    return (h ^ len(px)) * 0x100000001b3 & 0xffffffffffffffff


def payloads(game, only):
    """(where, bytes) of everything that can hold a group. The .SCO packs repeat their .SCP's scene."""
    files = sorted(glob.glob(os.path.join(game, 'SLUS_*')))
    files += sorted(glob.glob(os.path.join(game, 'DATA', '**', '*.SCP'), recursive=True))
    for f in files:
        rel = os.path.relpath(f, game).replace('\\', '/')
        if only and not any(s.lower() in rel.lower() for s in only):
            continue
        with open(f, 'rb') as h:
            data = h.read()
        if not rel.upper().endswith('.SCP'):
            yield rel + '/(elf,0)', data
            continue
        for r in rotk_scp.resources(data):
            if r['type'].startswith('txf'):
                yield '%s/(%s,%d)' % (rel, r['type'], r['idx']), rotk_scp.payload(r)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('game')
    ap.add_argument('out')
    ap.add_argument('--only', nargs='*', help='only files whose path contains one of these')
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    t0, files, done, lines, failures, total = time.time(), {}, {}, [], [], 0
    for where, data in payloads(args.game, args.only):
        for off, raw in find_groups(data):
            try:
                g = parse_group(raw)
            except Exception as e:  # noqa: BLE001
                failures.append('%s 0x%x: %s' % (where, off, e))
                continue
            h = group_hash(g)
            # the same pixels cut up in another way would be another group
            key = hashlib.sha1(g['pixels'] + repr([(r['tbp'], r['tbw'], r['psm'], r['lw'], r['lh'], r['clut'])
                                                   for r in g['recs']] + [(c['cbp'], c['n']) for c in g['cluts']]).encode()).digest()
            if h in done:
                if done[h] != key:
                    failures.append('%s 0x%x: hash %016x taken by another group' % (where, off, h))
                continue
            done[h] = key
            mem = GSMem(g['pixels'], g['w'], g['h'])
            for i, rec in enumerate(g['recs']):
                try:
                    w, ht, rgba, _ = decode_texture(mem, rec, g['cluts'])
                except Exception as e:  # noqa: BLE001
                    failures.append('%s 0x%x record %d: %s' % (where, off, i, e))
                    continue
                digest = hashlib.sha1(struct.pack('<HH', w, ht) + rgba).digest()
                if digest not in files:
                    files[digest] = '%05d.rgba' % len(files)
                    write_rgba(os.path.join(args.out, files[digest]), w, ht, rgba)
                    total += 16 + len(rgba)
                name = rec['raw'][:8].rstrip(b'\0').decode('latin1').replace(' ', '_') or '-'
                lines.append('%016x %d %s %s %s 0x%x %s %d %d' % (
                    h, i, files[digest], name, where, off, PSM_NAME.get(rec['psm'], hex(rec['psm'])), w, ht))
    with open(os.path.join(args.out, 'index.txt'), 'w', newline='\n') as f:
        f.write('# group hash, record, file, name, pack/(type,index), offset, psm, w, h\n' + '\n'.join(lines) + '\n')
    print('%d groups, %d records, %d pictures, %d failures, %.1f MiB, %.1fs' % (
        len(done), len(lines), len(files), len(failures), total / 1048576.0, time.time() - t0))
    for x in failures[:40]:
        print('FAIL', x)


if __name__ == '__main__':
    main()
