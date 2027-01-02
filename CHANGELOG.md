# Changelog

All notable changes for players. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org/).

## [Unreleased]

## [0.1.3] - 2027-01-02

### Added
- Light mist, a switch with the cheats (F2, and the game's own Options screen), off by default: thinner mist, smoke and dust, to see the ground on the Paths of the Dead and in the escape from them. The original game hides it in the same way.

## [0.1.2] - 2027-01-01

### Fixed
- A part of the scenery whose file could not be read at that moment (held by another program, or a drive that was away) stayed missing until the game was restarted: the characters walked on nothing. The file is now read again until it can be, and the game's log names it. This may be what a player saw in 0.1.1; it has not been confirmed.
- The build now stops with a message when a part of the scenery cannot be converted from the disc. It went on, and the game had a hole there.
- For developers: `--remote` has a command that wins the level.

## [0.1.1] - 2026-12-30

### Added
- **An AppImage for the Steam Deck** and other Linux systems, `ROTK_Recomp-<version>-x86_64.AppImage`: the Linux version with the compiler and everything else the build needs inside, so nothing has to be installed. It unpacks beside itself once, then opens the launcher; with `--play` it starts the game, for Steam's Gaming Mode. The AppImage starts and its compiler works, but building the whole game with it, and a real Steam Deck, have not been tried yet. After SylphiaWindy's AppImage of VP2S.
- Every level has now been played from its start to its end, by an automatic player with infinite health, infinite missiles and perfect attacks. Nothing in the port stopped a level from being finished.
- For developers: `--remote`, by which another program plays the headless game, and the automatic player itself (`tools/play`).

### Fixed
- The characters you can choose were black shapes on the character screen, and on the upgrade screen. They are lit, as on a console; the locked ones stay dark.
- The game stopped for up to a second when a level began, and the sound broke up with it: the port's textures and models are now read ahead, in the background.
- Windows: the picture behind the title screen, and the game's other still pictures, were black in the downloaded version.
- The dotted line above the leaf in the menus is gone.
- Linux: the launcher only started on the newest distributions (it asked for glibc 2.43). It now starts from glibc 2.28 on: Ubuntu 20.04, Debian 11, SteamOS and anything newer.

## [0.1.0] - 2026-12-27

The first version. Built on your PC from your own copy of the North American disc (SLUS-20770).

### Added
- The game runs as a native program at 60 frames a second: menus, films, all the levels, saving and loading on memory cards kept on disk.
- Co-op for two players on one PC, each with a pad.
- Video options, in the settings window (F2) and in the game's own Options screen: window or full screen, resolution, render scale, anti-aliasing, texture smoothing and a frame rate above the game's.
- Widescreen: 16:9, 16:10, 21:9, 32:9 and 48:9. You see more of the scene at the sides, the HUD moves to the edges, and menus stay in the middle.
- Cheats, off by default, in F2 and in the game's own Options screen: infinite health, infinite missiles, perfect attacks, more experience (x2, x5, x10), and all levels and characters unlocked.
- Quit Game, in the main menu and in the pause menu: closes the game after a confirmation.
- Windows and Linux.

### Not there
- Online play. The menu's entry answers that no network adaptor is connected.

### Known
- Every level loads and runs, but not every level has been played from start to end yet, and the sound has not been compared with a console's. Please report what you find.
- The Linux version was tested in WSL (Ubuntu 26.04) only, without a graphics card or sound.
