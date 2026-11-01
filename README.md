# SAROO Saturn firmware toolchain for macOS

Native macOS build of the `sh-elf` toolchain that matches what tpunix uses
(GNUSH v0501 from SaturnOrbit): **GCC 3.4.3, binutils 2.15, newlib 1.12.0**.
No XP VM. See [tpunix/SAROO#211](https://github.com/tpunix/SAROO/issues/211):
firmware built with modern GCC hangs at "Game Booting".

Tested on macOS 13.6 / Apple Silicon (arm64). Needs Xcode command line tools
and Homebrew `automake` (only for its modern `config.guess`/`config.sub`).

## Build the toolchain

```bash
cd toolchain && ./build.sh
```

Installs to `toolchain/sh-elf` (override with `PREFIX=...`). Takes ~4 minutes.

## Build the firmware

```bash
export PATH="$PWD/toolchain/sh-elf/bin:$PATH"
make -C SAROO/Firm_Saturn
```

Output is `SAROO/Firm_Saturn/ssfirm.bin`. The official release ships this file
as `SAROO/ssfirm.bin` on the SD card.

## How close is it to the official build?

Building the `v0.9` tag and comparing against `firm_v0.9.rar`:

- `ssfirm.bin` is the same size (484,246 bytes); the CJK font tail is identical.
- Real code: 70,876 bytes (ours) vs 71,500 (official). The gap is compiler
  codegen. GNUSH is KPIT's patched GCC 3.4, and their patches were never
  published. libc only contributes `memcpy`/`memset`.
- Builds are deterministic: two clean toolchain builds give byte-identical firmware.

**Verified on hardware (2026-10-30):** the `v0.9` tag built with this
toolchain boots games on a real SAROO cart (v0.9 MCU/FPGA firmware), so the
modern-GCC "Game Booting" hang does not occur.

## Patches (`toolchain/patches/`)

| Patch | Why |
|---|---|
| `gcc-3.4.3-darwin-arm64.patch` | `insn_gen_fn` and the `move_by_pieces`/`store_by_pieces` callbacks are declared variadic (`rtx (*)(rtx, ...)`) but point to fixed-argument functions. Apple's arm64 ABI passes variadic args on the stack, so cc1 segfaults on the first expander call. Made them unprototyped instead. |
| `binutils-2.15-clang.patch` | clang rejects `extern` arrays of incomplete struct type in `tc-sh.h`; moved the declaration after `struct relax_type` is defined. |
| `newlib-1.12.0-makedoc.patch` | Missing `<stdlib.h>`/`<string.h>` in a host tool. Implicit `malloc` would truncate pointers on 64-bit. |

`build.sh` also builds host code with `-std=gnu89` plus some `-Wno-*` flags,
disables `_FORTIFY_SOURCE` (binutils' `ar` deliberately writes one byte past
each header field), and skips the info manuals.
