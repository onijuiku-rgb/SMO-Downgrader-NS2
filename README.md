# SMO-Downgrader NS2

A Switch 2 homebrew app (kaiHEN / Moader) that builds a **Super Mario Odyssey 1.0.0 downgrade** mod **from your
own cartridge, on the console** — no PC required.

It reads the 1.0.0 program straight from the base NCA on your cart (decrypting it with your own console keys),
memory-patches `main`, packs the ExeFS, and copies the 1.0.0 data files, writing a ready-to-use Moader mod to the
SD card. Then you drop that mod into Moader and boot SMO 1.0.0.

> **No Nintendo game files are distributed in this repository.** Every byte of game code and data the tool emits is
> read from *your* cartridge, on *your* console, with *your* keys. See **Build** for the one file you must supply
> yourself. Use this only with a Super Mario Odyssey cartridge you own.

## Requirements

- A Switch 2 running **kaiHEN** with the **Moader** mod loader.
- Your own **Super Mario Odyssey** cartridge (version 1.3.0, the current update) inserted.
- Your console's **`prod.keys`** on the SD card at `sdmc:/switch/prod.keys`.

## Usage

1. Put `prod.keys` at `sdmc:/switch/prod.keys`.
2. Launch `smo-downgrader-ns2.nro` from hbmenu with the cart inserted.
3. Press **A** on *Create Downgrade*. It writes the mod to `sdmc:/SMO-Downgrader/smo-downgrader-ns2/`.
4. Copy that `smo-downgrader-ns2` folder into `/moader/library/0100000000010000/`, enable it in Moader, and launch
   the game. It boots SMO 1.0.0.

## Build

Toolchain: **ounce-devkit** (devkitPro with the `[ounce]` packages: `libounce`, `libkaihen`).

This repo does **not** ship Nintendo's 1.3.0 `main.npdm` (a signed permissions file the Switch 2 requires). You
provide your own before building:

- Extract `main.npdm` from your own SMO **1.3.0 update** ExeFS (e.g. with nxdumptool / hactool) and save it as
  **`data/npdm130.bin`** (it is 1508 bytes).

Then:

```sh
export DEVKITPRO=/opt/devkitpro
make                # or: make NO_ICON=1   if you have no icon.jpg
```

Produces `smo-downgrader-ns2.nro`.

## How it works

- Resolves the cart's base Program NCA via NS + NCM (gamecard storage).
- Reads the raw NCA with `ncmContentStorageReadContentIdFile` and decrypts it in-app (AES-XTS header, AES-ECB key
  area, AES-CTR sections) using your `prod.keys` — the standard NCA3 scheme.
- Memory-patches `main` (the 1.0.0 heap/allocation tweak) and rebuilds it uncompressed.
- Packs `exefs.nsp` = patched `main` + 1.0.0 `rtld`/`sdk`/`subsdk0` + your 1.3.0 `main.npdm`.
- Copies the 1.0.0 versions of the files the 1.3.0 update changed from the base NCA's RomFS.
- The result is a normal Moader mod.

## Credits

- [Dear ImGui](https://github.com/ocornut/imgui) (MIT) for the UI — see `lib/imgui/LICENSE.txt`.
- The *Super Mario 256* display font (`data/mariofont.bin`), a third-party fan font.
- Inspired by the Switch 1 SMO downgrader (Istador/odyssey-downgrade) and the kaiHEN / Moader / ounce-devkit
  homebrew ecosystem.

## License

MIT — see [LICENSE](LICENSE). This applies to the project's own source only, not to the third-party components
above or to any game data you process with it.
