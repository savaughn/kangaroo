# SAROO MCU app with GCC

Builds SAROO's STM32H750 MCU firmware (the Keil **App** target) with
`arm-none-eabi-gcc` instead of Keil MDK. The flash bootloader is not rebuilt;
it stays as it is on the cart.

```bash
make                                         # ../SAROO/Firm_MCU -> build/mcuapp.bin
make SRC=../reference/src-v0.7/Firm_MCU BUILD=build-v0.7
```

The source list is read from each checkout's `ssmaster.uvprojx`
(`uvsources.py`), so any tagged version builds without editing the Makefile.

## How it runs on the cart

The bootloader in flash copies `/SAROO/mcuapp.bin` from the SD card into
ITCM at `0x00000000` on every boot, loads MSP from word 0 and jumps to the
reset vector. To test a build, replace that file; to undo, put the original
back. Nothing is flashed.

## What replaces Keil

| Keil / armcc | Here |
|---|---|
| `startup_stm32h750xx.s` vector table | `vectors.c`, generated from that file by `gen_vectors.py` (166 entries) |
| `Reset_Handler` + `__main` | `startup.c`: `SystemInit`, copy `.data`, zero `.bss`, `main` |
| HardFault stub calling `do_hardfault` | `fault.S` |
| Scatter file from the target dialog | `app.ld`: code in ITCM (64 KB), data in DTCM (128 KB) |
| RTX5 5.5.1 library from the Keil pack | Same version built from CMSIS_5 `5.6.0` source (`deps/`) |
| Keil STM32H7 DFP headers | ST `cmsis_device_h7` |
| MicroLIB | newlib-nano, string functions only (SAROO's `malloc` uses RTX memory) |

## Source changes (`saroo-mcu-gcc.patch`)

- `inc/main.h`: armcc's `__disable_irq()` returns the previous PRIMASK, and
  SAROO's `disable_irq()` relies on that. CMSIS-GCC's returns `void`, so the
  GCC branch reads PRIMASK first.
- `malloc` is declared with `size_t`; on arm-none-eabi `uint32_t` is
  `unsigned long` and clashed with `<stdlib.h>`.

Both are guarded or type-only; Keil builds are unaffected.

## Size

| Version | Keil | GCC `-Os` |
|---|---|---|
| v0.7 | 61,520 | 58,356 |
| HEAD | — | 59,672 |

`-O2` overflows the 64 KB ITCM by about 2.9 KB.

## Checks done

- Vector table, reset entry and `.data` load address verified in the image.
- Only `mem*`/`str*`, `ctype` and 64-bit division come from the libraries;
  no libc allocator is linked (`-fno-builtin-malloc` keeps it that way).
- FPGA registers are `volatile`; delays use TIM6; spin-waits on shared state
  all call functions, so GCC re-reads the state like armcc.
- Boots and serves CD-block commands identically to the Keil build in the
  emulator (`../emu`, see its README for the test and its limits).
- **Verified on hardware (2026-10-30)**, v0.7 GCC build on a JP Saturn: SAROO
  menu, OutRun (JP) from the SD image with in-game CDDA audio, and the real
  disc via Load Game Disc. To go back to Keil, copy `mcuapp_keil_v0.7.bin`
  over `/SAROO/mcuapp.bin`.

## Dependencies

`deps/` holds sparse checkouts of
[CMSIS_5](https://github.com/ARM-software/CMSIS_5) at tag `5.6.0` (RTX
5.5.1, Core, RTOS2) and
[cmsis_device_h7](https://github.com/STMicroelectronics/cmsis_device_h7).
