#!/usr/bin/env python3
"""The game's scene packs (.SCP / .SCO, and the ONLINEFE .PS2 packs): a reader, and an inventory from the command line.

    python tools/rotk_scp.py <file or folder> [...] [--list]

The container is The Third Age's (TLOTR_TTA_Recomp tools/tta_textures.py, whose chunk walker this one started from), one
generation older. Little-endian chunks, 4CCs stored as u32 (so 'SHOC' reads "COHS" on disc):
    CTRL  16 bytes; SYNC  8 bytes
    SHOC / SONO  {tag, u32 size incl. header, 8 bytes 0} + one sub-chunk at +0x10:
        SHDR  u16 version, u16 flags, u32 type 4CC, u32 index, u32 unpacked size   starts a resource
        SDAT  4CC + 0x2c bytes (uninitialised) + raw payload
        Rdat  4CC + 0x2c bytes (uninitialised) + u32 unpacked size + stream: this game's compression (TTA has 'Ldat',
              zlib). Each chunk is a stream of its own. Read by 0x1398d0, unpacked by 0x1392f0(stream, out, size).
    SWVR, PADD, STOC, VAGM, DSPM, XADP, MPG2  skipped by their size
    FILL  ends the block: the game reads the pack in 0x10000-byte blocks (0x1398d0), a chunk never crosses one.

A level pack starts with a block of its own, a STOC: +0x18 u32 count, +0x2c count records {u32 name (from the file's start), u32
offset, u32 size, u32 kind (1 'initial_load', 2 a zone, 3 an in-game cinematic)}, then the names. The sections are
contiguous; what follows the last one to the end of the file is not chunks but raw 4-bit ADPCM (the level's streams).

The Rdat stream, from 0x1392f0. A big-endian u16 c, then:
    c & 0x8800 == 0x8800, n = (c >> 12) & 7:
        n == 0   (c & 0x7ff) literal bytes follow
        n != 0   (c & 0xff) + 3 copies of the byte at out - (n | ((c >> 5) & 0x38))
    else, length = ((c >> 12) & 7) + 3, plus the next byte when that field is 7; d = c & 0xfff:
        c & 0x8000 clear   copy length bytes from out - d
        c & 0x8000 set     copy length bytes backwards, from out - d + 2 down
"""
import os
import struct
import sys
from collections import defaultdict


def t4(b):
    return b[::-1].decode('latin1')


def unpack(src, size):
    """One Rdat stream (after its size word). Raises ValueError on a stream that does not end exactly at size."""
    out, p = bytearray(), 0
    while len(out) < size:
        c = src[p] << 8 | src[p + 1]
        p += 2
        n, o = (c >> 12) & 7, len(out)
        if c & 0x8800 == 0x8800:
            if n == 0:
                k = c & 0x7ff
                out += src[p:p + k]
                p += k
            else:
                d = n | ((c >> 5) & 0x38)
                if d > o:
                    raise ValueError('fill from before the start')
                out += bytes([out[o - d]]) * ((c & 0xff) + 3)
            continue
        if n == 7:
            n += src[p]
            p += 1
        n += 3
        d = c & 0xfff
        s = o - d + (2 if c & 0x8000 else 0)
        if s < 0 or s >= o:
            raise ValueError('copy from outside the output')
        if c & 0x8000:
            if s - n + 1 < 0:
                raise ValueError('reversed copy past the start')
            out += out[s - n + 1:s + 1][::-1]
        elif d >= n:
            out += out[s:s + n]
        else:
            out += (bytes(out[s:o]) * (n // d + 1))[:n]
    if len(out) != size:
        raise ValueError('0x%x bytes unpacked, 0x%x expected' % (len(out), size))
    return bytes(out)


def contents(data):
    """The sections of a level pack [(name, offset, size, kind)], empty for a pack without a table."""
    if t4(data[:4]) != 'STOC':
        return []
    out = []
    for i in range(struct.unpack_from('<I', data, 0x18)[0]):
        name, off, size, kind = struct.unpack_from('<4I', data, 0x2c + i * 16)
        out.append((data[name:data.index(b'\0', name)].decode('latin1'), off, size, kind))
    return out


def resources(data):
    """Yield {type, idx, usz, ver, flags, off, tag, parts: [(kind, bytes)]} in file order."""
    toc, cur = contents(data), {}
    o, n = 0, max(off + size for _, off, size, _ in toc) if toc else len(data)
    while o + 8 <= n:
        tag = t4(data[o:o + 4])
        sz = struct.unpack_from('<I', data, o + 4)[0]
        if tag in ('CTRL', 'SYNC'):
            o += 16 if tag == 'CTRL' else 8
            continue
        if tag == 'FILL':
            o = (o + 0x10000) & ~0xffff
            continue
        if sz < 8 or o + sz > n:
            raise ValueError('bad chunk %r at 0x%x (size 0x%x)' % (tag, o, sz))
        if tag in ('SHOC', 'SONO'):
            sub = t4(data[o + 16:o + 20])
            if sub == 'SHDR':
                if tag in cur:
                    yield cur.pop(tag)
                ver, fl = struct.unpack_from('<HH', data, o + 20)
                idx, usz = struct.unpack_from('<II', data, o + 28)
                cur[tag] = dict(type=t4(data[o + 24:o + 28]), idx=idx, usz=usz, ver=ver, flags=fl, off=o, tag=tag, parts=[])
            elif tag in cur:
                if sub in ('SDAT', 'Rdat'):
                    cur[tag]['parts'].append((sub, data[o + 0x40:o + sz]))
                else:
                    raise ValueError('sub-chunk %r at 0x%x' % (sub, o))
        o += sz
    yield from cur.values()


def payload(r):
    out = bytearray()
    for kind, p in r['parts']:
        out += unpack(p[4:], struct.unpack_from('<I', p)[0]) if kind == 'Rdat' else p
    if len(out) < r['usz']:
        raise ValueError('payload 0x%x < unpacked size 0x%x' % (len(out), r['usz']))
    return bytes(out[:r['usz']])


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    files = []
    for a in args:
        if os.path.isdir(a):
            files += [os.path.join(d, f) for d, _, fs in os.walk(a) for f in fs if f.upper().endswith(('.SCP', '.SCO'))]
        else:
            files.append(a)
    total = defaultdict(lambda: [0, 0, 0, 0])
    for f in sorted(files):
        data, c = open(f, 'rb').read(), defaultdict(lambda: [0, 0, 0, 0])
        for r in resources(data):
            if '--list' in sys.argv:
                print('%s %s %#x size %#x v%d %#x at %#x, %d chunks' % (
                    r['tag'], r['type'], r['idx'], r['usz'], r['ver'], r['flags'], r['off'], len(r['parts'])))
            for t in (c, total):
                e = t[r['tag'], r['type'], r['ver']]
                e[0] += 1
                e[1] += r['usz']
                e[2] += sum(len(p) for _, p in r['parts'])
                e[3] += any(k == 'Rdat' for k, _ in r['parts'])
        end = max([a + b for _, a, b, _ in contents(data)] or [len(data)])
        print('%-18s %4.1f MB scene + %5.1f MB streams, %2d sections  %s' % (
            os.path.basename(f), end / 1048576, (len(data) - end) / 1048576, len(contents(data)), ' '.join(
            '%s:%d' % (k[1], e[0]) for k, e in sorted(c.items()))))
    print('tag  type ver    count   unpacked KB  on disc KB  compressed')
    for k, e in sorted(total.items()):
        print('%s %s %3d %8d %12d %11d %8d' % (*k, e[0], e[1] >> 10, e[2] >> 10, e[3]))


if __name__ == '__main__':
    main()
