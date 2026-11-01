# Kangaroo

Now that I have fully embraced the era of AI slop-fest, I present to you, reader, a patch-free firmware for the [SAROO](https://github.com/tpunix/SAROO) Saturn flash cartridge. Kangaroo works by making the cartridge's emulated CD block behave like a real Saturn drive — true seek times, BUSY windows, sector-rate streaming, 4.45 s authentication — so games boot through the stock BIOS with no patches.

<img width="960" height="720" alt="image-1793516716156" src="https://github.com/user-attachments/assets/267310d9-5e61-4f94-bbd6-0cc1a80a7a33" />

## What's in here

| Path | What it is |
|---|---|
| `firmware/` | **Kangaroo** itself: the MCU app (`mcu/`) and Saturn menu + boot stub (`saturn/`). Start here. |
| `toolchain/` | Native macOS `sh-elf` GCC 3.4.3 toolchain that builds the Saturn side (see below). |
| `emu/` | Emulators for testing: a Unicorn STM32H750 harness (`fwtest.py`) and a headless Mednafen Saturn. |
| `tests/cdtiming/` | Differential timing harness that measures a real SAROO drive — the ground truth Kangaroo is fitted to. |
| `mcu-gcc/` | Earlier port of SAROO's MCU app to `arm-none-eabi-gcc` (reference baseline). |
| `tools/` | Misc tooling (cover art, translation packs). |

The upstream `SAROO/` and `reference/` clones, the built toolchain.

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
  as-is — though saves don't carry over, since Kangaroo writes to the
  console's own backup memory rather than SAROO's SD-card save files.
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

Then copy `mcuapp.bin` and `ssfirm.bin` to `/SAROO` on the SD card.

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
