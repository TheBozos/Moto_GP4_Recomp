# Changelog

All notable changes for players. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org/).

## [Unreleased]

## [0.1.8] - 2026-12-30

### Added
- **An AppImage for the Steam Deck** and other Linux systems, `Moto_GP4_Recomp-<version>-x86_64.AppImage`: the Linux version with the compiler and everything else the build needs inside, so nothing has to be installed. It unpacks beside itself once, then opens the launcher; with `--play` it starts the game, for Steam's Gaming Mode. RecompLauncher can set it up too. After an AppImage of VP2S by SylphiaWindy. Not tried on a real Steam Deck yet.

### Fixed
- Linux: the launcher starts on systems older than the newest distributions (glibc 2.35, Ubuntu 22.04 and later). The one of 0.1.7 asked for glibc 2.43 and did not start on Ubuntu 24.04, for example.

## [0.1.7] - 2026-12-28

### Added
- **"2 + AI" and "3 + AI"**, beside "4 + AI" in the Players list of Split Screen - VS: the same races with AI riders, 21 bikes in all. 2, 3 and 4 are still there, for the players alone. Each row needs as many controllers as it has players.

### Fixed
- **Updates**: installing one no longer sits at 0% for minutes. It spent them comparing the build tools' 8,000 files without a word; closed there, the launcher said the new version over the old game. Now the bar moves, and an update that is stopped leaves the version you had, to be offered again. The update to this version is still installed by the old one: leave it at 0% for a few minutes.

## [0.1.6] - 2026-12-27

### Added
- **4-player split screen**: Multiplayer, Split Screen - VS now takes three or four players, a controller each (F2 > Controls sets them). The game looks for its multitap in the second controller port; the port now plugs it in there.
- **AI riders in the 4-player race**: a new row in the game's own Players list, "4 + AI", under 2, 3 and 4. 17 AI riders fill the grid, 21 bikes in all, as in the game's own 2-player Grand Prix. The four players start behind them; the results rank the four. The row needs four controllers, as "4" does.
- Progressive triggers for players 3 and 4.

### Changed
- The drawing runs on two CPU cores instead of one, beside the game itself: busy races hold 60 frames a second more easily.

## [0.1.5] - 2026-12-27

### Added
- **Progressive triggers**: bind a gamepad's analog triggers to the buttons you accelerate and brake with (F2 > Controls; Cross and Square by default) and the throttle and brake follow how far you press them, over the whole travel. Before, nothing happened until half way, then the bike went to full throttle. F2 > MotoGP 4 > Analog triggers sets how far to press for full throttle or braking.

### Fixed
- R1 no longer does L2's job in a race: the game was given the two buttons' pressures swapped, so in the default layout R1 worked the control on L2, and L2 did nothing.

## [0.1.4] - 2026-12-14

### Added
- **Languages**: play in French, German, Italian or Spanish as well as English, as the European release could. The North American disc already holds every translation. Choose one in F2 > MotoGP 4, or in the launcher's Settings; the game switches the next time it starts.

## [0.1.3] - 2026-12-13

### Added
- **Texture packs**: replace any of the game's textures with your own images, for new liveries or upscaled textures. Dump the textures with `PS2X_TEXTURE_DUMP=1`, edit them, and put them in `texture_pack` in your user folder; F2 > Video turns the pack on or off. See [docs/TEXTURE_PACKS.md](docs/TEXTURE_PACKS.md).

### Fixed
- No more frame drops when a race starts: the game's 3D and drawing now run on a second CPU core, beside the game itself. The pack on the grid used to take up to 21 ms a frame; it now takes about 9.

## [0.1.2] - 2026-12-11

### Fixed
- The title screen demo's motion blur: no more dark line across the middle of the picture, and no more long, blocky trails behind the bikes or grey veil over the picture. The blur is now the game's short sideways smear, at the window's full resolution.
- The riders in the title screen demo: their bodies, gloves, boots and helmets were missing, leaving empty bikes or floating parts.

## [0.1.1] - 2026-12-10

### Fixed
- The race's HUD and pause menu no longer go behind the track, the rider or the stands. The minimap, the pause menu, the speedometer and the circuit bar were all affected, most visibly with Screen Type 16:9.
- The Arcade bike select is no longer zoomed in: the whole screen shows, with its bottom bar.
- Fewer frame drops at the start of a race: the translated VU programs are built for SSE4.2 (any PC since about 2009).

### Added
- **Quit game** in the settings window (F2, or the pad's middle button: PS / Xbox / Home), from BozoEngine 0.7.55.

## [0.1.0] - 2026-12-09

The first release: MotoGP 4 (USA, SLUS-21159) as a native PC game, built on your PC from your own disc by **MotoGP 4 Launcher**. Nothing of the game is in the download.

### Added
- **The game, natively on PC**: the game's code recompiled, its own sound modules (NUFILE, NUSOUND, NUSNDSTR) recompiled, its 3D drawn by BozoEngine's renderer (the VU microprograms translated when the game is built).
- The boot, the intro movie with its sound and the circuit previews, the title screen and its idle demo, the menus, Single Player and Arcade races, Season, Time Trial, Challenge, Training, Paddock and split-screen VS, the Options (save / load, rider data, controller layouts, screen, sound).
- Screen Type 16:9 (Options, Screen): the window turns 16:9 while it is set, as a widescreen TV would.
- The window's settings (F2): display mode, render scale, anti-aliasing, texture smoothing, controls, save states (F5 / F7). A pad or the keyboard, analog sticks and pressure-sensitive buttons.
- The game's own saves (its memory cards) kept in `%APPDATA%\Moto_GP4_Recomp`.
- **MotoGP 4 Launcher**: checks your disc image (.iso, or .bin with its .cue) against the North American release, prepares the game with the bundled build kit (offline: no MSYS2, git or Python to install), starts it, offers updates. English and French.
- RecompLauncher support: the release carries a `recomplauncher.json` (the disc checked by its executable and serial, the video settings, the memory cards backed up).

### Known limits
- Online play (Internet, Network Configuration) is out of scope: choosing it starts the game again, as a console without a network adapter does.
- Some effects are still missing in races. Rumble has not been felt on a real pad yet.
- The races and modes were checked by scripted test runs (a route bot rides a Time Trial lap) and short sessions, not by a full playthrough with a controller.
- Windows only (Linux later).
