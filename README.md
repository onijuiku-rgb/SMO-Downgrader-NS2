# SMO-Downgrader NS2

A Switch 2 homebrew app (kaiHEN) that installs **Super Mario Odyssey 1.0.0** for kaiHEN **from your own cartridge, on
the console**: no PC required.

It reads the 1.0.0 program straight from your cart through the console itself (no keys needed) and writes the three files kaiHEN runs a downgrade from into `sdmc:/kaihen/contents/0100000000010000/`:

- `exefs.nsp`: 1.0.0's code from the cart (`main`, `main.npdm`, `rtld`, `sdk`, `subsdk0`), with one change to `main`:
  its memory setup adapts at boot (see below). It replaces the installed version's ExeFS whole. kaiHEN gives the
  process the game's own signed `main.npdm` whatever the package holds.
- `romfs.bin`: 1.0.0's whole RomFS (about 5.5 GB), copied as it is from the cart's base program.
- `romfs.replace`: an empty file, so `romfs.bin` is the whole RomFS rather than a layer over 1.3.0's.

Loose mod files there (`exefs/`, `romfs/`, as the randomizer ships) still apply on top.

> **No Nintendo game files are distributed in this repository or in the app.** Every byte of game code and data it
> writes is read from *your* cartridge, on *your* console. Use it only with a Super Mario Odyssey
> cartridge you own.

## Requirements

- A Switch 2 running **kaiHEN** (any build). With **kaiHEN's compat-ips build** and its nnCompatThin memory patch
  (`kaihen/exefs_patches/compat-heap-2816M/`), as the Switch 2 randomizer ships them, 1.0.0 gets its full memory and
  video capture works. On any other kaiHEN it boots with a smaller memory setup and video capture is off.
- Your own **Super Mario Odyssey** cartridge (it carries 1.0.0 plus the 1.3.0 update). If the Switch 2 update
  (1.4.x) is installed, remove it first (for example with VersionForge), so the game runs as the Switch 1 game.
- An **exFAT** SD card with about 6 GB free (`romfs.bin` is one 5.5 GB file).

## Usage

1. Launch `smo-downgrader-ns2.nro` from hbmenu with the cart inserted (and Super Mario Odyssey not running).
2. Press **A** on *Install 1.0.0* and wait while `romfs.bin` copies: about 10 minutes on a SanDisk Ultra, as fast as
   your SD card writes (the progress bar shows the speed and the time left). Running it again later takes seconds:
   a `romfs.bin` that already matches the cart is kept.
3. Start Super Mario Odyssey with the cart in: it boots 1.0.0.

To go back to 1.3.0, delete `exefs.nsp`, `romfs.bin` and `romfs.replace` from that folder.

## Build

Toolchain: **ounce-devkit** (devkitPro with the `[ounce]` packages: `libounce`, `libkaihen`).

```sh
export DEVKITPRO=/opt/devkitpro
make                # or: make NO_ICON=1   if you have no icon.jpg
```

Produces `smo-downgrader-ns2.nro`. Only `data/mariofont.bin` is built into it (no game file is needed to build).

## How it works

- Resolves the cart's base Program NCA via NS + NCM (gamecard storage).
- Reads the cart's base ExeFS through kaiHEN's loader session (fsp-ldr `OpenCodeFileSystem` for the GameCard, the
  route kaidump uses): while the game is not running that is the base program, 1.0.0, decrypted by the system. It
  checks that `main` is 1.0.0 (build id 3CA12DFA...) and packs the five files into `exefs.nsp`.
- Gives `main` an adaptive `nninitStartup` (placed in the free space after its code): 1.0.0 asks for a 3200 MiB heap
  and never checks the result, which on Switch 2 fits only with the compat-ips memory patch. The new one tries that
  heap first and, if it does not fit, takes the 3120 MiB "memfix" heap and skips the 96 MiB video-recording buffer, as
  the memfix downgrade did. One `exefs.nsp` for any kaiHEN.
- Fallbacks, only if that is refused: the base NCA's Code section through fsp-srv, then your own `prod.keys`
  (`sdmc:/switch/prod.keys`), decrypting the raw NCA in-app (AES-XTS header, AES-ECB key area, AES-CTR sections).
- Opens the base NCA's RomFS through the system (by path, batch read) and streams it to `romfs.bin`.
- Writes each file as `.tmp` and renames it when complete, so a stopped install never leaves a half file in place.

Version 1.x built a Moader mod (memory-patched `main`, 239 RomFS files and a bundled 1.3.0 `main.npdm`); 2.0.0 is
kaiHEN-only and needs none of that.

## Credits

- [Dear ImGui](https://github.com/ocornut/imgui) (MIT) for the UI — see `lib/imgui/LICENSE.txt`.
- The *Super Mario 256* display font (`data/mariofont.bin`), a third-party fan font.
- Inspired by the Switch 1 SMO downgrader (Istador/odyssey-downgrade) and the kaiHEN / Moader / ounce-devkit
  homebrew ecosystem.

## License

MIT — see [LICENSE](LICENSE). This applies to the project's own source only, not to the third-party components
above or to any game data you process with it.
