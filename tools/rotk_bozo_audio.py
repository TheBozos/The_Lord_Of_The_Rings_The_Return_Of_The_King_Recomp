"""rotk_bozo_audio.py <game dir> <out dir> <BozoEngine dir>: Return of the King's sound libraries as native C++.

Relocates LIBSD.IRX and AUDIOPF.IRX (EA's sound driver) from the player's disc with BozoEngine's offline IRX tools
(tools/native_irx, docs/native-irx.md), translates them to <name>_iop.cpp, and writes rotk_audio_modules.h with the
Image records runtime/rotk_audio.cpp registers. Everything it writes is derived from the disc: build tree only.
From TLOTR_TTA_Recomp's tools/tta_bozo_audio.py (The Bozos); the entries come from the module's symbols here.
"""
import pathlib
import struct
import subprocess
import sys

# Load bases: LIBSD (0x5980 bytes) then AUDIOPF, both under the compiled libraries' heap at 0x80000.
MODULES = [("LIBSD", 0x45A00), ("AUDIOPF", 0x4B400)]


def symbol_entries(path, base):
    """AUDIOPF keeps its symbol table: every function it names is an entry (thread bodies and callbacks are only reached
    through pointers, which the translator's call-graph walk cannot see)."""
    d = path.read_bytes()
    shoff, = struct.unpack_from("<I", d, 0x20)
    shnum, = struct.unpack_from("<H", d, 0x30)
    sections = [struct.unpack_from("<10I", d, shoff + 40 * i) for i in range(shnum)]
    text = {i: s[3] for i, s in enumerate(sections) if s[2] & 4 and s[1] == 1}
    found = set()
    for s in sections:
        if s[1] == 2:
            for j in range(s[5] // 16):
                _name, value, _size, info, _other, section = struct.unpack_from("<IIIBBH", d, s[4] + 16 * j)
                if info & 15 == 2 and section in text:
                    found.add(base + value)
    return sorted(found)


def main() -> int:
    if len(sys.argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    game, out, engine = (pathlib.Path(a) for a in sys.argv[1:])
    out.mkdir(parents=True, exist_ok=True)
    sys.path.insert(0, str(engine / "tools" / "native_irx"))
    from relocate import relocate
    from recompile import Module

    lines = ['#pragma once', '#include "bozo/native/compiled_libraries.h"', '#include <iterator>',
             'inline void addRotkAudioImages(bozo::native::irx::CompiledLibraries &host)', '{']
    for name, base in MODULES:
        entries = symbol_entries(game / "MODULES" / f"{name}.IRX", base)
        info = relocate(game / "MODULES" / f"{name}.IRX", base, out / name)
        exports, imports = Module(str(out / f"{name}.json")).tables()
        subprocess.run([sys.executable, "-I", str(engine / "tools" / "native_irx" / "recompile.py"),
                        str(out / f"{name}.json"), "--out", str(out)]
                       + (["--entry", ",".join(f"{e:x}" for e in entries)] if entries else []), check=True)
        data = (out / f"{name}.bin").read_bytes()
        lines += ['    {', '        bozo::native::irx::Image image;',
                  f'        image.name = "{info["name"]}";', f'        image.hash = 0x{info["hash"]}ull;',
                  f'        image.base = 0x{base:x};', f'        image.entry = 0x{info["entry"]:x};',
                  f'        image.gp = 0x{info["gp"]:x};', '        static const uint8_t bytes[] = {']
        lines += ['            ' + ' '.join(f'0x{v:02x},' for v in data[i:i + 32]) for i in range(0, len(data), 32)]
        lines += ['        };', '        image.bytes.assign(std::begin(bytes), std::end(bytes));']
        for label, entries in (("imports", imports), ("exports", exports)):
            lines += [f'        image.{label} = {{']
            lines += [f'            {{0x{address:x}, "{library}", {ordinal}}},' for address, (library, ordinal) in entries.items()]
            lines += ['        };']
        lines += [f'        image.nativeLibsd = {"true" if name == "LIBSD" else "false"};',
                  '        host.addImage(std::move(image));', '    }']
    lines += ['}']
    (out / "rotk_audio_modules.h").write_text("\n".join(lines) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
