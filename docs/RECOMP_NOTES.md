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

## Next

1. Split code and data; carry TTA's names over; name the RPC calls.
2. CMake and headless runner from TTA's; module answers above; boot to the first idle.
3. AUDIOPF, movies, pads, memory card.
4. Graphics: static meshes and skins from TTA's converters and hooks; then the UI, which is new work.
