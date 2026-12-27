# The_Lord_Of_The_Rings_The_Return_Of_The_King_Recomp: notes

How the port of *The Lord of the Rings: The Return of the King* (NTSC-U, `SLUS-20770`) is made, stage by stage, and what
each stage found. "TTA" is The Bozos' port of *The Third Age* (`SLUS-21027`). Addresses are of `SLUS_207.70` unless said
otherwise. All of this is from reading files; **nothing has run yet**.

## The disc

- Executable `SLUS_207.70`, SHA-1 `631e9d493094f78132704ef417b7a2115d2aaced`. 185 files.
- Stripped, one loaded segment. Code 0x110000-0x277fc4, data from 0x278000 (VU microcode first). A plain recompile takes
  the data for code (5,820 "unknown" instructions), so the image must be split into code and data first.
- Compiler: Metrowerks CodeWarrior (`.comment` "MW MIPS C Compiler (2.4.1.01)"). TTA has no compiler string; its section
  layout looks like GCC's.
- SDK: libkernl, libcdvd, libdbc, libmc, libpad2 2.7.1; libgraph, libipu, libscf 2.7.0. TTA: 2.8.

## What is shared with TTA

| Part | Result | Evidence |
|---|---|---|
| Source family | same | TTA's strings hold `app_rotk/ChrCntl_EventsOut.c`, `app_rotk/SKA.c`; common LL*_Ps2, UStream, URes, RenderCtx_Ps2, Scene names |
| Machine code | 317 of 6,329 functions (5.0%; 5.1% of bytes) | `tools/rotk_match_tta.py`: exact 162, string 36, call graph 81, near 38. Nearly all SDK. Different compilers, so this understates the shared source |
| VU microcode | about 74% of TTA's instruction pairs present | static meshes 100%, skins 93%, glows 62%, shadow volumes 25%, others lower |
| Scene packs | same chunk stream, other compression | `Rdat` (own LZ, unpacked at 0x1392f0) in place of zlib `Ldat`: `tools/rotk_scp.py` |
| Meshes (`OBF ` 0x104, TTA 0x105) | TTA's reader works unmodified | all level packs + LOADONCE: 2,796 pieces, 61,781 batches, no warning |
| Skins | same batches, header 8 bytes shorter | section count +0x18, table +0x1c, no scale (TTA: +0x18 scale, +0x20, +0x24). 242 skins, 14,264 batches, 550,622 vertices, no warning with scale 1.0 (scale judged from model sizes only) |
| Textures (`TXF ` 0x210, TTA 0x212) | TTA's decoder works unmodified | 5,169 decoded without error; a sheet of 64 looked at, all sensible |
| Movies (`.PS2`) | same container | 0x1000 blocks "2GPM", 0xfc0 payload, MPEG-2 sequence header; same libmpeg strings |
| LIBSD, DBCMAN, DS2U_D, SIO2D, SIO2MAN, MCMAN, MCSERV | byte-identical | SHA-1 |
| AUDIOPF.IRX | same design, other build | below |
| UI | **not shared** | no EA Apt or Lua strings. Own resources `HUDs`, `font`, `txfg`, `subT`, `atbl`; UI_PageLoad.c, UI_CtlrState.c, Hud.c, UFont.c |

Still open: the script and event formats, `coll`, and the post filters.

## Scene packs

- `.SCP`: 0x10000-byte blocks of CTRL/SHOC/SHDR/SDAT/Rdat/FILL chunks. Level packs start with a STOC table (sections
  `initial_load`, `zone_*`, `igc_*`), then the scene, then raw ADPCM streams.
- `.SCO`: the same resource list, scene stored uncompressed, streams half the size. In PAL02 meshes, textures, animations
  are equal; Cact, sfx, evt, igc, shdr, coll differ in some bytes (`coll` in 3,742: unexplained).
- `.SCO` belongs to online runs: 0x1f7400 builds the level's file name and appends `.sco` when gp+0x26e0 is set, `.scp`
  otherwise; 0x14ba30 picks GlobScen the same way. gp+0x26e0 is set from `-online` (0x22d190). A table at 0x2a9e10 also
  lists 14 `.sco` levels; what reads it is not traced.

## IOP modules

Loader: 0x155730 (up to 10 tries per module); boot sequence 0x1558b0, called from 0x1809f0.

1. IOPRP271.IMG reboot; SIO2MAN, DBCMAN, SIO2D, DS2U_D; MCMAN, MCSERV.
2. Offline: USBD (**the boot fails if this load fails**), then NETCNF, INET, INETCTL, DEV9, SMAP and the like as a test
   for a network adapter. SMAP's result sets gp+0x26f1 (adapter present); the modules are passed to 0x1557f0 afterwards
   (taken to be stop/unload).
3. LIBSD, AUDIOPF (argument `SMALL` in online runs only).

Online runs load the network modules for good plus DRTYSCKF. LGAUD and VOIPF load from 0x155ee0 only with `-online` and
`-voip`.

- LGAUD: USB headset driver (exports `lgaud` 1.08, imports `usbd`; built 21 May 2003). Voice in and out, not game sound.
- DRTYSCKF: "Dirtysock" network library (imports inet, netcnf, inetctl; HTTP and modem strings). Same file as
  ONLINEFE/DSOCKF.IRX.
- VOIPF: voice chat ("EA VOIP 2.6"; imports lgaud and inet).
- **None of the three is needed offline.** The engine has no USB or network. Its `moduleLoaderWithArguments` hook can
  answer: USBD loaded, SMAP failed (no adapter).

AUDIOPF.IRX (79,056 bytes; TTA's 98,616): same imports less three sysclib calls, same thread and stream names
(SpuDmaThreadProc, RvbClearWorkArea, Stm_Prime/Start/Tick). Only 28 of 263 functions are identical (2% of the bytes).
It **keeps its symbol table: 304 function names** (Emi_*, Mas_*, Mic_*, Stm_*, Mov_*, DmaEE_*, DisEE_*). Plan: compile it
statically through the engine's native IRX path as TTA does. The SIF handshake is not checked yet.

## ONLINE.ELF and NTGUI.ELF

- ONLINE.ELF is the online front end (accounts, lobby, rankings, DNAS); it carries many names from a golf game. 0x22e550
  starts it: opens `cdrom0:\ONLINEFE\ONLINE.ELF;1` to see that it exists, shuts down, then LoadExecPS2 through 0x122388
  with `-opm` and a parameter string. Called from 0x1f61c0, 0x22e230 and 0x22e390.
- It goes back with `cdrom0:\SLUS_207.70;1`; the game reads `-online`, `-host`, `-voip`, `-level`.
- NTGUI.ELF is Sony's network configuration screen. Only ONLINE.ELF names it; the game never does.
- With no adapter (gp+0x26f1 = 0) 0x22e550 returns 0 before any of that ("You do not have a network card"; the UI has a
  `noNetworkCard` entry). So reporting SMAP as failed should make the online menu fail through the game's own path.

## Frame rate, pads, saves

- 0x144e00, the swap, waits for one `sceGsSyncV(0)` per frame with no second wait: a 60 fps design. To measure at run time.
- Pads: libpad2 + libdbc as TTA, option `-usePort2`. How the second player is read is not traced.
- Saves: `BASLUS-20770LOTRROTK`, `icon.sys`, `lotrrotk.ico` (0x14c420, 0x14ccc0, 0x14cde0).

## Symbols

`recomp/rotk_symbols.txt`: 290 names from the engine's matcher against three other ports' executables (exact 223, layout
51, calls 14, drift 2), 117 of the 278 the engine asks for. Reviewed names go to `recomp/rotk_symbols_reviewed.txt`, each
with its evidence here.

## Trial recompile (engine 0.7.106)

6,491 functions, 419,775 instructions. Not translated besides data taken for code: pmadduw x1, pdivuw x2, vrget x1, and
the TLB instructions.

## Boot to the main menu

- Legal text (frames 0-310), the `LOGOS` reel, the film `HELMFMV1`, then **the first level, not a menu**: 0x1f8790 and
  0x1f85f0 choose between state 0x0b (the introduction) and 0x11 (the front end) by bit 2 of gp+0x273a, by `-online` and
  by `-bypassintro`; 0x1f9450 enters a state. A player gets to the main menu by Pause > Exit To Menu > Yes.
- `--game-option NAME` answers a switch of the game's own command line (0x154b10 looks it up in {name, value} pairs at
  0x2c0e88, count 0x2c1088). `bypassintro` goes to the "load game / new game" screen.
- Movies: 0x208f20 says whether a movie may be skipped, from the table 0x2a67c0 ("LOGOS" 0: never). `--skip-movies`
  answers 1 for all. The button is **Cross**: 0x207fb0 tests every bit but bit 0 (mask 0xfffe), and Start is 0x0001.
- Pads: 0x137320 updates two records at gp+0x10a0 (0x28 each: sticks as floats, buttons +0x10, the update before +0x12).
  0x137810(pad, mask, kind): 0 held, 1 up, 2 pressed, 3 released. Bits: Start 0x0001, Up 0x0100, Down 0x0200, Cross 0x2000.
- 0x24e3c0 is the menus' input: buttons first, then the left stick, each its own event to *(gp-0x54c) (0x24ee20; event 2 =
  down). BozoEngine's pad *scripts* push the stick along with the D-pad, so a scripted `DOWN` moves twice here: scripts
  use `LDOWN`, `LUP`... A gamepad's D-pad and the keyboard do not do that.

## D_CTRL by bytes

The scratchpad packet writer (state *(gp-0x7bb0): two 8 KB halves, sent by the from-scratchpad channel) turns D_CTRL's
MFIFO bits off with a byte load and store of 0x1000e000: 0x13bc80, and inlined in 0x13bfb0, 0x13c470, 0x13c9b0, 0x13cef0,
0x13d3e0, 0x13d960, 0x13f420. Engine 0.7.106 takes that register as a word only and stops ("unhandled device read").
`tools/rotk_prepare.py` makes the 16 instructions word accesses in the recompiler's input; the same bits are written. To
drop when the engine takes the byte form.

## 2D

- Draw state *(gp-0x7af0), {value, register} pairs: ALPHA +0x6e0, SCISSOR +0x6f0, ZBUF +0x700, FBA +0x710, TEST +0x720,
  FRAME +0x730, XYOFFSET +0x740, CLAMP +0x750, TEX0 +0x780, TEX1 +0x790, PRMODE +0xc80, TEXA +0xca0; dirty bits +0xd00,
  flush 0x140e40. Evidence: the register numbers beside the values.
- 0x13f7e0(prim, xyz, rgba, st, n) draws immediate primitives (TTA's 0x218910). 0x1477e0 is the frame clear.
- Texture groups are TTA's format; 0x1d0930 and 0x1d0790 send one to video memory. `tools/rotk_textures.py` converts all
  of them (436 groups, 3,930 records, 1,987 pictures); the runtime finds a group by a hash of its pixels.
- Fonts: 0x1343e0 makes one; 0x134e90 starts a packet, 0x1350b0(font, text object, string) appends glyphs, 0x135b50 ends
  it. The runtime takes the glyphs at 0x135b50: 0x1350b0 calls itself for shadows, and an override is left at a
  recursive call's return (BozoEngine's kernel.md, 3b), which lost the text and kept the shadows.
- Stills are `ipum` pictures whose size word counts the bytes after its first 8; BozoEngine 0.7.106 reads it as the whole
  file and drops the end code. `showStill` corrects the word in a copy.

## Checked (27 December 2026)

- Headless from the main menu: 11,000 frames idle, and each of the five entries for about 1,350 frames: no stop.
- Window at real speed on the main menu: 60.0 frames a second, no picture over 20 ms.
- Not checked: sound by ear, saving and loading on the memory card, co-op past its first screen.
- To look at: Options shows difficulty Easy when opened from the main menu after Exit To Menu, Normal from the pause menu.
  Possibly the game's own reset. Depth-tested effects are drawn over the 3D scene until that scene exists.

## Next

1. 3D: static meshes and skins, from TTA's converters and hooks.
2. The memory card: new game, save, load.
3. Sound by ear; co-op with two pads.
