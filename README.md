<img src="docs/branding/mgp4_banner.png" alt="MotoGP 4, native PC port by The Bozos" width="100%">

<div align="center">

# Moto_GP4_Recomp

**A native PC port of *MotoGP 4* (NTSC-U, `SLUS-21159`), made by statically recompiling the game's PlayStation 2 code to C++. Windows and Linux.**<br>
Built on [BozoEngine](https://github.com/TheBozos/BozoEngine), The Bozos' own toolchain: the game's EE code recompiled to C++, every library and kernel call it makes answered by native code. No PS2 hardware model at any level: no GS, VU, VIF/GIF, DMA, IOP or SPU2.

![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux-1b8cff)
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
| Route bot: boot to a Time Trial at Phakisa and a whole lap ridden by an autopilot along the trail image's line (1:58), the race state traced every frame and compared with the last good run (`scripts/route_time_trial.sh`) | ✅ |
| The other modes: Season, Time Trial, Challenge, Training, Paddock, split-screen VS | ✅ |
| Online (Internet, Network Configuration) | ❌ out of scope; choosing them restarts the game, as a console without a network adapter comes back |
| Memory-card saves (kept in `%APPDATA%\Moto_GP4_Recomp`) | ✅ |
| Save states (F5 / F7, kept in `%APPDATA%\Moto_GP4_Recomp\states`) | ✅ |
| Player release zip (`tools/make_release.py`: the code, the pinned BozoEngine, the offline build kit, the launcher; 137.5 MB, `--verify-zip` clean): unzipped, the bundled kit builds the game from the disc in 309 s (16 threads), and the staged `motogp4.exe`, moved away from its build folder, plays the logos and the intro movie | ✅ 0.1.0 made and checked locally, not published yet |
| MotoGP 4 Launcher (`launcher/`): `--self-check` refuses a file of zeros and accepts the disc; its window (Play, Settings, Maintenance) not yet clicked through by hand | ✅ self-check only |
| `tools/apply_update.py`: a release zip installed over an installed and built release (build/ and game/ kept, files in use set aside), the game rebuilt and played the same | ✅ locally, from a zip file (not yet from a GitHub download); files the update does not change are left as they are, so the rebuild after it compiles only what changed (the same zip again: 0.4 s) |
| Languages: English, French, German, Italian and Spanish, from the North American disc (F2 > MotoGP 4, or the launcher's Settings; applies at the next start) | ✅ menus, dialogs, grid and HUD text checked in all five |
| Analog triggers as progressive throttle and brake: bind them to Cross and Square in F2 > Controls (or to the buttons of the layout chosen in the game); F2 > MotoGP 4 sets how far to press for full | ✅ measured with a virtual gamepad; not yet ridden by hand |
| Split screen for 2, 3 or 4, a controller each (F2 > Controls); "2 + AI", "3 + AI" and "4 + AI", rows added to the game's own Players list, fill the grid with AI riders, 21 bikes in all | ✅ scripted runs (menu in all five languages, grid, race, overtaking, places, replay, results, save states); not yet raced by four people |
| Texture packs: the game's textures dumped (`PS2X_TEXTURE_DUMP=1`) and replaced by a player's own images ([docs/TEXTURE_PACKS.md](docs/TEXTURE_PACKS.md)) | ✅ |
| Linux build (WSL Ubuntu 26.04, GCC 15): the Time Trial lap's state matches Windows on all 13,000 frames, its pictures within rounding; the `-linux.tar.gz` package builds the game from the disc in 339 s and plays the intro and the demo | ✅ |

## Play it (the release)

1. Download `Moto_GP4_Recomp-<version>-bozo.zip` from the
   [releases](https://github.com/TheBozos/Moto_GP4_Recomp/releases) and check its SHA-256 against the release page
   (`Get-FileHash` in PowerShell).
2. Unzip it anywhere except Program Files (about 10 GB free) and start **MotoGP 4 Launcher.exe**.
3. Select your disc image of the North American release (`SLUS-21159`: a .iso, or a .bin with its .cue), **Prepare
   the game** (once: the game is built on your PC from your disc with the bundled tools, offline), then **Play**.

**Steam Deck, or Linux without installing packages.** Download `Moto_GP4_Recomp-<version>-x86_64.AppImage` instead (from
0.1.8): the Linux version with the compiler and every library the build needs inside. Put it in a folder with about 10 GB
free (on a Steam Deck, in Desktop Mode), make it executable (`chmod +x`, or its Properties) and open it: it unpacks
`Moto_GP4_Recomp_Bozo/` beside itself, once, and starts the launcher. For Gaming Mode, add the AppImage to Steam as a
non-Steam game with `--play` as its launch options. Not tried on a real Steam Deck yet.

Nothing of the game is in the download. Saves (the memory cards) and settings stay in `%APPDATA%\Moto_GP4_Recomp`.
The launcher offers updates (`tools/apply_update.py` installs them over the release folder; the game is then rebuilt).
[RecompLauncher](https://recomplauncher.com) can install the download too (`recomplauncher.json`).
What changed in each version: [CHANGELOG.md](CHANGELOG.md).

Without the launcher, from the unzipped folder: `kit\python\python.exe -I -X utf8 source\tools\mgp4_build.py --disc
<your image> --out build --game game`, then `game\Play MotoGP 4.cmd`. The release is made by `tools/make_release.py`
(the committed source, the pinned BozoEngine release, an offline build kit from `tools/make_build_kit.py`, the
launcher in `launcher/`); see [docs/RELEASE_CHECKLIST.md](docs/RELEASE_CHECKLIST.md).

## Building

You need your own disc image. On Windows, from an MSYS2 UCRT64 shell with GCC, CMake and Ninja:

```bash
git clone https://github.com/TheBozos/Moto_GP4_Recomp.git
cd Moto_GP4_Recomp
scripts/extract_iso.sh "/path/to/your/disc.iso"   # the disc's files into game/ (checks the executable's SHA-1)
scripts/build_runtime.sh                           # fetches the pinned BozoEngine release, builds mgp4-headless and motogp4
scripts/run.sh --frames 600                        # the headless runner
```

On Linux (checked on Ubuntu 26.04, GCC 15, in WSL), the same commands after the packages:

```bash
sudo apt install build-essential cmake ninja-build pkg-config python3 libarchive-tools libavcodec-dev libavutil-dev \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev libxfixes-dev \
    libxkbcommon-dev libwayland-dev libdecor-0-dev libegl-dev libgl-dev libpipewire-0.3-dev libpulse-dev \
    libasound2-dev libudev-dev
```

See [docs/RECOMP_NOTES.md](docs/RECOMP_NOTES.md) for how the port is made and what each stage found.

## Credits

Made by The Bozos (boubou666, Arzaroth) on [BozoEngine](https://github.com/TheBozos/BozoEngine). *MotoGP 4* belongs to its
publisher and developer; this project contains none of their files.

## License

MIT, for the files in this repository (see [LICENSE](LICENSE)). The game is not included.
