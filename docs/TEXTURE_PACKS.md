# Texture packs

A texture pack is a folder of PNG images, each drawn in the game instead of the texture it replaces: new liveries,
upscaled textures, hand edits. The pack is yours, made on your PC from your own game; nothing of the game ships with
the port.

The user folder below is `%APPDATA%\Moto_GP4_Recomp` on Windows and `~/.local/share/mgp4-recomp` on Linux.

## Using a pack

1. Put the pack's files in `texture_pack` in the user folder (`%APPDATA%\Moto_GP4_Recomp\texture_pack`).
2. Start the game. When there is a pack, **F2 > Video** shows a **Texture pack** checkbox to turn it on or off.

A pack in another folder: `texture_pack = <folder>` in the user folder's `video.ini`, or the `PS2X_TEXTURE_PACK`
environment variable. Replacements are read in the background: a texture shows as it is for a moment, the first time
it appears.

## Making a pack

1. **Dump the textures.** Start the game with the environment variable `PS2X_TEXTURE_DUMP=1` and play through what
   you want to change (a race with that bike, the menus...). Each texture the game draws is written once to
   `texture_dump` in the user folder as `<identity>.png`, with a line in `index.tsv` (its size, and the GS's `psm`,
   `tex0` and `texa`). On Windows, from PowerShell in the game's folder:

   ```powershell
   $env:PS2X_TEXTURE_DUMP = "1"; .\motogp4.exe
   ```

   A dump grows over several sessions: files already there are kept. The movies are never dumped.
2. **Edit or upscale** the images you want, keeping each file's name. A replacement is the texture's own size, or 2,
   4 or 8 times it each way.
3. **Copy only the changed files** into `texture_pack`.

Alpha is the PS2's: 128 is opaque (values up to 255 are kept). A texture whose palette changes (the same livery
with another rider's colours, say) is a different image with its own name.

More detail (sizes, DDS / BC7 files, reloading a pack while the game runs with `PS2X_TEXTURE_PACK_RELOAD=1`):
BozoEngine's [docs/texture-replace.md](../BozoEngine/docs/texture-replace.md).
