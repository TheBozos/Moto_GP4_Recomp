# Moto_GP4_Recomp: notes

How the port of *MotoGP 4* (NTSC-U, `SLUS-21159`) is made, stage by stage, and what each stage found. Written as the work goes.
Addresses are EE virtual addresses in `SLUS_211.59` unless said otherwise. Every identification carries its evidence.

## Engine

BozoEngine **0.7.47** (the latest release on 2026-12-08), pinned in `cmake/bozo_engine.json` and fetched into `BozoEngine/`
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
- **Engine:** syscalls 6/7 are not in the engine's table ("a number outside the table faults with the number",
  `BozoEngine/docs/specs/kernel.md`); only the PS1 target switches programs. Plan: online is out of scope, so the port
  answers `0x2b6b20` natively. A request for `NET.ELF`/`NETGUI2.ELF` must not leave the game: the menu entries that lead there
  are to be found (the tables at `0x5651d0` and around) and made to fail gracefully (an "unavailable" answer or the entry
  greyed), rather than the exec. A request for `SLUS_211.59` itself (a restart) can be a native reset. Never translate `NET.ELF`.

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

Engine coverage (BozoEngine 0.7.47, `runtime/native/compiled_libraries.cpp`, `docs/native-irx.md`), for the native-IRX path:
- covered: libsd (all imports go to the native libsd), sifcmd, sifman, thbase, thevent, thsemap, timrman, intrman, loadcore,
  sysmem 4/5, module-to-module exports (NUSNDSTR -> nuFile), cdvdman with `useNativeDiscFiles()`.
- **missing for NUFILE**: `thfpool` (fixed pools) and `thvpool` (variable pools) entirely; ioman beyond open/close/read/lseek
  (4/5/6/8): 7, 10..16, 26 (to read: whether NUFILE only imports them or calls them); a few sysclib ordinals (5, 6, 21 to check).
  These are SDK contracts, so they belong in the engine: to request from its maintainers, not to fork.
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

## The interpreted UI layer

`swg::ASContext<stx::lwallocator<char,0>>` with `MovieClip`, `MovieClipHandler`, `KeyHandler`, `MathHandler`, `SoundObject`,
`Array`, `Function`, `_root`, `gotoAndPlay`, `duplicateMovieClip`, `removeMovieClip`, and `An::CASContext<...>::SWGHandler`:
an **ActionScript (Flash-style) interpreter** for the menus/HUD, embedded in the game. It interprets bytecode from data; no sign
of code generated at run time (no writes to `.text`, no cache flushes found yet: to confirm when the recompiler reports run).

## Memory card

Save names: `BASLUS-21159System` (+ `/BASLUS-21159System/*`, `I*`), `BASLUS-21159R%02d`, `BASLUS-21159T%02d`,
`BASLUS-21159F%02d` (replays? time-trial ghosts? to read). `SYS_NET.ICO`/`ICON.SYS` in `CNF/` belong to the network config.

## Stages

1. Extract the disc (`scripts/extract_iso.sh`), check the executable. **Done 2026-12-08.**
2. Symbol map (`scripts/symbols.sh <reference.elf>...`): library names matched from other games' executables, then read by hand.
3. Recompile with bozo-recomp; vtables from RTTI as explicit entries; unresolved jumps and code inside data listed and handled.
4. Runtime: answer each kernel and library call the game makes; `LoadExecPS2` answered; first frame, then the title, menus, gameplay.
5. IOP: NUFILE, NUSOUND, NUSNDSTR through native IRX; the engine gaps above requested.
6. Native drawing and sound, movies, save states, memory cards.

## Probe tools

`tools/probe/`: `strs.py` (strings with vaddr), `xref.py` (lui/addiu pairs to an address), `dis.py` (a small
MIPS disassembler: REA has no MIPS lane on Windows), `irx.py` (IRX import/export tables).
