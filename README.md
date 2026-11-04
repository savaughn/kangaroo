# Kangaroo

Now that I have fully embraced the era of AI slop-fest, I present to you, reader, a patch-free firmware for the [SAROO](https://github.com/tpunix/SAROO) Saturn flash cartridge. Kangaroo's priority is that games launch through the stock BIOS with no patches to the BIOS or the game. To make that work, the cartridge updates its CD-block timings to emulate a real Saturn disc drive: true seek times, BUSY windows, sector-rate streaming, and 4.45 s authentication.

The main push for this firmware is translation. Kangaroo loads `.eng` translation packs built with [roo.lang](https://github.com/savaughn/roo.lang) for games on the SD card. A pack adds its own code to the game, so a translated game is the one case where Kangaroo changes game code.

<img width="960" height="720" alt="image-1793516716156" src="https://github.com/user-attachments/assets/267310d9-5e61-4f94-bbd6-0cc1a80a7a33" />

## Features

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
  menu instead.
- **Drive-off cart boot (`cart_boot = 1`).** Boots an SD-card game so the
  console's CD drive stays silent after the reset. Set globally or per game
  in `saroocfg.txt`. Verified on hardware with OutRun (Japan), which plays
  with CD audio.
- **Optional FPGA SDRAM scheduler** (`firmware/fpga/`). Lets games that
  SAROO patches for ASR timing run unpatched. Six such games run on hardware;
  on the stock bitstream, five of them fail.

**Translations**

- **`.eng` translation packs for SD-card games.** A pack is found next to the
  game's `.cue` or `.iso`, or in `/SAROO/TRANS/`. The loader checks the product
  and version, the boot-sector and file CRCs and the entry bytes before it
  uses a pack. A pack that fails a check is not used, and the game boots
  untranslated.
- **Pick a pack per game (Z).** On a game row, Z lists Automatic, None and each
  matching pack. The choice is saved in `/SAROO/trans.txt`.
- The pack check and the Z panel have not run on hardware yet. Packs are
  optional: a normal build needs none. Format and limits are in
  [`firmware/TRANSLATION.md`](firmware/TRANSLATION.md).

**Menu**

- All, Favorites, Recent and Categories views, with the game list sorted by
  title. Favorites and recent games persist on the card.
- Start page with build information and the **Update FPGA** row, which
  flashes the bitstream that `install.sh` staged, with a progress modal and a
  power-cycle prompt on success.
- **Cart LED switch** on the Start page turns both debug LEDs off or on. The
  choice is saved in `/SAROO/leds.txt` and survives a power cycle.
- Boot log of the CD-block commands, written to `/SAROO/fw_bootlog.txt`.
- Start page **Manage saves** opens the BIOS Memory Manager over a card kept in
  `/SAROO/BACKUP/CONSOLE/`, so console saves can be copied to the SD card by
  hand. Needs the new bitstream and firmware; not run on a console.

**Saves**

- **SD saves per game.** On a game row, press Z, then X, to switch **Saves**
  between console memory (the default) and the SD card. A game set to SD card
  gets two devices:
  - A 64 KB system memory, a slot of SAROO's `SS_SAVE.BIN`, so saves made with
    stock SAROO are found.
  - An emulated 512 KB backup cart, one file per save at
    `/SAROO/BACKUP/<product id>/NAME.BUP`. It needs the new bitstream. It comes
    with the setting unless `saroocfg.txt` names a cart mode for the game.

  There are no per-game patches. This boot skips the BIOS's disc checks,
  including the region check. Tested on a Saturn: OutRun (Japan) found its stock
  save and kept its settings through a Reset and a power cycle, and Dragon Force
  (USA) wrote to both devices.
- **Limits.** For a game that needs the RAM cart, set `cart = 4m` in
  `saroocfg.txt` before switching it to SD saves; otherwise it boots without
  one. A game with a `cart =` line gets system memory only. BIOS 1.03 has no SD
  saves, and `rom:` games don't get them either. An SD game can't see saves in
  the console's own memory. Power cut during a system-memory save can damage
  that game's slot. Details are in
  [`firmware/SD_SAVES.md`](firmware/SD_SAVES.md) and
  [`firmware/fpga/SAVES.md`](firmware/fpga/SAVES.md).

**Install**

- `firmware/install.sh` copies the firmware to the card, keeps SAROO's own
  files as `*_saroo.bin`, and ejects the card. It stages an FPGA bitstream
  only when `FPGA_RBF` is set, so a bitstream goes through the SDRAM check
  before it reaches a card. `--restore` puts SAROO's files back.
- Debug builds in `firmware/mcu/bootdiag.c`: a read-only flash and SDRAM test,
  an FPGA recovery build that flashes `/SAROO/recover/SSMaster.rbf` at power-on,
  and boot log history. None is in a normal build.

**Not yet**

- Ripping a disc in the drive to the SD card. The plan is now a homebrew disc
  image in `/SAROO/ISO/Disc Ripper/`, not a menu feature, and it is on hold
  ([`firmware/RIP_TO_SD.md`](firmware/RIP_TO_SD.md)). Only its measuring step,
  **Drive diagnostics** on the Start page, is written; it has not run on
  hardware.
- Time played per game. The plan is a draft in
  [`firmware/PLAY_TIME.md`](firmware/PLAY_TIME.md); nothing is implemented.
- MCU app and ssfirm updates from the Start page are written and pass the
  emulator test, but have not run on hardware
  ([`firmware/FIRMWARE_UPDATE.md`](firmware/FIRMWARE_UPDATE.md)). `install.sh`
  is still the way to install the first time.
- Loading Dragon Force's saves back, its Suspend option, RAM-cart games with SD
  saves on, and Manage saves have not run on a Saturn.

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
separate private [roo.lang repository](https://github.com/savaughn/roo.lang).
Kangaroo retains the game-independent `.eng` loader; see
[the loader reference](firmware/TRANSLATION.md) for its format and limits.

The upstream `SAROO/` and `reference/` clones and the built toolchain
(`toolchain/sh-elf/`) are git-ignored. The firmware build needs `SAROO/`
(its `Firm_MCU` sources) and the toolchain.

## Built on SAROO

Kangaroo only exists because of tpunix's [SAROO](https://github.com/tpunix/SAROO),
and it inherits a lot from it:

- **The cartridge and its FPGA.** The board is tpunix's design, and Kangaroo
  runs on SAROO's FPGA bitstream. An optional rebuild with a new SDRAM
  scheduler (`firmware/fpga/`) lets ASR-patch games run unpatched; the
  rest of the FPGA is SAROO's, unchanged. The FPGA is what bridges the
  Saturn's cartridge bus to the STM32, exposes the emulated CD block's
  registers, and streams CD audio over I2S — none of that is reinvented here.
- **The CD-block interface.** Kangaroo rewrites the CD block's timing and
  command handling, but the register map, the command set, and the overall
  "MCU answers the Saturn's CD-block requests" design come from SAROO's
  firmware (`Firm_MCU`, `Firm_Saturn`).
- **The SD-card and config conventions.** The `/SAROO/ISO` folder layout,
  `.cue`/`.iso` handling, and the `saroocfg.txt` format (including SAROO's
  `[<product ID>]` sections) are SAROO's, so an existing SAROO SD card works
  as-is. Saves carry over only for a game whose Z panel row is set to the SD
  card, which uses SAROO's `SS_SAVE.BIN`. Otherwise Kangaroo writes to the
  console's own backup memory, or with `backup = cart` to its own
  `/SAROO/BACKUP/<product id>/NAME.BUP` files, not SAROO's. The Z panel's SD
  card setting also gives the emulated backup cart, with those same files.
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

Tested on macOS 13.6 / Apple Silicon (arm64). Needs Xcode command line tools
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
