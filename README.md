<img src="docs/branding/mgp4_banner.png" alt="MotoGP 4, native PC port by The Bozos" width="100%">

<div align="center">

# Moto_GP4_Recomp

**A native PC port of *MotoGP 4* (NTSC-U, `SLUS-21159`), made by statically recompiling the game's PlayStation 2 code to C++. Windows first; Linux later.**<br>
Built on [BozoEngine](https://github.com/TheBozos/BozoEngine), The Bozos' own toolchain: the game's EE code recompiled to C++, every library and kernel call it makes answered by native code. No PS2 hardware model at any level: no GS, VU, VIF/GIF, DMA, IOP or SPU2.

![Platform](https://img.shields.io/badge/platform-Windows%20(Linux%20later)-1b8cff)
![Compiler](https://img.shields.io/badge/compiler-GCC%20%7C%20Clang-1b8cff)
![Based on](https://img.shields.io/badge/based%20on-BozoEngine-17a35b)
![Status](https://img.shields.io/badge/status-race-e0a100)

</div>

> [!IMPORTANT]
> No game files are included: no ELF, IRX modules, archives, audio streams, or code generated from them.
> You need **your own copy** of the North American release, PS2 ID **`SLUS-21159`**. The port is built against that
> disc's executable:
>
> | File | SHA-1 |
> |---|---|
> | `SLUS_211.59` | `a64e8122c28d984d5c3aaf504734266c1987fcc6` |

## Status

| Milestone | |
|---|:---:|
| Disc layout, executable sections and IOP modules mapped | ✅ |
| Whole program recompiled by bozo-recomp | ✅ |
| Library symbol map for the executable | ✅ |
| Port build (`mgp4-headless`, `motogp4`) linked against BozoEngine | ✅ |
| Boot, memory-card check, logos | ✅ |
| Movies: the intro with its sound, the circuit previews (native MPEG-2 decoding, no IPU) | ✅ |
| Title screen | ✅ |
| Main menu (pad input; first-run questions answered) | ✅ |
| Input: pad or keyboard, analog sticks, pressure-sensitive buttons, rumble | ✅ (rumble not yet felt on a pad) |
| Single Player, Arcade, bike and circuit select | ✅ |
| A race: track, bikes, shadows, HUD (VU1 programs translated at build time) | ✅ (some effects missing) |
| The title's idle demo (studio shots, helmet camera, heat haze) | ✅ |
| Options (save / load, rider data, controller layouts, screen, sound) | ✅ |
| 16:9 (Options, Screen, Screen Type) | ✅ the window turns 16:9 while it is set, as a widescreen TV would |
| Route bot, first stage: boot to a Time Trial at Phakisa, the out-lap ridden by an autopilot across the timing line, the race state traced every frame and compared with the last good run (`scripts/route_time_trial.sh`) | ✅ |
| Route bot: a whole Time Trial lap | 🚧 the autopilot runs wide into the pit entry at the first hairpin |
| The other modes: Season, Time Trial, Challenge, Training, Paddock, split-screen VS | ✅ |
| Online (Internet, Network Configuration) | ❌ out of scope; choosing them restarts the game, as a console without a network adapter comes back |
| Memory-card saves (kept in `%APPDATA%\Moto_GP4_Recomp`) | ✅ |
| Save states (F5 / F7, kept in `%APPDATA%\Moto_GP4_Recomp\states`) | ✅ |
| Linux build | ⏳ |

## Building

You need your own disc image. On Windows, from an MSYS2 UCRT64 shell with GCC, CMake and Ninja:

```bash
git clone https://github.com/TheBozos/Moto_GP4_Recomp.git
cd Moto_GP4_Recomp
scripts/extract_iso.sh "/path/to/your/disc.iso"   # the disc's files into game/ (checks the executable's SHA-1)
scripts/build_runtime.sh                           # fetches the pinned BozoEngine release, builds mgp4-headless and motogp4
scripts/run.sh --frames 600                        # the headless runner
```

See [docs/RECOMP_NOTES.md](docs/RECOMP_NOTES.md) for how the port is made and what each stage found.

## Credits

Made by The Bozos (boubou666, Arzaroth) on [BozoEngine](https://github.com/TheBozos/BozoEngine). *MotoGP 4* belongs to its
publisher and developer; this project contains none of their files.

## License

MIT, for the files in this repository (see [LICENSE](LICENSE)). The game is not included.
