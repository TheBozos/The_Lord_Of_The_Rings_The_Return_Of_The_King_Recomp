<img src="docs/branding/rotk_banner.png" alt="The Lord of the Rings: The Return of the King, native PC port by The Bozos" width="100%">

<div align="center">

# The_Lord_Of_The_Rings_The_Return_Of_The_King_Recomp

**A native PC port of *The Lord of the Rings: The Return of the King* (NTSC-U, `SLUS-20770`), made by statically recompiling the game's PlayStation 2 code to C++. For Windows and Linux.**<br>
Built on [BozoEngine](https://github.com/TheBozos/BozoEngine), The Bozos' own toolchain: the game's EE code recompiled to C++, every library and kernel call it makes answered by native code. No PS2 hardware model at any level: no GS, VU, VIF/GIF, DMA, IOP or SPU2.

![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux-1b8cff)
![Compiler](https://img.shields.io/badge/compiler-GCC%20%7C%20Clang-1b8cff)
![Based on](https://img.shields.io/badge/based%20on-BozoEngine-17a35b)
![Status](https://img.shields.io/badge/status-playable%20natively%20at%2060%20fps-17a35b)

</div>

> [!IMPORTANT]
> No game files are included: no ELF, IRX modules, archives, audio streams, or code generated from them.
> You need **your own copy** of the North American release, PS2 ID **`SLUS-20770`**. The port is built against that
> disc's executable:
>
> | File | SHA-1 |
> |---|---|
> | `SLUS_207.70` | `631e9d493094f78132704ef417b7a2115d2aaced` |

## For players

1. Download the latest version from the [releases](https://github.com/TheBozos/The_Lord_Of_The_Rings_The_Return_Of_The_King_Recomp/releases/latest):
   `ROTK_Recomp-<version>-bozo.zip` for Windows, `ROTK_Recomp-<version>-linux.tar.gz` for Linux. The release page gives the
   SHA-256 to check, and what to install first on Linux (a compiler, FFmpeg and a few libraries). On a Steam Deck, or to
   install nothing, take `ROTK_Recomp-<version>-x86_64.AppImage` instead (below).
2. Extract it anywhere except Program Files, with about 15 GB free, and start **ROTK Launcher.exe** (`rotk-launcher` on Linux).
3. Select your own disc image, **Prepare the game** (once, on your PC), then **Play**.

**Steam Deck, or Linux without installing packages.** The AppImage is the same Linux version with the compiler and
everything else the build needs inside. Put it in a folder with about 15 GB free (on a Steam Deck, in Desktop Mode), make
it executable (`chmod +x`, or its Properties) and open it: it unpacks `ROTK_Recomp_Bozo/` beside itself, once, and starts
the launcher. For Gaming Mode, add the AppImage to Steam as a non-Steam game with `--play` as its launch options. It has
not been tried on a real Steam Deck yet.

The launcher is in English and French, and offers updates. [CHANGELOG.md](CHANGELOG.md) says what each version holds.

**What the port adds**, in the settings window (**F2**) and in the game's own **Options** screen, with the pad:

- **Video:** window or full screen, resolution, render scale, anti-aliasing, texture smoothing, a frame rate above the
  game's 60, and widescreen: 16:10, 16:9, 21:9, 32:9 and 48:9. You see more of the scene at the sides, the HUD moves to the
  edges (or stays in the middle), and the menus stay in the middle.
- **Cheats**, off by default: infinite health, infinite missiles, perfect attacks, more experience (x2, x5, x10), all levels
  and characters unlocked, and a light mist to see the ground on the Paths of the Dead (the original hides it too).
- **Quit Game**, a row in the main menu and in the pause menu, asks first and closes the game.

Also F5 / F7 to save and load a save state, F11 for full screen. Memory cards and settings are
kept under `%APPDATA%` (`~/.local/share` on Linux), outside the game's folder.

## Screenshots

All from this port, running natively in 16:9 unless noted.

| Helm's Deep: Gandalf among the Uruk-hai | The Paths of the Dead |
|---|---|
| <img src="docs/screenshots/helms_deep.jpg" width="420" alt="Gandalf in white with staff and sword before two Uruks, fires and smoke behind"> | <img src="docs/screenshots/paths_of_the_dead.jpg" width="420" alt="Aragorn on a rock in a dark cavern, ghosts glowing blue-green in the distance"> |

| The King of the Dead (in-engine scene) | The walls of Minas Tirith |
|---|---|
| <img src="docs/screenshots/king_of_the_dead.jpg" width="420" alt="A crowned skeleton in red robes raising a sword"> | <img src="docs/screenshots/city_walls.jpg" width="420" alt="Gandalf and armoured guards on a stone wall at night"> |

| The courtyard, 200 enemies to hold off | The Black Gate |
|---|---|
| <img src="docs/screenshots/city_courtyard.jpg" width="420" alt="Soldiers on the steps of a torch-lit courtyard"> | <img src="docs/screenshots/black_gate.jpg" width="420" alt="Aragorn fighting a robed enemy in green light, Gandalf glowing violet beside him"> |

| Cirith Ungol: Sam against an orc | The Crack of Doom |
|---|---|
| <img src="docs/screenshots/cirith_ungol.jpg" width="420" alt="Sam in a cloak facing an orc with a raised sword in a tower chamber"> | <img src="docs/screenshots/mount_doom.jpg" width="420" alt="Two hobbits on a ledge before a glare of lava, a crawling creature on the right"> |

| Against the Army of the Dead | Co-op on one PC, a health bar and marker each |
|---|---|
| <img src="docs/screenshots/army_of_the_dead.jpg" width="420" alt="Gandalf surrounded by dead soldiers wrapped in blue-green light under a bare tree"> | <img src="docs/screenshots/coop.jpg" width="420" alt="Two players marked 1P and 2P fighting orcs in the mist before a statue"> |

| Ultrawide (21:9): more of the scene, the HUD at the edges |
|---|
| <img src="docs/screenshots/ultrawide.jpg" width="860" alt="The same battle in a very wide picture, the health bar at the far left and the counter at the far right"> |

| The main menu | The game's Options, with two rows of the port's |
|---|---|
| <img src="docs/screenshots/main_menu.jpg" width="420" alt="The main menu: Single Player, Co-op, Options, Credits, Online, over a golden city"> | <img src="docs/screenshots/options.jpg" width="420" alt="The Options screen with Video and Cheats added under Difficulty"> |

| Video, driven by the pad | Cheats, all off by default |
|---|---|
| <img src="docs/screenshots/video_page.jpg" width="420" alt="The Video page: window, resolution, render scale, anti-aliasing, widescreen, HUD position, frame rate"> | <img src="docs/screenshots/cheats_page.jpg" width="420" alt="The Cheats page: infinite health, infinite missiles, perfect attacks, experience, unlock levels and characters"> |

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
| Every level played from start to end (all 17, by an automatic player with the cheats on) | ✅ |
| Every level played from start to end by hand, without cheats | ⏳ |
| Memory-card saves: save, load, results, upgrades | ✅ |
| Co-op with two pads | ✅ |
| Widescreen and ultrawide, the HUD follows | ✅ |
| Video options and cheats, in F2 and in the game's Options screen | ✅ |
| Sound (EA's driver, compiled from the disc) | 🔧 plays; not yet judged by ear |
| Compared picture by picture with a console | ⏳ |
| Players' packages for Windows and Linux, with a launcher | ✅ |
| Quit Game, in the main menu and in the pause menu | ✅ |
| Linux build (WSL Ubuntu 26.04, GCC 15): the game's memory identical to Windows' on six routes, its pictures within rounding | ✅ |
| AppImage that brings its compiler, for the Steam Deck and other Linux systems: starts, and its compiler works | ✅ |
| Building the game from a disc with the AppImage, start to finish | ⏳ |
| AppImage on a real Steam Deck | ⏳ |
| Linux on a handheld with SteamOS (Ryzen Z1 Extreme): one player reports that 0.1.1 plays great; not tried by us | ✅ |
| Linux on a real desktop, with a graphics card and sound | ⏳ |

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

On Linux, the same with GCC, CMake, Ninja, pkg-config, bsdtar (libarchive-tools) and the development files of FFmpeg, X11 or Wayland, OpenGL and your
sound system, and `ROTK_SYSTEM_FFMPEG=1 scripts/build_runtime.sh`.

See [docs/RECOMP_NOTES.md](docs/RECOMP_NOTES.md) for how the port is made and what each stage found.

## Credits

Made by The Bozos (boubou666, Arzaroth) on [BozoEngine](https://github.com/TheBozos/BozoEngine), with
code adapted from their port of *The Third Age*, which shares this game's engine and file formats. The AppImage is made by
BozoEngine's `tools/appimage`, after SylphiaWindy's AppImage of VP2S_Recomp (MIT). *The Lord of the Rings: The Return of the King* belongs to its
publisher and developer; this project contains none of their files.

## License

MIT, for the files in this repository (see [LICENSE](LICENSE)). The game is not included.
