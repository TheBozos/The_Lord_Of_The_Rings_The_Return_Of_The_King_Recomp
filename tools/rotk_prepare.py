"""rotk_prepare.py <SLUS_207.70> <out.elf>: the executable with its code and its data as two segments.

The disc's ELF is one loaded segment, writable and executable, with the data right after the code, so a recompiler takes
the data for code. This writes the same bytes at the same addresses under two program headers: the code
[0x110000, TEXT_END) read+execute, the rest read+write. One change besides: the scratchpad packet writer's flush (0x13bc80,
and inlined in seven more functions) turns D_CTRL's MFIFO bits off by a byte load and store; BozoEngine 0.7.106 knows that
register as a word only, so the 16 instructions load and store the word (same bits written). The output is derived from the player's disc:
build tree only.
"""
import hashlib
import pathlib
import struct
import sys

SHA1 = "631e9d493094f78132704ef417b7a2115d2aaced"
TEXT_END = 0x278000  # the last function ends at 0x277fc4; 0x278000 is the first VU microcode (docs/RECOMP_NOTES.md)

D_CTRL_FLUSHES = 8   # lui at, 0x1001 ... lbu rt, -0x2000(at) ... sb rt, -0x2000(at): 0x1000e000


def widen_dctrl(d: bytearray, off: int, end: int) -> None:
    """lbu (0x24) -> lw (0x23) and sb (0x28) -> sw (0x2b) for the accesses of 0x1000e000 through `at`."""
    found = {0x24: 0, 0x28: 0}
    for at in range(off, end, 4):
        w, = struct.unpack_from("<I", d, at)
        if w & 0x03e0ffff == 0x0020e000 and w >> 26 in found:
            before = struct.unpack_from("<4I", d, at - 16)
            assert 0x3c011001 in before, f"byte access at file {at:#x} is not D_CTRL's"
            found[w >> 26] += 1
            struct.pack_into("<I", d, at, w & 0x03ffffff | {0x24: 0x23, 0x28: 0x2b}[w >> 26] << 26)
    assert set(found.values()) == {D_CTRL_FLUSHES}, f"unexpected D_CTRL accesses: {found}"


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    d = bytearray(pathlib.Path(sys.argv[1]).read_bytes())
    if hashlib.sha1(d).hexdigest() != SHA1:
        print(f"{sys.argv[1]} is not the North American release's SLUS_207.70", file=sys.stderr)
        return 1
    phoff, = struct.unpack_from("<I", d, 0x1c)
    phentsize, phnum = struct.unpack_from("<HH", d, 0x2a)
    heads = [struct.unpack_from("<8I", d, phoff + 32 * i) for i in range(phnum)]
    # On the disc: an empty segment, the program, 16 bytes past its bss. The empty one's place takes the code.
    assert phentsize == 32 and phnum == 3 and heads[0][4] == heads[0][5] == 0, "unexpected program headers"
    _, off, vaddr, paddr, filesz, memsz, _, align = heads[1]
    cut = TEXT_END - vaddr
    widen_dctrl(d, off, off + cut)
    struct.pack_into("<8I", d, phoff, 1, off, vaddr, paddr, cut, cut, 5, align)
    struct.pack_into("<8I", d, phoff + 32, 1, off + cut, vaddr + cut, paddr + cut, filesz - cut, memsz - cut, 6, align)
    struct.pack_into("<I", d, 0x20, 0)      # no section table: its one section spans both parts
    struct.pack_into("<HHH", d, 0x2e, 0, 0, 0)
    out = pathlib.Path(sys.argv[2])
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(d)
    return 0


if __name__ == "__main__":
    sys.exit(main())
