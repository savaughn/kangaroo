# Headless Saturn with our CD block

Mednafen 1.32.1's Saturn emulator, run without a window or audio, with its
CD block swappable for **our firmware's CD-block code**. The code is
`firmware/mcu/cdb.c`, `drive.c`, `disc.c` and `audio.c`, compiled for the Mac
as they are. The real BIOS boots the disc through our command handling, drive
timing and auth answer, the same way it does on the cart after the SYSRES
handover. Our Saturn menu isn't run here.

Use it to find CD-block bugs without SD-card swaps. Both CD blocks write the
command log the cart keeps (`fw_bootlog.txt` format), so you can diff our
answers against Mednafen's for the same game, or against a log from the real
cart.

## Build

```bash
cd emu/mednafen
./build.sh
```

The first build configures and compiles Mednafen, which takes a few minutes.
After that, `./build.sh` rebuilds only what changed. Re-run it after editing
`firmware/mcu/*.c`. It needs Xcode's clang and Homebrew `zlib`, `flac`,
`libvorbis` and `lzo` (`sdl2` too, but only the unused stock frontend links it).

The source is `mednafen-1.32.1/`, the release tarball from mednafen.github.io
(also kept in `dl/`). The only change to it is `src/ss/cdb.cpp`, saved as
`patches/mednafen-1.32.1-saroo.patch`. To start from a clean copy:

```bash
tar xf dl/mednafen-1.32.1.tar.xz && mv mednafen mednafen-1.32.1
patch -p1 -d mednafen-1.32.1 < patches/mednafen-1.32.1-saroo.patch
```

## Run a game

```bash
./ssrun --cue "/path/Game (Japan).cue" --out runs/game --seconds 30 --shot 5,10,20
```

| Option | |
|---|---|
| `--backend saroo\|stock` | Our firmware (default) or Mednafen's CD block |
| `--seconds N` | Emulated seconds to run (default 30) |
| `--shot t1,t2,…` / `--shot-every S` | Screenshots at those emulated times |
| `--shot-from T` | With `--shot-every`, start the series at T + S instead of S |
| `--press t:button[:dur]` | Press a pad button at time t (`start`, `a`, `b`, `c`, `x`, `y`, `z`, `up`, `down`, `left`, `right`, `ls`, `rs`), e.g. `--press 25:start` |
| `--fast` | Firmware "fast" timing (no seek or sector delays) |
| `--busy-us N` | Override the firmware's `BUSY_US` (test hook, see below) |
| `--latency-ns N` | Delay from the FPGA IRQ to the MCU handler (default 2000) |
| `--fwlog N` | Firmware `LOG()` level for its console (default 1) |
| `--bios-jp F` / `--bios-us F` | BIOS images (defaults: `~/Documents/bios/sega_101.bin`, `mpr-17933.bin`). The region comes from the disc unless `--region` is given. |
| `--region R` | Console region (`jp`, `na`, `eu`, `kr`, `tw`, `as`, `br`, `la`); also hands the firmware that area code, as the menu's `MC_AREA` does, so the region-free IP patch runs. `MDFN_SS_CDB_AREA=0` turns the patch off (the BIOS then rejects foreign discs). |
| `--cart auto\|none\|backup\|…` | Mednafen's `ss.cart` (default auto) |
| `--cart-rom F` | ROM for `--cart ar4mp` (Mednafen's `ss.cart.satar4mp_path`), loaded at CS0 like a cartridge program |
| `--pack F` | Load translation pack F (`--backend saroo`). Without it, the pack next to the cue is used, as on the cart: `Game.lang`. |
| `--dump ADDR:LEN:FILE` | At the end of the run, write Saturn memory to FILE (work RAM, or the SAROO window at `0x02800000` with `--backend saroo`). Repeatable. |
| `--load ADDR:FILE[@T]` | Write FILE into work RAM at emulated time T (default 0). The BIOS clears work RAM while it starts, so data a test cartridge needs goes in after about 5 s: `@6`. Repeatable. |
| `-v` | Mednafen's own messages |

Output in `--out`:

- `shot_<t>.png`: the screen at time t.
- `frames.txt`: one line per second with a CRC of the picture. `same` marks
  a frame that didn't change, so a run of `same` is a hang.
- `cdb.log`: the CD-block command log. From the SAROO backend it is our
  firmware's own log, written by its `cdb_log_save()`. From the stock backend
  it is written in the same format.
- stderr: the firmware's console (`[mcu <time>] …`).

With `SSRUN_PC=file` in the environment, ssrun also writes the master SH-2's
PC and PR once per frame, to find where a game is waiting.

The emulator runs at about 4× real time on this Mac, so 30 s of Saturn takes
about 8 s.

### Both backends at once

```bash
./compare.sh "/path/Game.cue" 30 runs/game
```

This runs stock and SAROO side by side and writes `runs/game/{stock,saroo}/`,
`runs/game/shots.png` (one row of screenshots per backend) and
`runs/game/diff.txt`.

### A batch of games

```bash
python3 batch.py sample50.txt --out runs/sample50 --short-logs [--only NAME]
```

Runs every game in the list (Redump zip names, `#` comments, extra ssrun
options after ` :: `, where `press+S` moves the Start presses S s later on
both sides and `every=S` takes screenshots every S s instead of 3) on both backends for 90 s, with Start pressed at
20/35/50/65/80 s. The zips are read from the folder named by
`SATURN_IMAGE_LIBRARY` (default `~/saturn-images`). It unzips each into `~/saturn-scratch`, and deletes the
copy afterwards if it made it. Writes `runs/sample50/<game>/` (screenshots,
`shots.png`, trimmed logs, `diff.txt`), `results.json` and `summary.md`.

Our firmware authenticates in the real drive's 4.45 s; Mednafen takes about
0.13 s. Everything after the BIOS's auth therefore runs 4.33 s later on
ours, in every game. The batch shifts our presses, run length and
screenshots by that much (`AUTH_SHIFT`).

Verdicts, from 16×16 picture hashes:

- `pass`: ours reached a screen stock showed in its last third, or both
  ended on the same screen.
- `live`: ours showed stock's furthest recognisable screen at the same
  moment and an identical frame (same CRC in `frames.txt`) there or later,
  then both went into gameplay that plays out differently.
- `behind` / `differ`: stuck on an earlier screen, or nothing matches.

### Diff two logs

```bash
python3 cdbdiff.py runs/game/stock/cdb.log runs/game/saroo/cdb.log
python3 cdbdiff.py runs/game/saroo/cdb.log /Volumes/saturnsd/SAROO/fw_bootlog.txt   # vs the cart
```

It folds get-status polls and repeated identical commands, aligns the two
command sequences, and prints the first divergence of each kind, with
context:

- sequence: a command one side never sent
- status: different status byte for the same command
- response: different response words
- timing: the gap since the previous aligned command differs by more than
  `--time-ms`, default 50

Options: `--all` (every divergence), `--summary` (per-command counts),
`--no-polls`, `--no-fold`. Expect differences right from the start of a
run. Some are real behaviour differences worth reading (GetHwInfo,
AuthDevice's answer, how long SEEK lasts). Most later ones come from timing.
The useful question is where the two runs stop issuing the same commands.

`emu/cdbdiff.py` is a separate tool, written in another session; this one
lives here.

## How the SAROO backend works

```
Mednafen SH-2/SCU ──CDB_Read/Write──▶ cdb_saroo.inc ──▶ saroo/host.c ──▶ firmware/mcu/*.c
   (A-bus CS2)                        (time, IRQ)        FPGA model        (unchanged)
```

- `saroo/hostify.py` copies the four firmware sources into
  `build/saroo/gen/`. It rewrites FPGA register accesses as `fpga_rd()` /
  `fpga_wr()` calls and points the fixed SRAM addresses at host arrays, and
  changes nothing else. `#line` keeps compiler errors and debugger lines
  pointing at `firmware/mcu`. `firmware/` itself is never touched.
- `saroo/main.h` stands in for SAROO's `main.h`: types, an RTX-like
  semaphore and thread API, and TIM6, SPI2 and DMA1 as plain structs.
- `saroo/host.c` holds the rest:
  - **FPGA**: the CD-block side of `SSMaster.v`. CR1-4 and RESP, HIRQ set and
    clear, the HIRQ mask driving SCU interrupt 16, the 2048-word FIFO
    byte-swapped to the Saturn, and the FIFO IRQ points (empty, 256→255,
    1023→1024).
  - **MCU interrupt path**: `main.c`'s `irq_thread` loop runs when the IRQ
    line rises, after `--latency-ns`.
  - **Drive thread**: a pthread, but only one context ever runs. The
    emulator hands it the baton and waits until it blocks, so runs are
    deterministic.
  - **Timers and audio**: TIM6's one-shot fires `TIM6_DAC_IRQHandler`. The
    I2S DMA completes a buffer every 588 samples, calling
    `DMA1_Stream1_IRQHandler`. Finished buffers are fed to the SCSP as CDDA.
  - **Files**: FatFs calls go to host stdio.
- Firmware code runs in zero emulated time. Time moves only between calls:
  `now_us()` is emulated time, derived from Mednafen's CD clock (11.2896 MHz
  × the current SMPC clock ratio).
- Start-up does what the menu does before the reset: `MC_MOUNT` (disc_open,
  cdb_init, disc change), then `MC_BOOT` (log reset, `cdb_power_on`). A
  Saturn reset resets only the FPGA registers.
- Selection is by environment variable (`MDFN_SS_CDB=saroo`,
  `MDFN_SS_CDB_IMAGE`, `MDFN_SS_CDB_LOG`, …; see `saroo/cdb_saroo.inc`).
  `ssrun` sets these. The stock frontend `build/src/mednafen` would honour
  them too.
- Save states aren't supported with the SAROO backend.

### Test hooks

Constants in `TUNABLES` in `hostify.py` become host variables that keep the
firmware's value unless overridden. Right now that is only `BUSY_US`
(`--busy-us`). Add a name there to make another firmware constant tunable
per run.

## Results

The 50-game sample (`sample50.txt`) is summarised in `firmware/COMPAT.md`.
The first three games below are the original checks of the BUSY fix.

### Hardware hang reproduced (2026-10-31)

| Game | stock | SAROO (our firmware) | SAROO with `--busy-us 0` |
|---|---|---|---|
| Sega Ages OutRun (Japan) | boots to the START/attract screen | same screens, same timing | — |
| Amagi Shien (Japan) | SEGA → Cybersound → FMV intro | SEGA → Clip House → FMV intro, about 5 s behind stock (4.33 s of it is auth) | **hangs on the SEGA logo** |
| Hissatsu Pachinko Collection (Japan) (Rev A) | SEGA → SUNSOFT → intro | SEGA → SUNSOFT → intro | **hangs on the SEGA logo** |

`--busy-us 0` brings back the old behaviour, PAUSE right after a pause
command. It reproduces the hang the cart showed. In the log, the last command
is `11ff ffff` (seek, no change = pause). With 20 ms of BUSY the next
GetStatus reads `0080` (BUSY) and the game carries on. With 0 it reads `0180`
(PAUSE), and the game never sends another command. No FIFO underflows
(`event ff80`) in any run.

## Limits

- Mednafen's SH-2, SCU and A-bus timing aren't the cart's. In particular, the
  FPGA's SDRAM latency (DESIGN.md layer 1) isn't modelled, so ASR-type
  problems won't show here.
- MCU execution time is zero. SD read time is zero too: the drive model's
  timeline still holds, but SD stalls the cart could hit don't appear.
- CDDA goes through the I2S DMA model into the SCSP but hasn't been listened
  to or checked yet.
- `ssrun` has no WAV output and no save states.

## BIOS backup library redirect (`firmware/saturn/bupsd.c`)

`firmware/saturn/test/bupsd_test.bin` is another test cartridge: it calls the BIOS
backup library as a game does, against a card image in low work RAM, and
`emu/bupsd_redirect.py` runs it three times and checks the saves. `bupsd_boot.bin`
installs the hook and boots a real disc, to watch the vector at `0x06000358` with
`--dump`. Both use the US BIOS (the JP 1.01 image doesn't start these
cartridges). The AR4MP cartridge keeps its RAM in the `--out` folder, so use a
new folder after rebuilding a test cartridge. What it shows is in
`firmware/SD_SAVES.md`.

## Real-drive disc loader (`firmware/saturn/cdboot.c`)

The menu's loader for discs in the Saturn's own drive runs here as a test
cartridge, against Mednafen's own CD block (`--backend stock`):

```sh
make -C ../../firmware/saturn/test
./ssrun --backend stock --region na --cart ar4mp \
	--cart-rom ../../firmware/saturn/test/cdboot_test.bin \
	--cue "Game (Japan).cue" --out runs/cdboot --seconds 40 --shot 40
```

The cartridge authenticates the disc, reads the IP, rewrites its area for the
console and calls the BIOS's `loadcd_boot`. If that fails it sends a Get
Status command with CR2-CR4 = auth status, IP-read result and loadcd_boot's
return code, so the last line of `cdb.log` gives the failure.
