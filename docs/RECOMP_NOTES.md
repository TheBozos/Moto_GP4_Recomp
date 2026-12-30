# Moto_GP4_Recomp: notes

How the port of *MotoGP 4* (NTSC-U, `SLUS-21159`) is made, stage by stage, and what each stage found. Written as the work goes.
Addresses are EE virtual addresses in `SLUS_211.59` unless said otherwise. Every identification carries its evidence.

## Engine

BozoEngine **0.7.49** (released 2026-12-09 with the gaps this port met: native IRX pools and imports in 0.7.48, free-running timers and VPU-STAT in 0.7.49), pinned in `cmake/bozo_engine.json` and fetched into `BozoEngine/`
by `cmake/bozo_engine_fetch.cmake` (the TMB/Shinobido scheme); `-DBOZO_ENGINE_DIR=<tree>` builds on another tree.

## The disc (checked 2026-12-08)

- `SYSTEM.CNF`: `BOOT2 = cdrom0:\SLUS_211.59;1`, `VER = 1.01`, `VMODE = NTSC`. 51 files, 1.22 GB.
- Three EE programs, all with one `PT_LOAD` segment at file offset `0x1000`, vaddr `0x100000`:

| File | SHA-1 | Entry | What |
|---|---|---|---|
| `SLUS_211.59` | `a64e8122c28d984d5c3aaf504734266c1987fcc6` | `0x10026c` | the game (offline) |
| `NET.ELF` | `8b650ef2733ce582af08fedd3ce7bd2157c41267` | `0x10026c` | the game's online build |
| `NETGUI2.ELF` | `409935a1ece64542988b14d926938cd13ced70d8` | `0x10577c` | Sony's network configuration GUI |

- `SLUS_211.59`: stripped (no `.symtab`), 88 section headers, `.text` 0x23ec98 bytes. GCC C++ with exception tables **and
  RTTI**: about 300 mangled type names survive (`N3swg9ASContext...`, `N4Bike...`, namespaces `ym`, `nt`, `nk`, `Ng`, `tk`, `Id`,
  `tn`, `Map`, `Filter`, `An`, `fj`). A GCC vtable points at its `type_info`, which points at these names: the way in for
  vtable discovery (to do: scan `.data`/`.rodata` for vtables by their `type_info` word, feed every slot to `--entries`;
  JC2's `tools/find_code_pointers.py` does the generic half).

## How the game starts the other programs: `LoadExecPS2`

- Kernel stubs at `0x2ac940`..`0x2ac970` are `addiu v1,zero,N; syscall` for N = 4, 5, **6 (LoadExecPS2)**, 7 (ExecPS2).
- `0x2b6b20` is the SDK `LoadExecPS2(path, argc, argv)` wrapper: it calls `0x2b6990` and `0x2b6aa8` (the SDK's pre-exec
  clean-up), then tail-jumps to the syscall-6 stub `0x2ac960` (the failure path tail-jumps to syscall 4, Exit).
- Three callers, all in the game's front end:
  - `0x180740` (its address sits in a table at `0x5651d0`) and `0x181940` (same body, another table entry): both shut the
    game's systems down (`0x15bf20`, `0x1b7410`/`0x1b73d8`/`0x1b73e0`/`0x1b5ad8`, `0x2a70c0`, `0x2afd50`), then read
    `*(*(0x351650)+100)`: if it is 1, `LoadExecPS2("cdrom0:\SLUS_211.59", 1, {"2"})`, else `LoadExecPS2("cdrom0:\NET.ELF", 1, {"1"})`.
  - `0x181a20`: `LoadExecPS2("cdrom0:\NETGUI2.ELF", 2, {"cdrom0:\SLUS_211.59", "2"})`: the network GUI is given the program
    to come back to.
  - `NET.ELF` carries the same strings (`cdrom0:\SLUS_211.59`, `cdrom0:\NET.ELF`, `cdrom0:\NETGUI2.ELF`): the two game builds
    hand over to each other, with argv `"1"`/`"2"` saying where they come from (the reading of `argv` at boot: to find).
- `NET.ELF` (6 MB) is the whole game built with online play; `NETGUI2.ELF` is the network settings. Neither is
  translated (online is out of scope).
- The game's `main` (0x100238 -> 0x100118, called by crt0 with the SetupThread args block at 0x5a8740) reads only
  `argc >= 2 && argv[1][0] == '1'` and gives that flag to 0x1004c0. The returns to the game pass `"2"`, so coming back
  is a plain boot: BozoEngine's SetupThread leaving argc at 0 gives the same.
- **Port:** 0x2b6b20 is answered natively (runtime/mgp4_port.cpp). A LoadExecPS2 of `SLUS_211.59`, `NET.ELF` or
  `NETGUI2.ELF` boots the game again in the same process (runtime/mgp4_main.cpp: a new FreeHost, EE and registry per
  boot; `mgp4::resetForBoot` first puts the GS reader, VU1, the IOP modules' host, the EE servers and the movie player
  back to power-on). The window stays and says "Online play is not available". `MGP4_NO_REBOOT=1` ends the run
  instead. Checked: Internet (`NET.ELF`, argv `"1"`) and Network Configuration (`NETGUI2.ELF`, argv
  `"cdrom0:\SLUS_211.59" "2"`) both boot the game again; after the second, the race route plays from the boot to a race.
  Pad scripts count frames from each boot. In-memory cards (test runs) are new after a reboot; a played game's cards are
  on disk.

## IOP side

The game loads modules from `cdrom0:\MODULES\%s.IRX` (format string at `0x532b60`, used at `0x100a60`), by a name table at
`0x532ad8`, loader around `0x1007f8`..`0x1009b4`:

`SIO2MAN MTAPMAN PADMAN USBD(conf=2048) MCMAN MCSERV NUFILE LIBSD NUSOUND NUSNDSTR(thpri=9 maxstream=2206...) LGAUD`

and `IOPRP310.IMG` / `DNAS310.IMG` by name (`0x532ac0`). `SDRDRV`, `MODHSYN`, `MODMIDI`, `EZMIDI`, `USBKB`, `LGVID` and the network
modules are only named in `NET.ELF` / `NETGUI2.ELF`: **the offline game does not load them.**

What each non-SDK module imports (parsed from the IRX import tables; no module has a `lui 0xbf90`/`0xbf80`, so **none touches
SPU2 or DMA registers directly**, everything goes through libsd/cdvdman/ioman and the kernel):

| Module | Exports | Imports (library[ordinals]) | Reading |
|---|---|---|---|
| `NUFILE` | `nuFile` | cdvdman[6 7 8 10 11 28] ioman[4..8 10..16 26] sysmem intrman loadcore sifcmd[14..24] sifman[32] stdio sysclib thbase thevent thsemap **thfpool[4 5] thvpool[4 5 7 9]** | the game's file server (disc reads, `MOTOGP.DAT`) |
| `NUSOUND` | - | libsd[4..11 17 18 20 23 26] sifcmd sifman thbase thsemap timrman | the game's sound driver |
| `NUSNDSTR` | - | **nuFile[4 5 10 12 13]** libsd[5 10 17 19] sifcmd sifman stdio sysclib thbase | stream player (`BGM_NPS.BIN`, `CHEERNPS.BIN`), reads through NUFILE |
| `LGAUD` | `lgaud` | **usbd** modload sifcmd sifman thbase thevent thsemap ... | a USB audio device driver (headset, for online voice) |
| `LGVID` | `lgvid` | **usbd** ... | a USB video device driver (camera); `NET.ELF` only |

Engine coverage (BozoEngine 0.7.47, updated for 0.7.49; `runtime/native/compiled_libraries.cpp`, `docs/native-irx.md`), for the native-IRX path:
- covered: libsd (all imports go to the native libsd), sifcmd, sifman, thbase, thevent, thsemap, timrman, intrman, loadcore,
  sysmem 4/5, module-to-module exports (NUSNDSTR -> nuFile), cdvdman with `useNativeDiscFiles()`.
- were missing, now in the engine: `thfpool` / `thvpool`, `ExitDeleteThread`, `RotateThreadReadyQueue`,
  `sceSifGetNextRequest`, sysclib `toupper` / `tolower` / `strchr` (0.7.48: TheBozos/BozoEngine#285); a hard timer started
  with no handler (0.7.49: TheBozos/BozoEngine#287). The ioman ordinals beyond open/close/read/lseek are imported, not called
  so far.
- `LGAUD`: answer as loaded (no USB on the engine); voice chat is online-only.
- `--mute` does not call the audio provider, which also advances compiled IOP modules: with NUSNDSTR/NUFILE compiled the game
  would stall muted (as CoD's STREAM.IRX did). Headless runs use `--wav <scratch>` or a null sink, not `--mute`.
- `sceSifLoadModuleBuffer` only counts: if the game sends any module as a buffer (to check; the table above loads by path),
  do as CoD (`cod5_audio.cpp`): name it from the `.iopmod` bytes.

## Data files

| File | Size | First look |
|---|---|---|
| `MOTOGP.DAT` | 396,713,984 | zeros to `0x776`, then an **LZ-style compressed ELF** (`\x7fELF` with flag bytes `0xff` interleaved). The executable's `nuCPackFile`/`nuCPackPreload`, path `\MOTOGP.DAT;1`. TOC not found yet (in the ELF?). Whether that embedded ELF is code the game runs (an overlay, an IOP module) is **open**: decompress it first. |
| `GP4MOVIE.BIN` | 689,225,728 | `0x3fc0` at +8, `0x7507223d` at +0x10: a small header/TOC; libmpeg `PsIIlibmpeg 3100`, `nuMpeg.cpp` |
| `BGM_NPS.BIN` | 110,409,728 | `NPSF` headers (0x1000 bytes): stereo, interleave 0x800, 44100 Hz, a loop point, a name (`SELECT.wav`) |
| `CHEERNPS.BIN` | 2,465,792 | `NPSF`, mono, 8000 Hz |

Audio, checked against the disc (a window run's `--wav`, the menu route then a race):
- An `NPSF` stream's header is 0x800 bytes (the 0x1000 at +4 is not its size); its data, 0x800 left then 0x800 right,
  starts at +0x800. NUSNDSTR plays it on core 1's voices 23 (left, ring 0x5010) and 22 (right, ring 0x6010), pitch
  0xeb3, two 0x800 halves each, the loop flags set in IOP memory before each transfer (0x5697c: 6, 2 ... 2; 0x56a28:
  2, 2 ... 3). The menu music (SELECT.wav) comes out sample for sample as the disc's (correlation 0.999 both
  channels), the race's (BGM02) the same; menu sounds play on their presses.
- In a window run the host holds the sound to the PC's clock (FreeHost::holdToHostTime): the game's 59.94 Hz frames
  give 0.1 % more sound than a 60 Hz host lives (squeezed, a steady drift in a recording), and a load's leap of the
  game's clock is skipped with a cross-fade (2 to 34 ms at a menu's confirm). Both are the engine's, not the game's.
- The race's grid (engines at full) saturates now and then (0.3 % of its samples), as the SPU2's mix does.

## The interpreted UI layer

`swg::ASContext<stx::lwallocator<char,0>>` with `MovieClip`, `MovieClipHandler`, `KeyHandler`, `MathHandler`, `SoundObject`,
`Array`, `Function`, `_root`, `gotoAndPlay`, `duplicateMovieClip`, `removeMovieClip`, and `An::CASContext<...>::SWGHandler`:
an **ActionScript (Flash-style) interpreter** for the menus/HUD, embedded in the game. It interprets bytecode from data; no sign
of code generated at run time (no writes to `.text`, no cache flushes found yet: to confirm when the recompiler reports run).

## Memory card

Save names: `BASLUS-21159System` (+ `/BASLUS-21159System/*`, `I*`), `BASLUS-21159R%02d`, `BASLUS-21159T%02d`,
`BASLUS-21159F%02d` (replays? time-trial ghosts? to read). `SYS_NET.ICO`/`ICON.SYS` in `CNF/` belong to the network config.

BozoEngine's libmc answers the cards; the port only chooses where they live. A played window run keeps them in the user
folder (`%APPDATA%\Moto_GP4_Recomp\mc0`, `mc1`, or PS2X_USER_DIR); headless, scripted and hidden runs keep fresh cards
in memory unless given `--card-dir`, so tests never touch the player's saves (MGP4_MEMORY_CARDS=1: in memory for a
played game too). Checked: Options, Save / Load, Save, YES writes `BASLUS-21159System/` (the 72,232-byte system file,
`icon.sys`, `motogp.ico`, an `I...` file) and answers "Save completed."; a fresh boot on that card shows LOADING after
the title and goes straight to the main menu, the first-run questions skipped.

## Options and the other modes (checked 2026-12-09)

Walked with pad scripts from a state saved on the main menu (`--load-state`; `--pad-script2` gives player 2 a script):
- Options: Save / Load; Rider Data (name and nationality entry, gender, helmet with its 3D model, riding form);
  Controller Configuration (the layout table); Screen (race screen items, screen adjust with its brightness steps,
  screen type: see 16:9 below); Sound (volume bars, output). All draw.
- Single Player: Season (level, class text, Phakisa free practice), Time Trial (bike select, ghost list, the track),
  Challenge (the grid of 50, challenge 1 against Biaggi), Paddock (Shop: riders for sale and the purchase prompt;
  Theater: replay, movie and photo grids, locked on a fresh card; Garage: the 3D bike; History). Training (the
  instructor, the basic-controls lesson on its own track). Multiplayer: split-screen VS with two players.
- Found: Paddock failed after a state load ("native IOP call to an unbound EE RPC client"): NUFILE calls the game's EE
  server NUFE back on its file reads, and the port's native NUFE was made only when the game registered it at boot, so
  a state loaded at launch left it unbound. The port's state section now holds the EE servers (mgp4_sif.cpp,
  serializeSif) and makes them again on load.
- Training's restart: the sky fades to black a few frames before the rest (its mesh's colours fall to 0x020202) while
  scenery with sky painted in its textures stays lit, in steps. The sky is a mesh added by the frame's alpha (ALPHA
  0x58, FBMSK on alpha) after the scenery, then an alpha-only sprite resets the alpha. Not compared with a console.
- Internet and Network Configuration ask to save, then the game shuts its systems down (state function 0x180740, in
  the table at 0x5651a8) and calls LoadExecPS2 NET.ELF (or NETGUI2.ELF): the game boots again (see LoadExecPS2 above).
- The title's idle demo holds 60 fps, but for two short dips while it loads (see Frame rate below).

## Save states (checked 2026-12-09)

BozoEngine saves the EE, its memory, the kernel and libraries; the port's section (`mgp4`, runtime/mgp4_audio.cpp
installState) adds what it alone holds: the sound modules' IOP host, the native GS reader's local memory and registers
(gs::serialize: textures uploaded once, the frame buffers' places learnt) and VU1's and VIF1's state (vu1::state: the
race's programs are sent once). The last two existed but were not registered, so a loaded state kept the GS memory and
VU1 of the run it was loaded into. The game's EE RPC servers made native services (NUFE) follow. States saved before them end after the sound part (`sectionLeft`). No state is saved
while a movie plays (its decoder is not saved: the save is refused with "a movie is playing"), and a state loaded during
one closes the player. In a window F5 / F7 save and load slots in `%APPDATA%\Moto_GP4_Recomp\states`.

Checked, hidden runs, `--save-state FILE --save-state-at N`, then `--load-state FILE [--load-state-at N]`:
- A race (the race route, Cross held from 5200, saved at 6000) loaded at boot: the cycle counts at 6060, 6120 and
  6180 are those of the run that saved it, and the pictures at 6060 and 6180 are identical to the pixel.
- The Single Player menu (saved at 3300): the picture at 3400 identical.
- With movies on, a save at frame 600 (the intro) writes nothing; the race state loaded at 600 closes the intro and
  its frames at 6060 and 6180 are again identical.

## Boot to the title screen (2026-12-09)

What stood between the first frames and the title, in the order the boot met it. Nothing is emulated: each answer is a
native one, at the game's own function where it can be (`runtime/mgp4_port.cpp` and siblings).

- **NUFI / NUFE.** NUFILE binds the EE service `NUFE` (0x4e554645); the game registers it with `sceSifRegisterRpc`
  (0x2b0e90). `runtime/mgp4_sif.cpp` keeps the registration in BozoEngine's SIF table and runs the generated handler
  (0x28a960) on its own context inside an out-call; a `SignalSema` from inside it (0x28e5b4) is deferred to the
  out-call's end.
- **Module search.** `sceSifSearchModuleByName` (0x2b5ad8) answers from the loads recorded (`mcserv` found).
- **GIF packets.** A GIF packet is made pending after its kick (0x30e4b0); BozoEngine completes the transfer at the
  kick, so the packet is completed there (0x266e04) as the DMAC handler (0x267284) would have.
- **Movies** (`runtime/mgp4_movie.cpp`). The movie object (0x1b5130 starts movie n of the table at 0x568150: sector
  offsets in `GP4MOVIE.BIN`) is the only caller of the game's nuMpeg layer (decoder threads over libmpeg 3.1 that drive
  the IPU), through eleven functions (0x2b92ec..0x2b9f80), answered natively: BozoEngine's MPEG-2 decoder (FFmpeg)
  makes each picture, written into nuMpeg's buffer in 16 x 16 RGBA macroblocks, column by column, which the game's
  draw (0x1b5600) uploads and draws itself (so the staff roll's text still goes over it). "A picture is ready"
  (0x2b9c84) is answered yes on every frame one is held: the draw uploads and draws only then. The wrappers that
  reach nuMpeg by a tail jump (0x1b5470, 0x1b5498, 0x1b54c0) are answered too. Pictures are paced at two vblanks each.
  `GP4MOVIE.BIN`: 0x4000-byte blocks, a 0x40-byte header (+0 type: 0 video, 1 sound; +8 payload bytes; +12 set on a
  movie's last block). Movies 0..18 are the circuit previews (192 x 144, silent), 19 the intro (512 x 448), 20.. the
  staff roll and others; the sound (movies 19 on) is SPU ADPCM, 0x2000 bytes a block, 0x1000 left then 0x1000 right,
  44100 Hz (0x2b9ee4), resampled to the mixer's 48 kHz into the port stream. A window run plays them; a headless or
  scripted run skips them (its routes count frames from boot), and MGP4_MOVIES=1 / 0 forces either.
  Movies 20, 21 and 22 are the 125cc, 250cc and MotoGP championship endings, with the game's congratulations typed
  over them, and 23 the staff roll, with the game's credit lists scrolling over it. 24 to 30 are the other bonus
  movies. They play from a gallery's menu actions 95..106 (0x1a9f14..: movies 20..23, 19, 24..30), a menu the game
  unlocks later. MGP4_MOVIE_NUMBER=<n> plays movie n where the intro plays, for checking them: 20 to 23 play whole
  with their sound and text, and the game goes on to the title.
- **Temp textures.** 0x278f80 saves GS pages ("Temp Texture from GS size:%d page") with `sceGsExecStoreImage`, 64
  pixels wide, 60 pages at a time: answered from the GS reader's memory (`gs::storeImage`).
- **NUSOUND's delay** (0x52870 in the module: usec, prescale): a hard timer allocated, started with no handler and
  polled. The IOP clock does not move with the modules' work, so the delay is native and over at once. (The engine
  now lets a handler-less timer run free and answers a VPU-STAT read with 0: BozoEngine 0.7.49.)
- **VU0.** The game uploads one VU0 program through VIF0: the CNT block at .vutext 0x344b20 (MPG 256 pairs at 0, 103
  at 0x800) and the RET tag at 0x345690 (8 pairs at 0, the jump table). It calls entries 0x10 (0x132758), 0x20
  (0x132748) and 0x30 (0x250b00); `Bike::CFlagMan` uses it each frame. `tools/mgp4_vu0_gen.py` translates them to C++
  at build time (Registry::vu0Program), with VU0's data memory instructions (LQ / SQ / LQI / SQI / LQD / SQD / ILW /
  ISW / ILWR / ISWR / MTIR) added to the shared pair translator.
- **The card monitor.** Thread 4 (entry 0x295000, priority 24) checks both card ports in a loop while checks are on
  (`sceMcGetInfo`, `sceMcSync`). On the PS2 each check is an IOP round trip; natively it takes no time, the loop never
  yields the clock and the main thread waits for a vblank that never comes. Each check (its unlock, `SignalSema` from
  0x2950ec) is given 4 ms of EE time.
- **Frame end.** The main loops (`ym::CMainLoop`, `Ng::CVsyncFramingLoop`: virtual 0x260efc) wait on the semaphore
  the sync-V callback (0x260d98) signals, and never call `sceGsSyncV`. The engine's frame ends at that wait
  (`WaitSema` returning to 0x260f54), not at 0x260efc's entry: a thread that blocked there goes on in the generated
  code and never comes through the override again.

### Drawing

The game writes the DMA registers itself (no libdma). Traced with `MGP4_TRACE_DMA=<n>` (`runtime/mgp4_dma.cpp`):
the front end is PATH2 (VIF1 DIRECT) and PATH3 (GIF chains) only, no VU1 microprogram; VIF1 kicks at 0x30e1e0, GIF at
0x30e25c (normal) and 0x30e2e8 (chain). Each transfer is read as it starts and its GIF packets go to the GS reader
(`runtime/mgp4_gs.cpp`, EyeToy_Recomp's, renamed), whose primitives become BozoEngine renderer draws; the renderer is
switched on (`setEnabled`, `setPresentsAlone`) by the port. The front end draws with context 2, 512 x 448 (XYOFFSET
1792, 1824), from T4 / T8 textures with CT32 palettes in a temp area at block 0x2d80 sent every frame.
`MGP4_TRACE_PRIMS=<frame>` lists a frame's primitives.

### To the main menu (2026-12-09)

Pad input needed nothing from the port: BozoEngine answers libpad (PADMAN is not loaded natively) from the window's
devices or a frame-keyed script (`--pad-script FILE`). `scripts/routes/main_menu.txt` goes from boot to the main menu
on a fresh memory card: START at the title (frame 1000), then Cross on the three first-run questions (first time in the
series, auto-save, the time trial ghost's auto-save: each answered with the default, NO). The main menu shows by frame
~3000; the D-pad moves its highlight.

Four of libpad's functions were left unnamed by the symbol match (same shapes, no call or string to tell them apart),
and ran as the game's own copy of the library, reading a DMA area nothing fills: scePadInfoAct (0x2a7948),
scePadInfoComb (0x2a7a60), scePadSetActDirect (0x2a7d68) and scePadInfoPressMode (0x2a8068), named by hand from
their code and libpad's order (recomp/mgp4_symbols_reviewed.txt). Unnamed, the game saw no pressure-sensitive buttons
and never drove the motors. Named, it enters pressure mode (the twelve pressures read with the sticks) and sends the
actuators twice a frame through a race (scePadSetActDirect, BozoEngine's rumble to a gamepad). scePadGetButtonMask
(0x2a7f08) stays the game's: BozoEngine has no answer for it and the game was not seen calling it.
In a race Cross is the throttle and the left stick steers (`scripts/routes/race.txt` then Cross held and the stick
pushed: the bike leaves the grid, turns, and runs into the wall).

### A race: VU1 programs translated at build time (2026-12-09)

`scripts/routes/race.txt` goes on from the main menu: Arcade, MotoGP class, the Yamaha, Phakisa, the grid; the race
draws from about frame 5000. The 3D (menu bikes, the track, riders) is VU1 microcode: VIF1 MPGs load it, UNPACKs fill
VU1 memory, MSCALs run it, XGKICKs send its GIF packets. No VU is modelled: `tools/mgp4_vu1_gen.py` (BoF_DQ_Recomp's
generator, adapted) reads the executable's `.vutext` (0x33eca0-0x350e10, no symbols; vaddr = file offset + 0xff000)
at build time and writes one C++ function per program image (43 images; `vu1_350ddc` is data). At run time
(`runtime/mgp4_vu1.cpp`) an MSCAL picks the image whose words match micro memory at that address for the longest run
(images over 256 pairs come in MPGs at 0 / 0x800 / 0x1000 / 0x1800; small jump tables are loaded at 0 or 0x20 over
bigger images), and a branch out of an image goes on in whichever image is loaded there. Kicks reach the GS reader as
PATH1. `MGP4_VU1_STATS=1` prints per-frame counts; `MGP4_VU1_DUMP=<file>` writes micro memory on an unknown program.

Things that mattered:
- With TTE a chain tag's two VIF codes are the upper half of its qword; the stream keeps two NOP words for the lower
  half, or DIRECT's qword alignment slips by two words and swallows the next code (here the MSCAL 0x10 that sets up a
  program's registers, so its kicks were garbage: FRAME `b28e0e7eb2e250e3` and the like).
- Render targets (128 x 64 at FBP 0x1f0 / 0x1f4, a frame copy at 0x70) are sized from FBW and the scissor and forgotten
  after two frames; a FRAME with a width over 32 or a non-colour PSM is a stray write and not drawn.
- FBMSK is the renderer's colour mask (an RGB-masked pass writes alpha only); a draw writing the alpha byte writes
  its As. ATST NEVER follows AFAIL (KEEP drops the draw, FB_ONLY keeps depth, ZB_ONLY writes depth only), and AFAIL
  FB_ONLY with blending drops nothing (the road's layers). TEST.DATE is the renderer's destination-alpha test.
- The bike's shadow is drawn with DATE and FBA (each pixel darkened once, however its triangles overlap). The renderer
  tests DATE against a copy per batch, so such a run goes opaque into auxiliary image 9 against the frame's depth
  (2^16 of Z24 toward the camera: the road's first pass is a little nearer than the shadow's mesh) and is blended over
  the frame once when it ends.
- A texture in the alpha byte (PSMT8H, T4HL, T4HH) is not a 24-bit target's picture: the race copies its frame as CT24
  to FBP 0x70 over the road's T4HL textures (the road was the green of its second pass alone).
- SCISSOR clips each draw (the bike select's 3D, its depth reset and backdrop, stay inside its Display panel).
- Render targets: a draw into a buffer never shown goes into one of the renderer's auxiliary images 1..7 (the target's
  FBW x 64 by its scissor height, its own depth), and a texture starting at a target's first block samples that image
  (u, v in its pixels). The race and the bike select render their bikes' reflection maps so (128 x 64 at FBP 0x1f0 /
  0x1f4) and add them with ALPHA Cs x FIX + Cd, additive at any FIX (FIX 0x80 is 1.0).
- The shadow was missing in two runs before the render targets and the STQ fix landed, and in none of 21 runs since
  (each identical: one once-run of 2766 vertices a frame, the same pixels). MGP4_TRACE_ONCE=1 prints each frame's
  once-runs, to catch it if it comes back.
- STQ textures interpolate in perspective (Material::useQ with each vertex's Q); affine, the race's verges smeared.
- The title's idle demo (about two minutes on the title screen: studio shots of a bike, a helmet camera, a race):
  - ALPHA forms other than (Cs - Cd) x C + Cd go through the renderer's GS blend (Material::gsBlend). The helmet
    camera's visor draws Cd x As (0x89) to darken the picture at its edges; as a source-alpha blend it blacked the
    whole picture out.
  - A draw whose texture is the frame it draws into (TBP its FRAME's, 32-bit) samples the frame drawn so far
    (Material::sampleTarget, u and v in GS pixels): the demo's heat haze, a few hundred sprites sampling the picture
    under them a little shifted. Decoded from the GS's memory (which never holds the native picture), they were black
    blocks.

## Stages

1. Extract the disc (`scripts/extract_iso.sh`), check the executable. **Done 2026-12-08.**
2. Symbol map (`scripts/symbols.sh <reference.elf>...`): library names matched from other games' executables, then read by hand.
3. Recompile with bozo-recomp; vtables from RTTI as explicit entries; unresolved jumps and code inside data listed and handled.
4. Runtime: answer each kernel and library call the game makes; `LoadExecPS2` answered; first frame, then the title, menus, gameplay. **Title screen reached 2026-12-09**, a race the same day (above).
5. IOP: NUFILE, NUSOUND, NUSNDSTR through native IRX; the engine gaps above requested.
6. Native drawing and sound, movies, save states, memory cards.

## Probe tools

`tools/probe/`: `strs.py` (strings with vaddr), `xref.py` (lui/addiu pairs to an address), `dis.py` (a small
MIPS disassembler: REA has no MIPS lane on Windows), `irx.py` (IRX import/export tables).

## 16:9 (checked 2026-12-09)

- Screen Type 16:9 draws the race anamorphic: the same 640-wide picture, squeezed for a TV that stretches it. The
  settings routine (0x1b230c) copies the option to 0x430b6c (the race camera reads it at 0x232fe8 and 0x233b40; a
  second copy sits at 0x5a963c). Found by comparing RAM after confirming 16:9 and 4:3.
- **Port:** the window follows 0x430b6c each frame (runtime/mgp4_main.cpp) and shows a 16:9 picture while it is set
  (`bozo::app::setPictureAspect`), so the race comes out at the right shape. The menus are drawn for 4:3 and are
  stretched too, as on a widescreen TV. Captures (`--capture-frame`) stay the game's own 640-wide picture.
- Checked: Options, Screen, Screen Type 16:9, confirm, then Arcade at Phakisa: the switch logs at the confirm and the
  race runs in it. A state or a card that holds 16:9 brings the window to 16:9 on the next frame.

## Frame rate (checked 2026-12-09)

- A race cost 1.3 s of host time per 60 frames (about 46 fps), with or without the window: 60% of it in the
  translated VU1 programs, one (the image at 0x34a03c, the track and bikes' transform) a third on its own. Each of the
  hot programs reads the MAC or status flags somewhere (FMAND / FMEQ / FSAND), and the generator took every pair for an
  MSCAL entry, so any program with a flag read ran all of its arithmetic exact, with the flags.
- **Fix (tools/mgp4_vu1_gen.py):** from each flag read, back through the program's control flow (fall-throughs,
  branches after their delay slot, JR to every return point), past the 3 pairs a read cannot see, to the first
  flag-setting pair on every path: only those stay exact; the rest is the flag-free arithmetic (mgp4_vu1.h `fast_*`).
  The hot programs keep 5 to 8 exact operations each (3,275 fast ones in all, from 82). The flags read are the MAC
  flags' Z / S and the status S only (no sticky bits). A path that reaches an entry with nothing before it would see the
  last program's flags, as before.
- Now: a race costs about 600 ms per 60 frames headless (800 at worst, on the grid), and holds 60 fps in the window
  through a ridden lap; the idle demo holds 60 but for its loads. Race captures at 5600, 6400, 7600 and 8800
  (scripts/routes/race.txt) are pixel-identical to the exact build.
- **2026-12-10:** the race's start (the grid, the riders bunched) cost about 840 ms per 60 frames, with 12 to 17 frames
  in 2 s over 20 ms in the window. The VU1 and VU0 translations are compiled with `-march=x86-64-v2` (SSE4.2; no FMA, so
  the same results: the Time Trial lap's state is identical on all 13,000 frames): about 700 ms. The flag pipeline's
  slots are written only by the pairs exactly 4 back from a read (162 writes left; no measurable gain, kept). Still a few
  late frames at the start (heavier single frames); the rest of a race holds 60.
- **2026-12-13: the drawing thread.** Sampled over the grid's start (Arcade, frames 4750-5340): the translated VU1
  programs, VIF1's codes, the chains' walk and the GS reader were about half the game thread's time. None of it writes
  back to the game (VU1's memory and the GS's are the reader's own), so `mgp4_dma.cpp` now copies each transfer's words
  from RAM as it starts (the chain walked on the game thread, as RAM is then) and reads them in order on a thread of its
  own. The game thread waits for it (`drainDrawing`) at the frame's end (before the renderer's frame is taken), before
  a save state's GS and VU1 sections, at a reset and before the GS pages are read back (0x278f80). The movie flag
  (movie pictures are not the game's textures) travels with each transfer. `PS2X_FRAME_STATS` over the start, the game
  thread's work: 13 to 15 ms avg, 17 to 19 p95, 7 to 21 frames over 16.7 ms in 2 s before; 8.4 ms avg, 9 to 10 p95,
  0 to 2 over now. The Time Trial lap's state is the same on all 13,000 frames, its captures identical, the intro and
  demo's texture dump the same 224 textures. `MGP4_DRAW_THREAD=0` reads on the game thread (comparison); the DMA
  traces (`MGP4_TRACE_DMA`, `MGP4_TRACE_TADR`) do too.

## HUD depth and the screen's size (2026-12-10)

- The race's HUD and pause menu are drawn at Z 0xFFFFFFFF with ZTST GEQUAL into the Z24 buffer. The GS clamps Z to the
  buffer's range; the renderer wraps it (24 bits kept), and the float of 0xFFFFFFFF is 2^32 anyway, so they came out
  farthest: behind the track, the rider and the stands (the minimap, the pause menu, the speedometer and the circuit
  bar; most visible in 16:9). `vertexKick` clamps Z to the context's ZBUF format (Z32: 0xFFFFFF00, the largest float
  under 2^32).
- The screen's size is learnt from SCISSOR_1 at a frame's end. The Arcade bike select leaves it on its Display panel
  ((280,88)-(488,343)), and the whole menu was drawn zoomed to 488 x 343, cut at Brake Assist. Only a scissor from (0, 0)
  counts now. `MGP4_TRACE_SCREEN=1` prints each new SCISSOR_1 and whether it is taken.
- The run's last line gives the frames drawn (the GS reader's count, which `MGP4_TRACE_PRIMS` uses).

## The demo's motion blur (2026-12-10)

- The title's demo (and its replays) blurs each frame in two halves of 224 lines: 8 sprites copy the screen it has just
  drawn (FBP 0, the only screen) into a 512-wide buffer at block 0x33a0, then about 50 sprites blend that copy back
  over the same half at 2, 5 and 8 pixels to the right, alpha 0x40, 0x2a...: a short sideways smear of the current frame.
- Three faults, each fixed in runtime/mgp4_gs.cpp:
  - A texture at a screen was always the previous frame. A screen already drawn into this frame holds the frame so far:
    sampled now as the renderer's main frame (source 0, frameAverage). As the previous frame the blur blended the last
    finished picture, its own blur included, back every frame: long stepped trails and a grey veil. (A screen not
    drawn yet this frame, as at the race's copy to FBP 0x70 before its clear, is still the previous frame.)
  - A target the screen's size (512 x 448) is drawn at the frame's size, the render scale's, not at 512 x 448: its copy
    came back as blocks.
  - A sprite sampling a frame or a target's image has its u, v moved back half a pixel: the GS reads a pixel's texel at
    the pixel's top left, the renderer at its centre. The upper half's last line read the unwritten line under it (the
    dark line across the middle) and the copies drifted a line a frame.
- Checked: demo frames 9120 to 16080 clean; the Time Trial lap's state identical on all 13,000 frames, its race
  captures unchanged.
- The riders went with the blur: their leathers, gloves and boots (TBP 0x3407, 0x3430, 0x34b1...) are uploaded each
  frame inside that blur buffer (0x33a0 to 0x41a0), after the blur is done. A texture inside a target was left out as
  the target's picture. Now each upload stamps the 8 KiB pages it writes, in one count with the targets' draws: a
  texture inside a target (not at its start) whose page was uploaded after the target's last draw is decoded as the
  game's texture. (Context 2 draws the riders, TEST 0x50000; a study switch `MGP4_SKIP_TBP=<hex>,...` leaves out
  draws by texture block, and `MGP4_TRACE_PRIMS` lines now end with SCISSOR, TEX1, CLAMP and FBA.)
- Left (ridden lap): the VU1 programs about 35%, EE code about 20%, the GS reader about 15%.
- Tools: the runner's frame print gives `wall=` (host ms per 60 frames). `MGP4_SAMPLE=FILE` (`MGP4_SAMPLE_FROM=frame`)
  samples the game's thread every millisecond; `python tools/mgp4_sample_report.py FILE build/bozo/mgp4-headless.exe`
  names the functions (MSYS2's nm on the PATH).

## Route bot (2026-12-09)

`scripts/route_time_trial.sh`: headless, from boot to a Time Trial at Phakisa (the route in its header) and a whole
lap ridden by an autopilot: the timing line crossed at frame 5830 and again at 12900 (a lap of 7070 frames, 1:57.8;
RD S-Yamada's trail image is 1:30.7), to frame 13000. It writes the race state at every frame and compares it with the
last good run's (`tools/mgp4_route_compare.py`): the runner is deterministic, so two runs agree on every frame and a
change to the port shows at the first frame that differs. Checkpoint pictures come from a second, windowed (hidden)
run.

What the bot reads (found by comparing RAM dumps):
- The riders: 21 of 0x7d0 bytes, the player first; each one's position (x, y, z floats, y up, about a metre) at
  0x4555e0 + 0x7d0 n. A copy of the player's at 0x450190 (4 units ahead). The player's speed in km/h (float): 0x687cc8.
- The trail image (the purple line of the chosen recorded lap, drawn on the track): built in RAM once the bike crosses
  the timing line, about 3 points a frame, a strip of 48-byte points from 0x15cd450 (left edge, right edge, middle:
  x, y, z floats in thousandths of a unit), 2.4 units apart, the whole lap from the line (1759 points, 4148 units).
- Two words differ between the player and every CPU rider (rider + -0x50: 1 / 2, + -0x4c: 2 / 1); writing the CPU's
  values to the player's (and those of four other such fields) does not hand the bike to the CPU.
- Not the line: the CPU riders' positions in an Arcade race crawl through the first hairpin and a stretch after it on
  every lap (their line there cuts across, and the bike following it ends on the grass along the walls); 0x463960
  (x, z in thousandths, from a 0x60-byte array) follows the trail image's rider for a while, then the player's bike.

The runner's tools for it (runtime/mgp4_bot.cpp, runtime/mgp4_main.cpp):
- `MGP4_TRACE_STATE=FILE` (`MGP4_TRACE_RIDER=n`): a line a frame: the player's position and speed, rider n's
  position, an FNV-1a hash of the riders' array.
- `MGP4_BOT=LINE` (`MGP4_BOT_FROM=frame`, `MGP4_BOT_LOG=1`): from that frame, Cross (throttle), Square (brake) and the
  left stick come from an autopilot; the pad script's other buttons pass. It steers by pure pursuit along LINE (the
  point 10 + 25 v units ahead, v in units a frame, heading from the last frame's movement; the stick 320 a radian)
  and keeps to a limit from the line's bend (`MGP4_BOT_BEND` sqrt(radius) km/h, default 10, 15 to 260, less
  `MGP4_BOT_BRAKING` km/h, default 2, a unit of braking ahead). On the trail image's line, 16 laps in 7070 frames
  within 16 units of the line; 19 and 22 run wider and are no faster.
- `MGP4_BOT_PRESSURE=0..255`: how hard the autopilot holds Cross. `MGP4_BOT_HOLD=<0-11>=<0-255>@<from>-<to>`: in those
  frames neither Cross nor Square, and that one of the pad's twelve pressures alone. Both for "Analog triggers" below.
- `MGP4_POKE=addr=value[@from-to],...`: a word of RAM written at frame ends (test cheats).
- The lines (`tools/mgp4_route_line.py`), made from the player's disc in the out dir, not kept in the repository: the
  CPU riders' (an Arcade race, CPU rider 2 from frame 8600), which takes the bike from the pit exit across the timing
  line; then the trail image's (`--trail`, from a RAM dump at frame 6700 of that run), which the lap is ridden on.

## The player release (2026-12-09)

YuGiOh_The_Duelists_Of_The_Roses_Recomp's scheme (from Shinobido_WOTN_Recomp, TMB_Recomp and Onimusha_Recomp), adapted:

- `Moto_GP4_Recomp-<version>-bozo.zip` (`tools/make_release.py`): the committed source (`git archive`: only committed
  files count), the pinned BozoEngine release (its `docs/` left out), an offline build kit (`tools/make_build_kit.py`:
  GCC, CMake and Ninja from pinned MSYS2 packages, `tools/build_kit_packages.json`; an embeddable Python; the SDL3 and
  Dear ImGui sources; a static FFmpeg with the MPEG-2 decoder only), MotoGP 4 Launcher, the licences, `README.txt`,
  `CHANGELOG.md` and `recomplauncher.json`. The kit's format and pins are DotR's unchanged, so a kit made for another
  BozoEngine port fits (`check_kit_pins`). Nothing of the game: the zip is audited for ELF, IRX, ISO9660 content, the
  disc's file types (.dat, .bin, .img, .cnf...) and disc file names. `source/release_files.txt` lists the source's files.
- `tools/mgp4_build.py`, the build driver: verify (the image's boot executable is `SLUS_211.59`, SHA-1 checked; .iso,
  or .bin/.cue through the engine's disc reader), extract (only what the build reads: `SLUS_211.59`, `SYSTEM.CNF` and
  `MODULES/NUFILE.IRX`, `NUSOUND.IRX`, `NUSNDSTR.IRX`, 5 files, 5 MB; no overlays, no disc patches), configure, tools,
  recompile, compile (`motogp4` only), stage. The same steps as `scripts/extract_iso.sh` and `scripts/build_runtime.sh`,
  resumable, with the line protocol the launcher and RecompLauncher read (`--progress-lines`). The staged folder holds
  `motogp4.exe`, `mgp4.elf` (CMake's prepared image, `mgp4_prep/mgp4.elf`), `mgp4_symbols.txt`, `disc.iso` (a hard
  link to the player's image on the same drive, else a copy), `mgp4_build.json`, `Play MotoGP 4.cmd` and
  `built_from.ini` / `built_<version>.ini`. Before configure it runs `tools/fresh_mtimes.py` (Recomp_Tools' portkit,
  copied) with `--root <release>/source --listing release_files.txt --state <out>/source_times.json --clamp <kit>
  --track <kit>/deps --built-marker <out>/build/build.ninja`: an unzipped release's file times never leave ninja
  looping or skipping a changed file.
- `runtime/mgp4_main.cpp`: a folder with `mgp4_build.json` takes `mgp4.elf`, `disc.iso` and `mgp4_symbols.txt` from
  beside the exe (the folder can move); `--symbols FILE`. A developer's build (no `mgp4_build.json`) is unchanged.
- CMake: `MGP4_GUI_SUBSYSTEM` (no console, the release's build), `MGP4_FFMPEG_ROOT` (the kit's static FFmpeg, handed to
  the engine as `BOZO_FFMPEG_ROOT`; without it the system's through pkg-config, as before). The movies need FFmpeg
  (`runtime/mgp4_movie.cpp` decodes with BozoEngine's MPEG-2 decoder), so the release's build requires it
  (`-DBOZO_REQUIRE_FFMPEG=ON`); a developer's build still configures without.
- The launcher (`launcher/`, a CMake project of its own): Duelists Launcher without its Mods tab (no disc patches here):
  Play, Settings, Maintenance; English and French; the update check and Update button (`tools/apply_update.py`).
  BozoEngine 0.7.49 moved the PNG writer the selftest uses to `runtime/render/png_write.cpp`.
- `recomplauncher.json`: the disc checked by `SLUS_211.59` and `SLUS-21159`; the dump this port is made with, 1,239,285,760
  bytes, CRC-32 6064a63d (MD5 9355597580c5b091661cd8c49cad39da, SHA-1 d9bb4666d57a86ddbba6ab985ea0e12e8a55c843; not
  compared with Redump yet).

Checked (0.1.0, made from a local test commit, not published):
- The kit: Shinobido_WOTN_Recomp's (`kit_version` 2, made 2026-12-01: GCC 16.2.0, FFmpeg 9.0.2, Python 3.14.10) matches
  every pin; no kit was built. `make_release.py --version 0.1.0 --kit <kit>`: 137 s (the launcher 90 s, the zip 43 s),
  137.5 MB, 8459 entries, 454 MB unpacked; `--verify-zip` clean; no machine path in the source but examples.
- Unzipped: the launcher's `--self-check` refuses a file of zeros ("not an ISO9660 disc image") and accepts the disc;
  `tools/check_toolchain.py` compiles and runs its probe with the kit alone.
- The kit's Python running `tools/mgp4_build.py` as the launcher does, from the disc: 309 s (verify and extract 0, configure
  73, tools 10, recompile 1, compile 225, stage 0.2), `motogp4.exe` 58.8 MB with no DLL beside it (FFmpeg static),
  `disc.iso` a hard link. The work folder 349 MB, the game folder 1.3 GB of which 1.2 GB is the linked disc image.
- The staged game, hidden: frame 1100 is the copyright and logo screen; moved to another folder with the build folder
  out of reach, it plays the intro movie (frames 2000 and 2600: the staff credits over the movie). `--mute` stalls at
  boot (frame 2, sceSifBindRpc: the compiled IOP modules advance only with the sound, as noted above), so the checks
  run hidden without `--mute` (a hidden window opens no audio device).
- Update: a second zip (the same version, a later commit) installed by the kit's Python running
  `tools/apply_update.py` over the built install: 16 s, build/ and game/ kept, the files in use (the kit's Python)
  set aside as `.mgp4-old` and deleted at the launcher's next start. `mgp4_build.py` again: `fresh_mtimes.py` restored
  2065 of the 2070 tracked files' times and dated the 5 changed ones now, but the whole game was compiled again (297
  s): apply_update rewrote every file of the kit too, so the compiler's own file times changed (the toolchain key and
  every header), as in DotR (its 0.1.0 -> 0.1.1 update rebuilt everything too). apply_update now leaves a file whose
  contents are the same untouched, its time too: the same zip installed again over the built install kept 7873 of
  7874 files (the one replaced: apply_update.py itself), and mgp4_build.py then skipped to an up-to-date compile (0.4
  s). The rebuilt game (before the fix) draws frames 1100 and 2000 byte-identical to the first build's; a third run with nothing changed skips every step (1 s).
- Not checked: the launcher's window by hand (its buttons, the progress screen), the update downloaded from GitHub
  (no release published), a .bin/.cue image, a non-ASCII install path, Linux.
- The update a player saw stop at 0% (0.1.5 to 0.1.6, 2026-12-28), and that left a 0.1.6 launcher over 0.1.5's source:
  "install" compared the 8,000 files just unpacked with the installed ones, 115 s without a line (Windows' antivirus reads
  each new file), having replaced the launcher, early in the zip. Killed there, that is the result, every time.
  apply_update now compares while it unpacks, writes only what changed (41 files) and moves source/release.ini and the
  launcher last; the archives have the kit first and those two last, for the script of 0.1.6 and before, which installs in
  that order: killed at the same moment it leaves 0.1.5 whole.

## Linux build (2026-12-11, WSL Ubuntu 26.04, GCC 15)

- No source change was needed: the port's and the engine's Windows code is all behind `_WIN32`. `build/linux`,
  configured with `-DMGP4_WINDOW=ON` and SDL3 / ImGui from `build/bozo/_deps` (no download), built at `-j 8` with
  `nice` and `TMPDIR` on D:. The scripts take `python` or else `python3` (`$PYTHON`, scripts/common.sh).
- Checked against the Windows build: `scripts/route_time_trial.sh` (`GAME_BUILD=build/linux`, the Windows run's
  lines and baseline) gives the same race state on all 13,000 frames. The window build's `--hidden` captures match
  within rounding (mean difference 0.2 to 0.8); three were taken one game frame apart (the lap timer a frame on), as
  the Windows run's own captures sometimes are.
- The package: `tools/make_release.py --linux` (run in WSL; the launcher is built there) made
  `Moto_GP4_Recomp-0.1.2-linux.tar.gz`, 11.4 MB. Unpacked, `python3 source/tools/mgp4_build.py --disc <iso> --out
  build --game game --jobs 8` built the game in 339 s, and `game/play_motogp4.sh` played the intro movie (FFmpeg)
  and the demo with its riders, 60 frames a second on Mesa's llvmpipe (hidden).

### The AppImage (2026-12-30)

- `tools/linux_release.sh` makes both Linux downloads in an Ubuntu 22.04 container; BozoEngine's `tools/appimage` (its
  docs/appimage.md) adds the compiler set, Python and FFmpeg. As TMB_Recomp does it. The port's part: `tools/appimage.json`,
  `kit/toolchain` in `tools/mgp4_build.py` (`use_linux_kit`) and in the launcher.
- The launcher of 0.1.2 to 0.1.7 was built in WSL on Ubuntu 26.04; 0.1.7's asks for glibc 2.43, which few systems have.
  make_release now refuses one over 2.39.
- A test build (128 MB, 431 MB unpacked) in an Arch container without compiler or network, as an ordinary user, through
  a FUSE mount, in a folder with a space and an accent: the launcher built the game (stopped at 40 % and resumed), played
  60 s and closed it, exit code 0; `--play` ran a "2 + AI" race of 9,200 frames, 21 riders, in software rendering. The
  built game asks for glibc 2.28.
- RecompLauncher unpacks an AppImage and follows the `recomplauncher.json` at its top (BozoEngine PR 458):
  `tools/check_recomplauncher.py`, from TMB_Recomp, runs its prepare step on the unpacked one. Not tried: a real Steam Deck, a graphics card on Linux, an update over an older folder.

## Texture packs (2026-12-13)

- The GS reader marks each texture it decodes as the game's art (`Texture::asset`) and hands it to the engine's
  texture dump (`PS2X_TEXTURE_DUMP`; index columns psm, tex0, texa). The engine then replaces assets from a pack
  (F2, Video). Player guide: docs/TEXTURE_PACKS.md.
- Not the movies: each picture is uploaded as a 1024 x 1024 CT32 texture (TBP 0x1c00), and a dump through the intro
  and the demo held 3,490 of them (14 GB). While a movie plays, CT32 / CT24 textures are not assets. A dump to frame
  9125 is then 224 files, 13 MB.
- Checked: the whole dump recoloured as a pack recolours the demo (96 replacements loaded, the movie untouched). The
  Time Trial lap's state is identical on all 13,000 frames.

## Languages (2026-12-14)

- SLUS_211.59 keeps the European build's language code. Its getter, 0x15b7e0, is a stub answering 0. Its four callers:
  - 0x1012b8: the text list, read once at boot. 0 is TextListUk, 1 Fr, 2 Ge, 3 It, 4 Sp.
  - 0x120fe4: the HUD's text textures, Panel_TextEn / Fr / Ge / It / Sp.
  - 0x109178: a new profile's country (USA, FRA, GER, ITA, SPA).
  - 0x1a3944: a per-language value (1, or 2 for French) at +0x491c of its object; not identified.
- The US disc's MOTOGP.DAT has all of these groups. The European disc (SCES_528.92, its group table at 0x3febc0, the
  same 1,489 groups) holds byte-identical TextListFr / Ge / It / Sp and Panel_Text* groups. Its English (TextListEn and
  TextListUk) differs, as do the menus' logo groups (MainMenu*, Startup), the trail images and some motions. So no data
  comes from the European disc. Its executable reads TextListEn for English; the US one reads TextListUk.
- `runtime/mgp4_options.cpp`: `language` in the user folder's `motogp4.ini` (en, fr, de, it, es), read by a played
  game (window, shown, no pad script). Headless and scripted runs take English. `MGP4_LANGUAGE` wins over the file.
  The override answers the language the boot began with, so a change applies at the next start.
- The window's MotoGP 4 tab (`runtime/app/mgp4_settings_ui.cpp`) and recomplauncher.json's `language` setting write it.
- Checked: hidden captures in all five languages, through the first-run questions, Single Player, the starting grid and
  a race's HUD. Translated: the dialogs, the menus, the grid and the HUD's POSITION. "LAP 1 OF 5", "mph" and the
  dashboard stay English in all five. The Time Trial lap's state is unchanged (English).
- Not checked: the tab and the launcher's setting by hand. The file's reading and writing were checked with a test
  program.

## Analog triggers (2026-12-27)

Issue 3: a trigger bound to Cross did nothing until half way, then gave full throttle.

- The game reads pressures. Player n's controller object is at 0x4be478 + 508 n; 0x138e68 computes its actions: the
  accelerator at +40, the brake at +48, the third control (L2 by default) at +56, a byte each. The word at +504 points
  at the chosen layout's map (signed bytes): +9 the accelerator and brake's mode, +10 and +11 their sources, +13 the
  third control's mode, +14 its source. Modes: 4 on / off, 5 a stick, 6 the pressure x 1.7, 7 the raw pressure.
  Sources (0x26ca98): under 16 a button's bit, from 16 the pad data's bytes after the buttons (16-19 the sticks, 20-31
  the pressures). The layouts' tables: 0x4bef78 (accelerator and brake, 12 of five words), 0x4bf068 (third control).
- The tables pair a pressure with its button (29 with R1's, 30 with L2's, 31 with R2's), which gives the DualShock 2's
  order: L1, R1, L2, R2. BozoEngine had L1, L2, R1, R2 (its first port's reference), so R1's pressure reached the game
  as L2's. Fixed in BozoEngine 0.7.105.
- The game answers to part of the range, a thumb's on a DualShock 2. Measured at Phakisa: the throttle moves the bike
  from about 26 (km/h at frame 5300, held from 4900: 26 0.7, 38 5.5, 50 24, 64 77, 72 126) and every pressure from 102
  up rides the same; the brake does nothing at 44, bites at 50 (from 263 km/h, 65 frames later: coasting 151, 50 148,
  64 130, 80 107) and is full by 102. The third control's effect was not found: held at 255 on the straight it changes
  nothing in the traced state, though its value (+56) follows the pressure.
- `runtime/app/mgp4_triggers.cpp` reads each player's map at each frame end and gives the triggers bound to those
  buttons the range (input::setTriggerCurve, BozoEngine 0.7.105): accelerator 26 to 102, brake 44 to 102, third control
  1 to 255, from 5% of the travel to `trigger_full` % (`motogp4.ini`, 30-100, 100 by default; the MotoGP 4 tab). The
  button counts as pressed past half way, as before (menus). Keys and digital buttons give the full 255.

## Split screen with AI riders (2026-12-27; 2 and 3 players 2026-12-28)

The game's own 4-player race (Split Screen - VS, CMulti4pRaceJob, race mode 10 at 0x4bf250) needed only its controllers:
the game opens the multitap in controller port 2 (sceMtapPortOpen(1)), so player 1 is port 1 and players 2-4 port 2's
slots A-C. BozoEngine's `PadState::multitapPort` = 1 (0.7.107) says so (runtime/mgp4_main.cpp).

"4 + AI", a row added to the game's Players list, adds 17 AI riders, for the 21 of the 2-player Grand Prix (mode 11). All in runtime/mgp4_split_grid.cpp, as native sites (`Registry::nativeSites`): the
handler replaces one instruction or lets it run. Without that choice no AI is listed and every site lets the game's run.

- The loader (0x352ae8) takes the players at +744 and a list of AI riders at +1164, which the VS leaves empty: filled
  at 0x195450 from the class's table for the track (0x58a200, 0x58a890, 0x58af20: 21 a row).
- 0x209878 writes the race's counts as 4, 4 and 0: 0x209974 and 0x209980 give 21 and 17, 0x13d990 / 0x13d99c the AI's.
- The AI's set-up and pace read the mode, and the Grand Prix's object: the mode reads in 0x13d138-0x141bfc answer 11,
  the object's reads give this race's leading human, leading AI rider, laps and clock.
- The AI's racing line and pace are a file, `CCarArcade<track>`, that a VS neither loads nor reads. Without it the AI
  stood still and sank into the track. 0x10448c: the loader sees a Grand Prix (type 9) and loads it; 0x209c74: its
  entries are looked up by name into 0x4bf238-240, 0x4e3f50, 0x4e3f58.. and 0x4e3f68...
- The grid: 0x13cac0 puts the players behind the AI.
- The places: the game sorts four (0x20d874, 0x20ea40), here all; each player's is at race + 0x86160 + 172, 648, 696,
  744, from 0. The HUD's panel (0x4fcf90) has one digit: 0x130eb4 / 0x130ecc draw two from 10th on.
- The results have room for the four: 0x20e83c ends the last sort at 4 (over 21 it wrote past its array, and the game
  crashed leaving the replay), 0x2474a0-0x2474c4 rank the players among themselves.

The addresses above are the 4-player race's. The 2 and 3-player ones ("2 + AI", "3 + AI") are races of their own (mode 6
and 9, loader types 6 and 7) with the same code compiled again, so nearly every site has two twins; `kRaces` has what
differs in their information (from the race: 0x438e0, 0x64d20, 0x86160): the laps, the clock, the players' places. Three
things were theirs alone:

- The 2-player race sorts as many riders as the race has (0x221e4c-0x222048), in arrays for two: 0x221e48, 0x221ecc and
  0x221ed0 hand it the players' count instead. Its HUD has two digits already.
- It keeps the first player's place as the race ends (+444) to know whose the replay is, 0 theirs, else the second's: the
  bike followed and the controller that quits it. With AI riders ahead no controller did; 0x2220f8, 0x22216c, 0x222bbc
  and 0x222c94 give the place among the two.
- With 3 and 4 players the bikes' drawing has a list of its own, 0x32000 bytes (0x1eaaf0). Three views of 21 bikes write
  0x32140, over the start of the riders' movements behind it (a jump to 0 at 0x132e34), 0x33900 at most over the 17
  tracks; four, less detailed, 0x1dd80. 0x1eab00 asks for 0x50000.

Checked, hidden runs with four pad scripts: Phakisa MotoGP over 9,500 frames and 125cc, Mugello 250cc; pause, restart
(the AI sets off again) and quit; a finish forced by setting
the lap counts (5th, 10th, 11th and 21st: FINISH!, the replay with the whole grid, the results, the menu again); a state
saved in the race and loaded in a new process ends with the same RAM 1,100 frames later. The Arcade race and the 2-player Grand Prix end with the RAM they had before the menu's row, but for some 50
words the menu left behind, which point at the copied tables. In the menu: the four rows both ways round, back from
Circuit and after a race (the row stays chosen), then a plain 4 (no AI) or a second race with AI, all five languages,
and two or three controllers (the row dimmed). Not done: a whole race ridden to its finish, or four people playing.

2 and 3 + AI, 2026-12-28: every track with each of the three (51 races, 10,400 frames each) loads and runs with 21
riders, the highest block in use ending at 0x1fa3eb0 (track 14, 2 + AI); finishes in either order, the AI before the
players (results, replay, menu); a state saved at 8000 and loaded ends with the same RAM at 9200. Plain 2, 3 and 4 and the 2-player Grand Prix end with 0.1.6's RAM but for the menu's
copies and what they leave.

Speed: Mugello's start straight, 21 riders in four views, 100-120 frames a 2 s, was the drawing thread's limit (the VU1
programs and the GS reader, one after the other). The GS reader now has its own thread behind it (`ReadThread`,
runtime/mgp4_dma.cpp): work per frame 18 ms to 14.4, 60 frames a second; the game's RAM is the same.

### The row in the game's menu (runtime/mgp4_split_menu.cpp)

The menus are a converted Flash movie, "mainmenu": magic `SWG`, then tables by 32-bit offsets from its start, which stay
offsets in RAM. The header has the matrices (+0x34, count +0x38; 64 bytes, x and y at floats 12 and 13), the characters
(+0x5c, +0x60; type and definition) and the texts' keys (+0x94, count +0x90). A sprite (type 5) is {depths, labels, their
count, frames, their count}, a frame {list, count}, and each frame lists everything it shows, in the depths' order:
4 {depth, character, instance name, 0, matrix}, 5 the same with a colour, 0 / 1 / 2 / 3 what an earlier entry placed,
unchanged / recoloured / moved / both, 6 a script (Flash's bytecode, with 32-bit string numbers).

- The Players window is sprite 0xe5a, its cursor 0xe51, its controllers' check 0xe59, which dims the rows of missing
  players. As 0x1a06c8 hands the movie to its player, the port gives them three more rows: the lists and the scripts are
  copied from the movie with the rows' entries, the tables that need more entries are copied whole, and the boxes (shape
  0x1b6, three of them) are placed a second time, 96 below. The copies are at 0x80000-0xfffff, which the game never uses. A movie with other
  numbers is left alone, and said so on stderr.
- Scripts and game talk by numbered values: 210 is the number of players, read at 0x1a58b4 and written at 0x1a8530. The
  rows write 5 to 7, kept as 2 to 4 and a flag at 0x80000 (so states hold it); only the window, asking by a number of
  its own (0x5210), reads 5 to 7 back.
- A label's key ends in the text's number, looked up at 0x131c50; one the list has not ends at 0x131c94, where the row's
  text is given, in the font's numbers: "4 + AI", "4 + IA" (French, Italian, Spanish) or "4 + KI" (German).
