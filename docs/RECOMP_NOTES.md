# The_Lord_Of_The_Rings_The_Return_Of_The_King_Recomp: notes

How the port of *The Lord of the Rings: The Return of the King* (NTSC-U, `SLUS-20770`) is made, stage by stage, and what
each stage found. "TTA" is The Bozos' port of *The Third Age* (`SLUS-21027`). Addresses are of `SLUS_207.70` unless said
otherwise. The first sections (to "Trial recompile") come from reading files, before anything ran; the rest from the running port.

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

Still open: the script and event formats, and `coll` (the game reads them itself; the port does not need them). No screen
filter was found by walking the VIF chains of every level.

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

## Game state and levels

- gp-0x3074 holds the state (requested gp-0x3078, previous gp-0x3070): 0x1d and 0xb at boot, 0x12 the opening film, 0xc the
  title, 0x11 the main menu, 0xa the one-player and co-op menus, 7 load, 4 the level map, 1 character select, 0 in play,
  0xd05 paused, 0x1770 options from pause, 5 options from the main menu, 0xd06 exit to menu, 2 results, 3 upgrades, 6 save,
  0x18 a film between levels. Evidence: traced each frame (`ROTK_STATE_TRACE=1`). 0x1f9450 enters a state, 0x24e190 maps them.
- 0x1f61c0 handles events (table 0x295900); 0x1f6658 ends a level: 1 won, 2 lost. 0x1f8930 starts a new game.
- Level number gp-0x30dc (previous -0x30d8), characters gp-0x30ac and -0x30a8, number of players gp-0x3098, scene path
  gp-0x3120. Levels: 0 Hel01, 1 Pat01, 2 Pat03, 3 Min02, 4 Pel02, 5 Bla01, 6 Ise01, 7 Min00, 8 Min04, 9 Osg01, 10 She01,
  11 Cir00, 12 Cra01, 13 Fro03 (the front end), 14 Cir01, 15 Pat02, 16 Pal01, 17 Pal02.

## 3D

- RC (render context) = **(gp-0x7abc), DS (draw state) = *(gp-0x7af0): time +0xb10 (vblanks / 29970), bias +0xb14, fog +0xb2c
  and FOGCOL +0xcf0, blend weights +0xbac.
- 0x174460 renders a level's tree. A node is 0x54 bytes: +0 record, +0x10 child, +0x14 sibling, +0x24 instance, +0x50 drawn.
- Skins: context G = *(gp+0x3718). Shadows are drawn from the low-detail section; G+0x164 scales their sweep.
- Glows and particles: S = *(instance+4): +0x84 bit 2 attached (matrix +0x94), +0x88 depth, +0xa8 blocks, +0xc0 and +0xc4 the
  live count and first, +0xcc texture record, +0xd0 group, +0xec description (name +0x70), +0xf0 constants, +0x1f0 block
  pointers. Created at 0x148870, rendered at 0x1491e0, state at 0x1480f0.
- Moving models 0x14a330 and 0x14a1d0; weapon trails 0x20a880 and 0x20c490.
- Textures: level groups pass through 0x1721a0, characters' through 0x1fd300.
- Lights: 0x18c9c0 adds up the light boxes a character stands in (list 0x304210, 12 bytes an entry, count gp+0x4008; type at
  +0x10, half size +0x20, position +0x70, ten coefficients +0xe0) into character+0x1a0; 0x18b960 tests one box.
- A second light: G+0x160 (character+0x300) -> ten more coefficients, or 0. 0x17c580 turns them by the camera's view matrix
  (RC+0x10 -> +0x40) when the draw mode G+0x16c has 0x10000, and adds them to the first. On the character and upgrade screens
  it is all the light most characters get (their own is 0, outside every box). Evidence: the same save on the same screen in
  PCSX2 (`tools/pcsx2/pcsx2_run.py`), G+0x160 = 0x17306f0, the coefficients of the third box; without it the port drew the
  characters and the rings black, with it the pictures match. Without the bit both lights are turned by the clip matrix
  RC+0x260 (not seen in use).
- Which converted model a resource in memory is: by its header, then by the CRC-32 of 64-byte blocks of its geometry. With TTA's 512-byte blocks 17 small props (arrows, thrown weapons, Gandalf's second weapon) had no block left as on the disc, because 0x17fef0 turns a skin's offsets into pointers in place, and the first model with the same header was drawn for them (level 10 drew a model of PAT01). `ROTK_3D_TRACE=2` prints the score, the next best, and AMBIGUOUS on a tie. The one tie left (Cobj 10 / 11 and 12 / 13 of the same packs) has the same geometry; the textures come from memory.
- A skin's sections: kind 1 is geometry, kind 3 the table of the sections' names, 16 bytes each (0x20edb0 looks for it): `01` the body, `05` the shadow, `01SWORD`, `01SHIELD`, `01HELMET`... 0x20f6f0 turns the names into the visibility mask. The Uruk in the opening scene of level 14 (CIR01 scbm 12) has `01` and `05` only: it carries no weapon on the disc.
- The material name `default` gets an empty binding from the game itself (0x17fef0 compares its first 7 letters, string 0x2918a8). No pack has such a texture; where it is a model's only material and was measured (MIN02 13, CIR00 32, SHE01 11), the model is a dummy triangle a few hundredths wide.

## Wider pictures

- 0x146d40 sets the camera (TTA: 0x2111f8). `rotk_wide.cpp` widens its horizontal slope, and the culling planes at
  RC+0x548..0x564, which 0x173fe0 and 0x1741b0 read, with it. 0x1464e0 builds the corner planes; 0x221550, 0x221c10, 0x2205b0
  and 0x20c490 read the slopes.
- The HUD's pieces are grouped by what they touch, and each group moves to its side. Pictures that cover the screen are
  widened; menus stay in the middle. The players' markers ("1P", "2P") are HUD pieces placed over characters: 0x251c00
  projects them through 0x251e70, whose results tell the port which pieces must not move.

## Characters, health and the campaign

- Character C: +0x90 health, +0x7a 0x63 for a player, +0x78 type, +0x8c bit 2 dead, +0x660 player index, +0xd0 its statistics P
  (+0x48 most health, +0x4c damage to come, +0x68 missiles, +0x6a most missiles). The players' characters: gp+0x4638 (0x1bace0).
- 0x198c90(C, damage, attacker) deals damage; difficulty scales it through 0x1f9010 and 0x1f9040 (table gp+0x4250).
- Attack meter: gp+0x4180 + player * 0x54 (0x198c60): +4 its value, 0 to 100, +0x10 to +0x18 its thresholds, +0x4c the time left
  in perfect mode. 0x199590 gives its level, 0x1995f0 its loss when hit, 0x1996c0 its decay.
- Campaign: three records of 0x988 bytes at 0x30e650, the third the one being played. A character's block is +0x244 +
  character * 0x3c. Fields by number (table gp-0x3430): 6 level, 7 experience, 8 experience to spend, 11 to 14 kills by quality,
  18 rank, 19 difficulty, 20 shared experience. Read 0x1f5570 and 0x1f56d0, written 0x1f5ab0 and 0x1f5c10. 0x199b30 awards a kill.
- Unlocking: 0x25a7e0 answers "everything unlocked" (record 0x31a550, byte 0). 0x235d70 says whether a level is open to a
  character, 0x2357b0 whether it was completed.

## Actors, triggers and scripts of a level

Read in memory while a level was played by `tools/play/rotk_play.py`, and in the level packs.

- Actors are a linked list: head gp+0x4654 (0x2adac4), next +0x60, previous +0x64. Actor: matrix +0x00, place +0x30, +0x74 its id
  (its name is in the pack's `Cnam`), +0x78 type, +0x7a team (99 players, 98 companions), +0x90 health, +0x8c flags (0x1 hidden, 0x2 cannot be
  hurt: 0x19bed0 tests it before dealing damage).
- The camera the stick is measured against is the matrix at 0x2ac1a0 (its first row is the camera's left): steering by it goes
  where intended in every level; steering by the drawing camera (RC) does not in levels 1 to 3.
- `Cact` lists a level's actors: size, id, class, place at +0x10. Classes: 1000 spawner, 2100 target, 2701 counter, 2703 timer,
  2800 trigger, 2801 a trigger with a light on the ground (an action), 10 ladders and ropes, 17 catapults and ballistas, 27 cranks and bells.
- Triggers in memory: a record holds the callbacks 0x1e5260 (inside) and 0x1e5770 (outside) at +4; place +0x20, radius +0x30, and
  *(record+0x10) points to the trigger: +0x08 above 0 when on, +0x20 flags (bit 0 off, 0x10 needs the action button), +0x24 class,
  +0x26 whom it answers (0 type, 1 id, 2 team), +0x28 which, +0x38 the frame it last fired.
- `RPNS` holds the compiled scripts as words: 1 and a float, 2 and a string, 400 sends a message, 500 sends it after a delay. A message
  is target, kind, message, arguments. To the game (kind 2000): "1 1" wins the level, "1 0" loses it, "47 n" sets restart point n,
  "8 n / 13 1 / 0 0" goes on to level n (King of the Dead -> Paths of the Dead's end, Cirith Ungol -> its last fight). 100 a spawner on or off, 1500 502 a trigger.
- `coll` holds the ground: triangles of 96 bytes (three corners, a box, the normal at +0x50), their place at +0x6c, their number at +0x70.
- State (gp-0x3074) 0 play, 2 results, 3 upgrades, 6 save, 0xd30 and 0xd33 the mission was lost, with its question.

- Trigger flag 0x100 (+0x20) asks for the kick (circle): `CHladTrig01` of Top of the Wall fires with circle from any side, with no other button.
- Ladders (type 10): +0x100 the start, +0x110 the step, +0x120 the exit, +0x130 the top rung; the stick is held all the way. Flag 0x4000 is
  normal on them. The message "63 0" to an actor puts it away.
- The charged shot (L1, about 20 frames, then cross held 60): 100 damage where a plain arrow does 20 (measured on the Witch-king).

### What each level asks for

From the scripts and from playing them. Level numbers are the game's (gp-0x30dc).

- 3 Minas Tirith courtyard: catapults (`V_trig_cat_*`) on the troll and towers, the elephant's plates (type 81) then its body (79); five turns in
  a row of `V_trig_GateWinchA_1`, the oil (`vtrig_oil_*`) being poured first; then down the ladder and out.
- 4 Pelennor Fields: Merry (type 87) and Eowyn (70) must live. The Witch-king (100000 health) is beaten at 99625. He hovers about 410 frames, then
  strikes; 100 damage in that time sends him off for about 3400 frames. Elephants: the shields (81), then the body (79), before they get through.
- 5 Black Gate: the Mouth of Sauron first, then the champions (six count), with the companions kept alive.
- 0, 1, 2, 8, 16, 17: fighting and walking on are enough.
- 6 Road to Isengard: at the dam the Ent (type 80) works on `DamStrut` (type 81, 12000 health) while few attackers are about him; keep them off.
- 7 Top of the Wall: kick the ladders down (`CHladTrig01` to `08`), 400 damage to each of `Siege01` to `04`, then the stairs down to the gate.
- 9 Osgiliath: `PushBellPad`, over the roofs, `GatePad` turned to the end, out to the east.
- 10 Shelob's Lair: a torch (type 15, R1 takes and throws) burns the web `WebBarrier_spider1`; Shelob is type 73 (320 health) while she fights, type 11 in
  scenes. On the wall only missiles reach her.
- 11 Cirith Ungol: `Retreat_Trigger` after 80 kills, `Ballista_trigger`, and the bridge falls 60 seconds later; goes on to 14.
- 12 Crack of Doom: Gollum loses 100 of 600 only when knocked off the edge.
- 14 Gorbag (type 61, 500 health): flag 2 is his guard; a war pike opens it for about 5 seconds.
- 15 King of the Dead (type 77, 1600 health): cannot be hurt while his archers live; goes on to 2.

### Every level played to its end

`tools/play/rotk_play.py` played each of the 17 levels in one run from its start to its win (results screen, or the next level), headless, with
infinite health, infinite missiles and perfect attacks (`--player` as below; 60 frames a second; "lost" counts missions lost on the way and
taken up again at the checkpoint). It shows that the port lets every level be finished; it does not judge difficulty, sound or every picture.
The player was still being improved between these runs, so a run today can take another way.

| Level | Pack | Player | Frames | Lost |
|---:|---|---:|---:|---:|
| 0 | Hel01 | 3 | 28,775 | 0 |
| 1 | Pat01 | 0 | 62,579 | 0 |
| 2 | Pat03 | 0 | 17,533 | 0 |
| 3 | Min02 | 3 | 80,299 | 0 |
| 4 | Pel02 | 1 | 22,316 | 0 |
| 5 | Bla01 | 0 | 34,437 | 1 |
| 6 | Ise01 | 3 | 84,084 | 0 |
| 7 | Min00 | 3 | 32,244 | 0 |
| 8 | Min04 | 3 | 34,855 | 0 |
| 9 | Osg01 | 4 | 26,776 | 0 |
| 10 | She01 | 4 | 108,280 | 0 |
| 11 | Cir00 | 4 | 48,319 | 0 |
| 12 | Cra01 | 5 | 30,730 | 0 |
| 14 | Cir01 | 4 | 17,208 | 0 |
| 15 | Pat02 | 0 | 29,042 | 0 |
| 16 | Pal01 | 3 | 77,091 | 0 |
| 17 | Pal02 | 3 | 127,843 | 0 |

## Cheats

`rotk_cheats.cpp`, off unless chosen, kept in `cheats.ini`: infinite health (0x198c90's damage is 0 for a player), infinite
missiles, perfect attacks (the meter stays full), experience x2, x5 or x10 (0x1f5c10, only inside 0x199b30), everything unlocked
(0x25a7e0 answers 1; the save is not changed). The game has no stamina. Checked on one fight, off and on: health 15 and 120 of 120,
experience 360 and 7,200, missiles 27 and 30 after one shot; and for both players in co-op.

## The game's own menus

- Options: 0x26de20 opens it, 0x26e440(button) handles keys, row at 0x31a550 + 0x38. 0x259ae0 runs the UI scripts' native
  commands, 0x24d150 opens screens.
- Fonts: manager *(gp-0x7ed4); a glyph is *(font + 0x10 + 4 * code): size, texture corners, advance, offset.
  Colours: 0x7f4cd9f3 chosen, 0x7f727272 plain, 0x7f333333 grey.
- `rotk_menu.cpp` overrides the pad update (0x137320) to put two rows, Video and Cheats, under Difficulty, and holds the buttons
  back from the game while one of its pages is open.
- The chosen row of the main menu (state 0x11) and the pause menu (0xd05; its "are you sure" page is 0xd06, mission tips 0x1772) is
  the record at *(0x2af700). Records are 0x220 bytes in a row: +0x74 bit 0 shown, +0xe0 and +0xe4 the place (y of 448, of 1 in the
  pause menu), +0x12c the text's name (mainMenuSingle .. mainMenuOnline, inGameReturn .. inGameExit; hidden ones follow:
  mainMenuPlayTrailer, mainMenuGbaLink, inGameWin, inGameRestart). Both menus wrap. "Quit Game" is drawn a row below the last one
  shown, and its Yes asks the host to stop at the next frame.

## Sound

Menu music measured at RMS -19 dB without clicks. In play the mix is hot (RMS -9 dB, 1.6% of samples at the ceiling): EA's driver
asks for those volumes itself (`ROTK_VOICE_TRACE`), so this is taken to be the console's mix. Not judged by ear.

## Linux build (27 December 2026, WSL Ubuntu 26.04, GCC 15)

- No source change was needed. `-DROTK_WINDOW=ON -DROTK_FFMPEG_ROOT=` (the system's FFmpeg, libavcodec 62), SDL3, Dear ImGui and
  wyrmyon from `build/bozo/_deps`. Configured and built in WSL's memory disk (`/dev/shm`): on the Windows drive's mount the
  configure alone was not done after 11 minutes, against 3.
- Against the Windows build, headless, the 32 MB of RAM at the last frame are identical on six routes: boot (1,500 frames), levels
  0 and 14 (2,000), a save state in level 0 (2,500), the co-op state (4,200), and Quit Game from the main menu, which stops both
  at frame 1,301. Save states made on Windows load on Linux.
- The window build, hidden, in lockstep (`ROTK_DETERMINISTIC=1`): 7 pictures (opening film, a level's film, levels 0 and 14)
  differ by 0.0 to 0.9 of 255 on average. NVIDIA on Windows, Mesa's llvmpipe on Linux.
- The package: `tools/make_release.py --linux` in WSL (the launcher is built there) makes `ROTK_Recomp-0.1.0-linux.tar.gz`, 16 MB.
  Unpacked in a folder with a space in its name, `rotk_build.py` built the game from the disc in about 10 minutes (the work folder
  in memory), and `game/play_rotk.sh` drew level 14 as the Windows build does (0.19 of 255) and closed through Quit Game. The
  launcher, off screen (`SDL_VIDEO_DRIVER=offscreen`, `--selftest <iso> --screens`), knew the disc and showed its three tabs.
- Not checked: a Linux desktop, a graphics card's driver there, sound, a gamepad. llvmpipe draws level 0 at about 10 pictures a
  second, which says nothing of a card.

## For BozoEngine's maintainers (0.7.106)

- A tail jump to an overridden function calls the original, not the override (seen at 0x1721a0's callers).
- D_CTRL is taken as a word only (above).
- An `ipum` size word that counts the bytes after its first 8 is read as the whole file (above).

## Checked (27 December 2026)

- Every level started and run for 2,750 frames at 16:9 in real time: no stop, 59.9 to 60 frames a second. Not played to the
  end: only Helm's Deep's first map was finished, by a script.
- Shapes 16:10, 16:9, 21:9, 32:9 and 48:9 in co-op: the HUD at the edges, the markers over their characters.
- 120 pictures a second with the game at 60.
- Co-op: new game, one character each, both pads, both players' cheats.
- The Options pages from the pause menu and the main menu. In the main menu the pointer is a glow, not a picture: it is moved
  where the particles are drawn (`moveMenuGlow`).
- Not checked: sound by ear; pictures against a console's.

## Loading (30 December 2026)

- The converted textures and meshes are read by background threads (`runtime/rotk_loader.h`) once the game has the resource
  in memory: a texture group at 0x1d0860, a mesh at 0x13ecd0. They were read by the game's thread in the first frame that
  drew them: 2283 ms on level 0 with nothing cached, 245 ms on level 9 cached (22 ms now).
- Sound over levels 4, 7, 9 and 11 (900 frames each, SDL's dummy device): the queue ran dry 54 times without this, never with it
  (its lowest 29 ms of 64). To repeat: `SDL_AUDIO_DRIVER=dummy ROTK_SLOW_TRACE=20 rotk --hidden --level N --skip-movies`.
- `ROTK_SLOW_TRACE=MS` prints the frames that took the game's thread longer, with the port's costs, and the sound queue's
  statistics. The 30 to 80 ms frames left during a load are mostly the game's wait for its disc stream (0x155300), not work.
- A player's report on 0.1.1: the scenery gone in most missions. Not reproduced. Taking a level's terrain files away gives that picture
  (characters on nothing), and 0.1.1 kept a failed read for the rest of the run without a word: `FileCache` now reads the file again
  each second, and both an unread file and an unknown mesh are in the log. Looked at and found sound: thirteen levels (4 to 12 and 14 to 17; 12 and 17 only their first minute) in real time at 60
  and 144 frames a second, deaths and restarts late in four levels, states loaded from one level to another.
- The flat pale mist of Pat01 is the game's: PCSX2 shows the same at the same place (-145, 4 to -131, -7). `ROTK_NO_GLOWS=1` leaves
  the particles out, to see what is under them.
- A player's report on 0.1.2: no floor while fleeing in Pat03 (level 2). Their log (7,444 s, no unread file, no unknown mesh) rules the file
  reading out there. On the bridges near the end ((-91, -33) to (-112, -36), the emitters `Mist01c` to `f`) the mist is a flat pale blue that hides
  the ground; PCSX2 shows the same there, with its software renderer: the game's own. Scenery also whole in the port when level 15 goes on to
  level 2, and in eight losses in a row at the level's start. Not looked at: losses at its later restart points, an AMD graphics card.
  The Light mist option (`light_mist`, with the cheats) thins blended `smoke*` particles in `drawGlow`: to 5 % what the level lays out
  (+0x84 bit 1), to 30 % the rest (the dust of falling rocks). Off, nothing changes.
- `DiscAhead` reads the disc image ahead of the stream into the system's cache. Its effect is not measured (a cold disc image).
- 0x1392f0, the packs' LZ, is native: the same bytes on every block of three levels (some 9,400), 2.8 times faster.
- Tried without effect: the engine's `cd.driveTime` off (the same sound length, the same leap of the EE clock in a load).

## To look at

- Options shows difficulty Easy when opened from the main menu after Exit To Menu, Normal from the pause menu. Possibly the
  game's own reset.

## Packaging findings (0.1.1)

- **AppImage**: `tools/appimage.json` pins the BozoEngine commit whose `tools/appimage` makes it; `scripts/make_linux_release.sh`
  runs in `.github/workflows/linux-package.yml` (by hand, and on `v*` tags). The Linux launcher is built with the AppImage's
  toolset, so it asks for glibc 2.28 at most; 0.1.0's, built on Ubuntu 26.04, asked for 2.43. `tools/make_release.py` refuses
  one that asks for more than 2.35.
- **IPU decoder**: the title screen and the other still pictures are IPU data. 0.1.0's Windows kit had an FFmpeg without the
  `ipu` decoder and parser, so they were black there and only there. `tools/make_release.py` refuses such a kit.
- **Not tried yet**: a full build from a disc with the AppImage, and the game on a real Steam Deck.
- **To do**: `tools/rotk_build.py` starts one compiler per processor thread whatever the memory; limit it by free memory.
