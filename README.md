<div align="center">

# The_Lord_Of_The_Rings_The_Return_Of_The_King_Recomp

**A native PC port of *The Lord of the Rings: The Return of the King* (NTSC-U, `SLUS-20770`), made by statically recompiling the game's PlayStation 2 code to C++. Windows first; Linux later.**<br>
Built on [BozoEngine](https://github.com/TheBozos/BozoEngine), The Bozos' own toolchain: the game's EE code recompiled to C++, every library and kernel call it makes answered by native code. No PS2 hardware model at any level: no GS, VU, VIF/GIF, DMA, IOP or SPU2.

![Platform](https://img.shields.io/badge/platform-Windows%20(Linux%20later)-1b8cff)
![Compiler](https://img.shields.io/badge/compiler-GCC%20%7C%20Clang-1b8cff)
![Based on](https://img.shields.io/badge/based%20on-BozoEngine-17a35b)
![Status](https://img.shields.io/badge/status-playable-17a35b)

</div>

> [!IMPORTANT]
> No game files are included: no ELF, IRX modules, archives, audio streams, or code generated from them.
> You need **your own copy** of the North American release, PS2 ID **`SLUS-20770`**. The port is built against that
> disc's executable:
>
> | File | SHA-1 |
> |---|---|
> | `SLUS_207.70` | `631e9d493094f78132704ef417b7a2115d2aaced` |

## Status

| Milestone | |
|---|:---:|
| Disc layout, executable sections and IOP modules mapped | ✅ |
| Whole program recompiled by bozo-recomp | ✅ |
| Library symbol map for the executable | ✅ |
| Port build (`rotk-headless`, `rotk`) linked against BozoEngine | ✅ |
| Boot, legal screen, movies | ✅ |
| Menus, text, HUD and stills drawn natively | ✅ |
| 3D: levels, characters, shadows, particles, trails | ✅ |
| Every level starts and runs (18, about 45 seconds each) | ✅ |
| Every level played from start to end | ⏳ |
| Memory-card saves: save, load, results, upgrades | ✅ |
| Co-op with two pads | ✅ |
| Widescreen and ultrawide, the HUD follows | ✅ |
| Video options and cheats, in F2 and in the game's Options screen | ✅ |
| Sound (EA's driver, compiled from the disc) | 🔧 plays; not yet judged by ear |
| Compared picture by picture with a console | ⏳ |
| Player's package and launcher | 🔧 |
| Linux build | ⏳ |

✅ works · 🔧 in progress · ⏳ not done yet. Online play is out of scope: the menu's entry answers that no network adaptor is
connected.

## Building

You need your own disc image. On Windows, from an MSYS2 UCRT64 shell with GCC, CMake and Ninja:

```bash
git clone https://github.com/TheBozos/The_Lord_Of_The_Rings_The_Return_Of_The_King_Recomp.git
cd The_Lord_Of_The_Rings_The_Return_Of_The_King_Recomp
scripts/extract_iso.sh "/path/to/your/disc.iso"   # the disc's files into game/ (checks the executable's SHA-1)
scripts/build_runtime.sh                           # builds rotk-headless and rotk
scripts/run.sh --frames 600                        # the headless runner
```

See [docs/RECOMP_NOTES.md](docs/RECOMP_NOTES.md) for how the port is made and what each stage found.

## Credits

Made by The Bozos (boubou666, Arzaroth) on [BozoEngine](https://github.com/TheBozos/BozoEngine), with
code adapted from their port of *The Third Age*, which shares this game's engine and file formats. *The Lord of the Rings: The Return of the King* belongs to its
publisher and developer; this project contains none of their files.

## License

MIT, for the files in this repository (see [LICENSE](LICENSE)). The game is not included.
