# Release checklist

1. Confirm `VERSION`, `CHANGELOG.md` (its section dated), launcher version and intended `v` tag agree. `cmake/bozo_engine.json` pins a published BozoEngine release (version and SHA-256).
   `recomplauncher.json`'s `prepare.done` names `built_<VERSION>.ini`.
2. Run the route bot (`scripts/route_time_trial.sh`) and `python -I tests/test_release_tools.py`. Keep logs outside tracked source.
3. Build through the shared bench lock (`scripts/bench_run.sh`). Run `tools/make_release.py --version VERSION --kit KIT --out OUT --with-sources`.
   This exports committed source and builds the static launcher with the pinned offline kit.
   Before it, `tools/linux_release.sh VERSION KIT OUT` (Docker) makes the Linux archive, the AppImage and the AppImage's
   sources in the same OUT, so that the notes and the draft have them. Try the AppImage in a container without a
   compiler: it unpacks, builds from the disc, plays, and `--play` starts the game.
4. Verify the player ZIP with `--verify-zip`, verify both SHA-256 files, and inspect licences and corresponding sources.
   No executable from the game, sound module, disc archive (`MOTOGP.DAT`, `GP4MOVIE.BIN`...), save or generated game
   source may be shipped.
5. Extract to a separate writable player installation. Run the bundled compiler check and launcher `--self-check`
   with an invalid disc. Check English/French screens and error handling. Exercise cancel/resume with the owner's disc.
6. Prepare from an unmodified SLUS-21159 disc with the bundled tools. Test Play, the intro movie and its sound, the
   title, the main menu, a race (Arcade or Time Trial), a save to the memory card and a load, the settings (F2: Video,
   save states). Move the installation and recheck Play and preparation.
   Preserve the original saves; use isolated copies for automated runs (`--card-dir` in scratch, or `MGP4_MEMORY_CARDS=1`).
7. Push the scoped branch, open a PR, wait for all checks, review and merge. Tag the merged version on main.
8. Check the draft release's player ZIP and checksum and the toolchain source ZIP and checksum.
   Publish after the player checks pass. Download the published artifacts, verify hashes and install outside the checkout.
9. Confirm installed launcher `--version`, `source/release.ini`, game `built_from.ini` and release version agree.
   Record checked routes and remaining acceptance limits; do not claim a full playthrough from smoke tests.
