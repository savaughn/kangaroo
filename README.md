# Kangaroo

Patch-free firmware for the [SAROO](https://github.com/tpunix/SAROO) Saturn
flash cartridge, developed on macOS.

SAROO boots games by patching the BIOS and each game in memory (a table of
~80 per-game workarounds in `game_patch.c`). **Kangaroo does neither.** It
makes the cartridge's emulated CD block behave like a real Saturn drive —
true seek times, BUSY windows, sector-rate streaming, 4.45 s authentication —
so games boot through the stock BIOS with no patches. The name is a nod to
SAROO: a kangaroo carries its joey in a pouch, alive and untouched, the way
this firmware carries games to the Saturn without cutting them open.

**Status (2026-10-31):** OutRun (JP) boots and plays with CD audio on real
hardware, no patches. See [`firmware/README.md`](firmware/README.md) and
[`firmware/COMPAT.md`](firmware/COMPAT.md).

## What's in here

| Path | What it is |
|---|---|
| `firmware/` | **Kangaroo** itself: the MCU app (`mcu/`) and Saturn menu + boot stub (`saturn/`). Start here. |
| `toolchain/` | Native macOS `sh-elf` GCC 3.4.3 toolchain that builds the Saturn side (see below). |
| `emu/` | Emulators for testing: a Unicorn STM32H750 harness (`fwtest.py`) and a headless Mednafen Saturn. |
| `tests/cdtiming/` | Differential timing harness that measures a real SAROO drive — the ground truth Kangaroo is fitted to. |
| `mcu-gcc/` | Earlier port of SAROO's MCU app to `arm-none-eabi-gcc` (reference baseline). |
| `tools/` | Misc tooling (cover art, translation packs). |

The upstream `SAROO/` and `reference/` clones, the built toolchain, and
Mednafen sources are kept out of git — see `.gitignore`.

## Building the Saturn toolchain

The Saturn side needs a `sh-elf` toolchain matching what tpunix uses (GNUSH
v0501 from SaturnOrbit): **GCC 3.4.3, binutils 2.15, newlib 1.12.0**. No XP
VM. See [tpunix/SAROO#211](https://github.com/tpunix/SAROO/issues/211):
firmware built with modern GCC hangs at "Game Booting".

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
./firmware/install.sh         # copy to the SD card, keeping SAROO's as *_saroo.bin
```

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
