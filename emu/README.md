# STM32H750 emulator for SAROO's MCU app

Runs a SAROO `mcuapp.bin` (the image the bootloader copies to ITCM) on
Unicorn's Cortex-M7, with just enough of the board modelled to boot it, mount
the SD card, load a disc image and answer CD-block commands. It exists to
check that the GCC build of the MCU firmware (`../mcu-gcc`) behaves the same
as the Keil build that is known to work on the cart.

```bash
python3 -m venv .venv && .venv/bin/pip install unicorn==2.1.4 pyelftools
.venv/bin/python mkdisc.py cards/disc/SAROO/ISO/TESTDISC   # synthetic disc
./mkimage.sh disc.img cards/disc                            # FAT32 SD image
.venv/bin/python cdtest.py ../mcu-gcc/build-v0.7/mcuapp.bin
```

| File | What it does |
|---|---|
| `stm32h7.py` | The machine: memory map, NVIC/SysTick/exception entry and return, UART4 + DMA console, SDMMC1 with IDMA, TIM6, EXTI, and the MCU side of the FPGA (CD-block registers, HIRQ, FIFO, SS command channel) |
| `run.py` | Boot an image and print its console |
| `bootcmp.py` | Boot Keil and GCC v0.7 on `basic.img`, compare console, peripheral trace and the Saturn SDRAM image |
| `cdtest.py` | Act as the Saturn: set SAROO_EN, list and load disc 0, then Init, TOC, Play, sector reads, Seek and CDDA play, with checks |
| `mkdisc.py` | Write a cue/bin: Mode 1 data track (each sector tagged with its FAD) and an audio track with a stored 2 s pregap |
| `mkimage.sh` | Build a raw MBR + FAT32 card image from a directory with `hdiutil` |
| `probe_exc*.py` | How Unicorn reports SVC and EXC_RETURN in M-class mode |

## Results (2026-10-30)

| Image | `cdtest.py` |
|---|---|
| Keil v0.7 (the cart's current `mcuapp.bin`) | PASS |
| GCC v0.7 (`build-v0.7/mcuapp.bin`) | PASS |
| Keil v0.9 release | PASS |
| GCC HEAD (`build/mcuapp.bin`) | PASS |

Keil and GCC builds of the same source give the same CD-block responses, HIRQ
values, TOC, sector data and CDDA position for every command. They give the
same 48,869 peripheral accesses during boot, in the same order. They leave a
byte-identical Saturn SDRAM image (`ssfirm.bin` loaded at `0x61000000`). The
differences are the build date string, the UART DMA buffer addresses and
about 5% more instructions in the GCC sector path.

## What it does not cover

- Real timing. Cycles are counted as one per halfword of code, so latencies
  are only good for comparing two builds.
- The FPGA itself. The FIFO, HIRQ and IRQ line are modelled from the MCU's
  side, as `doc/SAROO技术点滴.txt` and the source describe them.
- CDDA audio output (I2S DMA is only paced), USB, FPGA and flash update.
- Caches. SAROO's app never enables the D-cache, so DMA buffer placement
  can't cause coherence differences between the builds.

## Notes

- RTX ticks at 100 Hz (`OS_TICK_FREQ`). SD init runs several `osDelay(10)`
  calls, so boot to the `stm32>` prompt takes about 350 ms of emulated time.
- The emulator stops Unicorn at the next block when a device raises an IRQ.
  Stopping inside an MMIO callback makes Unicorn replay the access.
- FIFO words reach the Saturn in memory byte order.
- With the default `sector_delay=0`, SAROO buffers a 16-sector play in about
  1.4 ms, which is roughly 11,000 sectors/s. A real drive manages 150 at 1x
  and 300 at 2x. Seek reaches PAUSE immediately. This matches what
  `tests/cdtiming` measured on the cart.
