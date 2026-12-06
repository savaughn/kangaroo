# Kangaroo

[![Latest release](https://img.shields.io/github/v/release/savaughn/kangaroo?include_prereleases&sort=semver&label=release)](https://github.com/savaughn/kangaroo/releases)
[![Build](https://github.com/savaughn/kangaroo/actions/workflows/build.yml/badge.svg?branch=main)](https://github.com/savaughn/kangaroo/actions/workflows/build.yml)
[![License: GPL-3.0-only](https://img.shields.io/badge/license-GPL--3.0--only-blue)](LICENSE)
[![Platform: Sega Saturn](https://img.shields.io/badge/platform-Sega%20Saturn-1f4e9c)](https://github.com/tpunix/SAROO)
[![Downloads](https://img.shields.io/github/downloads/savaughn/kangaroo/total)](https://github.com/savaughn/kangaroo/releases)

Now that I have fully embraced the era of AI slop-fest, I present to you, reader, a patch-free firmware for the [SAROO](https://github.com/tpunix/SAROO) Saturn flash cartridge. I made it to play my Japanese discs in English. Games launch through the stock BIOS with no compatibility patches to the BIOS or the game. To make that work, the cartridge updates its CD-block timings to emulate a real Saturn disc drive: true seek times, BUSY windows, sector-rate streaming, and 4.45 s authentication.

The main push for this firmware is translation. Kangaroo loads compiled `.lang` translation packs built with [roo.lang](https://github.com/savaughn/roo.lang). A pack sits next to a game on the SD card, where the menu lets you pick one, or goes in `/SAROO/TRANS` for a disc in the Saturn's own drive. A pack loads into the cartridge's RAM, so translated text doesn't have to fit the original's byte sizes. Packs can draw subtitles over video, replace text rendered into video, and replace in-game text. A pack adds its own code to the game, so a translated game is the one case where Kangaroo changes game code.

<img width="1302" height="1103" alt="Screenshot 2026-12-04 at 10 06 10 PM" src="https://github.com/user-attachments/assets/7c65ce96-3e9b-4114-bd38-19a0ca3d5d3e" />

## Translation packs

[roo.lang](https://github.com/savaughn/roo.lang) has the tools that build
packs and my proof-of-concept AI translations. Those exist to show the
firmware working and are not finished translations. It's easy to build your
own pack with whatever language or translation you prefer.

One pack can cover every disc of a multi-disc game, or several pressings of
one disc. The pack lists each disc it serves. The loader compares the product
ID, version and checksums with each entry, uses the first that matches, and
tells the pack's code which one it is.

For a disc in the Saturn's own drive, name the pack `<product-id>.lang` and
put it in `/SAROO/TRANS`. For a game on the SD card, each entry has its own
table of replaced sectors, and the sectors they share are stored once.
roo.lang's `trans merge` joins packs built per pressing into one.

<img width="591" height="379" alt="Screenshot 2026-12-04 at 9 41 34 PM" src="https://github.com/user-attachments/assets/67a72f8e-7d61-45bb-89c8-7ffb4ffb98bc" />
<img width="2560" height="1920" alt="snapshot-shown-saturn-2560x1920-2026-12-01-04-16-17" src="https://github.com/user-attachments/assets/67921c36-35ee-4d57-89f4-d56df278e986" />


Some drawbacks:

- **A pack must list the disc or image it is used with.** The loader checks
  the product ID, version and checksums against each entry in the pack. A disc
  or image that matches none of them boots untranslated. A pack built for one
  pressing lists only that one.
- **A multi-disc game on the SD card needs a pack file next to each disc's
  `.cue`.** A pack is found by the image's base name, so one pack that covers
  every disc is copied once per disc, or chosen for each disc in the picker.

## Tested discs

I have tested the following discs on hardware:

- Wachenröder
- Neon Genesis Evangelion (the first game)
- Black/Matrix
- Sega Rally Championship
- Magic Knight Rayearth
- Sakura Wars 2 (Sakura Taisen 2)
- Grandia


## Installing

Download `mcuapp.bin`, `ssfirm.bin` and `SSMaster.rbf` from the
[releases page](https://github.com/savaughn/kangaroo/releases). The first two
are the firmware and go in the `SAROO` folder on the SD card. `SSMaster.rbf` is
Kangaroo's FPGA bitstream, which you flash once from the Kangaroo menu.

Kangaroo has run on one cartridge and one console. Before you install, copy
your card's `SAROO` folder somewhere safe and keep SAROO's own `SSMaster.rbf`
at hand: it is how you put the cartridge's FPGA back.

### A card that already runs SAROO

1. In the card's `SAROO` folder, rename `mcuapp.bin` to `mcuapp_saroo.bin` and
   `ssfirm.bin` to `ssfirm_saroo.bin`. These are SAROO's own files, kept so
   you can go back.
2. Copy `mcuapp.bin` and `ssfirm.bin` into the `SAROO` folder.
3. Eject the card, put it in the cartridge and power on.
4. Update the FPGA (below).

Your games, saves and `saroocfg.txt` stay where they are. To go back to SAROO,
delete Kangaroo's two files and give SAROO's their old names. If you flashed
Kangaroo's bitstream, put SAROO's back as well: see
[Going back to SAROO's bitstream](#going-back-to-saroos-bitstream).

### A blank card

1. Format the card as FAT32 or exFAT.
2. Download `kangaroo-<version>-sd.zip` from the releases page and unzip it
   onto the card. It holds the `SAROO` folder with `mcuapp.bin`, `ssfirm.bin`,
   empty `ISO` and `TRANS` folders, and `SSMaster.rbf` in `update`. To set
   the card up by hand instead, make `SAROO` and `SAROO/ISO` and copy
   `mcuapp.bin` and `ssfirm.bin` into `SAROO`.
3. Put games in `/SAROO/ISO`, each in its own folder as
   `<Game>/game.cue` with its `.bin` files. `<Category>/<Game>/game.cue` and a
   loose `.iso` or `.cue` also work.
4. Put a translation pack next to its game's `.cue` with the same base name
   (`game.cue`, `game.lang`). A pack for a real disc goes in `/SAROO/TRANS` as
   `<product-id>_<version>.lang`, or `<product-id>.lang` for a pack that
   covers several discs.
5. Put the card in the cartridge and power on.
6. Update the FPGA (below).

Nothing else is needed on the card. `saroocfg.txt` is optional, and Kangaroo
makes its save and settings files when it first needs them.

### Updating the FPGA

The menu comes up on the bitstream the cartridge already has, but some of
Kangaroo's features need its own: the SD backup cartridge, Manage saves,
switching both cart LEDs, and running the games SAROO patches for ASR timing
unpatched. Translation packs and real-disc boot don't use anything it adds,
but install it anyway: it is the bitstream Kangaroo is tested on. Do this
once, after Kangaroo is on the card.

1. Make an `update` folder inside `SAROO` and copy `SSMaster.rbf` into it.
   A card set up from the release zip already has it.
2. In the Kangaroo menu, choose Start → Update FPGA now.
3. Power cycle the console when it says the update succeeded.

This is the only step that changes the cartridge itself. The firmware files
stay on the card.

#### Going back to SAROO's bitstream

Copy SAROO's own `SSMaster.rbf` into `/SAROO/update/` and start the
cartridge on SAROO's firmware. When that file is there, SAROO's menu shows an
entry that updates the FPGA. Run it, then power cycle the console.

If you build from source on a Mac, `firmware/install.sh` does the copying for
you: see [Building the firmware](#building-the-firmware).

## Features

**Translations**

- **`.lang` translation packs.** For a game on the SD card, a pack is found
  next to the game's `.cue` or `.iso`, or in `/SAROO/TRANS/`. For a disc in the
  Saturn's own drive, it is `/SAROO/TRANS/<product-id>_<version>.lang`, then
  `/SAROO/TRANS/<product-id>.lang`, which can list several discs or pressings.
  A pack for an SD-card game can list several too.
  The extension is the same for every language. The loader checks the product and
  version, the boot-sector and file CRCs and the entry bytes before it uses a
  pack. A pack that fails a check is not used, and the game boots untranslated.
- **Pick a pack per game (Z).** On a game row, Z lists Automatic, None and each
  matching pack. The choice is saved in `/SAROO/trans.txt`.
- **Subtitles, video text and in-game text.** The code that draws them is in
  the pack, in cartridge RAM. The firmware has no per-game code.
- Packs are optional: a normal build needs none. Format and limits are in
  [`firmware/TRANSLATION.md`](firmware/TRANSLATION.md).

**Booting games**

- **Patch-free SD-card games.** Games in `/SAROO/ISO` boot through the stock
  BIOS with no BIOS or game patches, unless a translation pack is loaded for
  them. The MCU models a real drive's seek times, BUSY windows, sector
  streaming and authentication.
- **Region-free SD-card games.** The menu reads the console's area code and
  passes it to the MCU. If a disc's IP doesn't list that area, the MCU
  rewrites the area fields in the sectors it serves, so the BIOS accepts the
  disc on a console from any region.
- **Region-free discs in the Saturn's own drive.** "Boot the CD in the drive"
  (also automatic at power-on) boots a disc from the console's drive from the
  menu. Pressed discs for the console's area and audio CDs go through the
  stock BIOS. Foreign discs and CD-Rs are loaded by the BIOS's own loader,
  with the JHL auth hack for CD-Rs. Hold a button at power-on to reach the
  menu instead. The menu sets up the drive the way the BIOS does before it
  reads the disc's header (ECC and read retries) and restarts a read that
  stops on an error.
- **Drive-off cart boot (`cart_boot = 1`).** Boots an SD-card game so the
  console's CD drive stays silent after the reset. Set globally or per game
  in `saroocfg.txt`.
- **Kangaroo's FPGA bitstream** (`firmware/fpga/`). Its SDRAM scheduler lets
  games that SAROO patches for ASR timing run unpatched.

**Menu**

- All, Favorites, Recent and Categories views, with the game list sorted by
  title. Favorites and recent games persist on the card.
- Start page with build information and the **Update FPGA** row, which
  flashes the bitstream in `/SAROO/update`, with a progress modal and a
  power-cycle prompt on success.
- **Cart LED switch** under Start → System settings turns both debug LEDs off or on. The
  choice is saved in `/SAROO/leds.txt` and survives a power cycle.
- **Physical-disc translations** under Start → System settings enables or
  disables automatic matching packs for original discs. It defaults to On,
  survives power cycles, and works independently of the save destination.
- Boot log of the CD-block commands, written to `/SAROO/fw_bootlog.txt`. For
  a disc in the Saturn's own drive it also records where a failed boot
  stopped, with the drive statuses it saw, and whether a pack matched the
  disc and, if not, why.
- Start page **Manage saves** opens the BIOS Memory Manager over a card kept in
  `/SAROO/BACKUP/CONSOLE/`, so console saves can be copied to the SD card by
  hand. Needs the new bitstream and firmware.

**Saves**

- **System-memory saves.** Open **Start → System settings** and choose
  **Console memory** (default) or **SD card (emulated)**. The global setting
  applies to SD images and physical discs, with or without a translation pack.
  SD mode uses a 64 KB slot in SAROO's `SS_SAVE.BIN`; a matching product ID
  shares saves between disc and image launches. No per-game save configuration
  is needed. Switching destinations does not copy existing saves.
- **Backup cartridge.** `backup = cart` independently exposes the SD-backed
  512 KB cartridge when the selected cartridge mode and FPGA support it.
  Saves are `/SAROO/BACKUP/<product id>/NAME.BUP` files. System-memory routing
  preserves RAM-cart modes.
- **Limits.** BIOS 1.03 cannot use the SD system-memory hook, and `rom:` games
  keep console memory. A power cut during a system-memory save can damage that game's
  slot. Details are in [`firmware/SD_SAVES.md`](firmware/SD_SAVES.md) and
  [`firmware/fpga/SAVES.md`](firmware/fpga/SAVES.md).

**Screenshots**

- Press **Y** on a Kangaroo menu screen to save a 320×240 BMP in
  `/SAROO/SCREENSHOTS`. See [`firmware/SCREENSHOTS.md`](firmware/SCREENSHOTS.md).

**Install**

- `firmware/install.sh` copies the firmware to the card, keeps SAROO's own
  files as `*_saroo.bin`, and ejects the card. It stages an FPGA bitstream
  only when `FPGA_RBF` is set, so a bitstream goes through the SDRAM check
  before it reaches a card. `--restore` puts SAROO's files back.
- Debug builds in `firmware/mcu/bootdiag.c`: a read-only flash and SDRAM test,
  an FPGA recovery build that flashes `/SAROO/recover/SSMaster.rbf` at power-on,
  and boot log history. None is in a normal build.

See [`firmware/README.md`](firmware/README.md) for the details and limits of
each feature.

## What's in here

| Path | What it is |
|---|---|
| `firmware/` | **Kangaroo** itself: the MCU app (`mcu/`) and Saturn menu + boot stub (`saturn/`). Start here. |
| `toolchain/` | Native macOS `sh-elf` GCC 3.4.3 toolchain that builds the Saturn side (see below). |
| `emu/` | Emulators for testing: a Unicorn STM32H750 harness (`fwtest.py`) and a headless Mednafen Saturn. |
| `tests/cdtiming/` | Differential timing harness that measures a real SAROO drive — the ground truth Kangaroo is fitted to. |
| `mcu-gcc/` | Earlier port of SAROO's MCU app to `arm-none-eabi-gcc` (reference baseline). |

Translation pack sources, build tools, and game-specific code live in the
separate [roo.lang repository](https://github.com/savaughn/roo.lang).
Kangaroo retains the game-independent `.lang` pack loader; see
[the loader reference](firmware/TRANSLATION.md) for its format and limits.

The upstream `SAROO/` and `reference/` clones and the built toolchain
(`toolchain/sh-elf/`) are git-ignored. The firmware build needs `SAROO/`
(its `Firm_MCU` sources) and the toolchain.

## Built on SAROO

Kangaroo only exists because of tpunix's [SAROO](https://github.com/tpunix/SAROO),
and it inherits a lot from it:

- **The cartridge and its FPGA.** The board is tpunix's design, and Kangaroo
  starts on SAROO's FPGA bitstream. Its own bitstream (`firmware/fpga/`) adds
  a new SDRAM scheduler, which lets ASR-patch games run unpatched, and the
  backup cartridge window; the rest of the FPGA is SAROO's, unchanged. The FPGA is what bridges the
  Saturn's cartridge bus to the STM32, exposes the emulated CD block's
  registers, and streams CD audio over I2S — none of that is reinvented here.
- **The CD-block interface.** Kangaroo rewrites the CD block's timing and
  command handling, but the register map, the command set, and the overall
  "MCU answers the Saturn's CD-block requests" design come from SAROO's
  firmware (`Firm_MCU`, `Firm_Saturn`).
- **The SD-card and config conventions.** The `/SAROO/ISO` folder layout,
  `.cue`/`.iso` handling, and the `saroocfg.txt` format (including SAROO's
  `[<product ID>]` sections) are SAROO's, so an existing SAROO SD card works
  as-is. Existing system-memory saves carry over when the global SD setting
  is enabled, using SAROO's `SS_SAVE.BIN`. Otherwise Kangaroo writes to the
  console's own backup memory, or with `backup = cart` to its own
  `/SAROO/BACKUP/<product id>/NAME.BUP` files, not SAROO's.
- **The build target.** The `sh-elf` toolchain versions (GNUSH v0501) are the
  ones tpunix builds with, so the Saturn side matches a known-good setup.

Where Kangaroo goes its own way is the firmware itself: rather than patching
the BIOS and each game in memory (SAROO's `game_patch.c`), it models a real
drive's timing so games boot through the stock BIOS unpatched. See
[`firmware/README.md`](firmware/README.md) for the specifics.

## Building the Saturn toolchain

The Saturn side needs a `sh-elf` toolchain matching what tpunix (SAROO's
author) builds with — GNUSH v0501 from SaturnOrbit: **GCC 3.4.3, binutils
2.15, newlib 1.12.0**. The versions matter: firmware built with a modern GCC
hangs at "Game Booting" (see
[tpunix/SAROO#211](https://github.com/tpunix/SAROO/issues/211)). GNUSH ships
as a Windows-only installer that people usually run in a VM; `build.sh`
builds those same versions natively on macOS instead.

Built on macOS with Apple Silicon (arm64). Needs Xcode command line tools
and Homebrew `automake` (only for its modern `config.guess`/`config.sub`).

```bash
cd toolchain && ./build.sh
```

Installs to `toolchain/sh-elf` (override with `PREFIX=...`). Takes ~4 minutes.
Builds are deterministic: two clean toolchain builds give byte-identical output.

## Building the firmware

```bash
export PATH="$PWD/toolchain/sh-elf/bin:$PATH"
make -C firmware/mcu          # -> firmware/mcu/build/mcuapp.bin  (needs arm-none-eabi-gcc)
make -C firmware/saturn       # -> firmware/saturn/ssfirm.bin
```

Then run `firmware/install.sh` with the SD card mounted. It copies both files
to `/SAROO` and ejects the card. To stage a bitstream for the menu's Update FPGA
row, add `FPGA_RBF=/path/to/SSMaster.rbf`. `firmware/install.sh --restore` puts
SAROO's own files back.

See [`firmware/README.md`](firmware/README.md) for how a game boots, what
differs from SAROO's MCU firmware, the menu, and `saroocfg.txt`.

## Toolchain patches (`toolchain/patches/`)

| Patch | Why |
|---|---|
| `gcc-3.4.3-darwin-arm64.patch` | `insn_gen_fn` and the `move_by_pieces`/`store_by_pieces` callbacks are declared variadic (`rtx (*)(rtx, ...)`) but point to fixed-argument functions. Apple's arm64 ABI passes variadic args on the stack, so cc1 segfaults on the first expander call. Made them unprototyped instead. |
| `binutils-2.15-clang.patch` | clang rejects `extern` arrays of incomplete struct type in `tc-sh.h`; moved the declaration after `struct relax_type` is defined. |
| `newlib-1.12.0-makedoc.patch` | Missing `<stdlib.h>`/`<string.h>` in a host tool. Implicit `malloc` would truncate pointers on 64-bit. |

`build.sh` also builds host code with `-std=gnu89` plus some `-Wno-*` flags,
disables `_FORTIFY_SOURCE` (binutils' `ar` deliberately writes one byte past
each header field), and skips the info manuals.

## License

Kangaroo is a modified version of [SAROO](https://github.com/tpunix/SAROO) by
tpunix and, like SAROO, is licensed under the GNU General Public License,
version 3.0 only (GPL-3.0-only). See [`LICENSE`](LICENSE) for the full text
and [`NOTICE`](NOTICE) for which parts come from SAROO and which third-party
components keep their own terms. The SEGA system area binaries in
`firmware/saturn/sega/` are not covered by the GPL.
