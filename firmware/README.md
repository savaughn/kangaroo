# Kangaroo: patch-free firmware for the SAROO cartridge

*Carries your games to the Saturn without cutting them open.* Where SAROO
patches each game in memory to make it boot, Kangaroo makes the emulated CD
block behave like a real Saturn drive — true seek times, BUSY windows,
sector-rate streaming, 4.45 s authentication — so the games just run.

Replaces SAROO's two software parts and keeps its FPGA bitstream:

The SD card mounts at `/Volumes/saturnsd` on the Mac.

| File on the SD card | Built from | Size |
|---|---|---|
| `/SAROO/mcuapp.bin` | `mcu/` (STM32H750, arm-none-eabi-gcc) | 42 KB |
| `/SAROO/ssfirm.bin` | `saturn/` (SH-2, the sh-elf GCC 3.4.3 from `../toolchain`) | 484 KB (incl. CJK font) |

```bash
make -C mcu          # -> mcu/build/mcuapp.bin
make -C saturn       # -> saturn/ssfirm.bin
./install.sh         # copy to /Volumes/saturnsd, keeping SAROO's as *_saroo.bin
./install.sh --restore
```

## How a game boots

SAROO patches the BIOS's boot code and each game's memory (`game_patch.c`,
about 80 entries). This firmware does neither:

1. The menu (`ssfirm.bin`) asks the MCU for the image list and mounts the
   one you pick. The MCU reads the game's product ID from its IP header and
   picks the cartridge mode and timing from `saroocfg.txt`.
2. The MCU hides the cartridge's boot header (16 bytes at CS0) and puts its
   emulated CD block into its power-on state.
3. A 72-byte stub in work RAM sets the cartridge mode and issues SMPC
   SYSRES.
4. The stock BIOS finds no bootable cartridge and boots the "CD" the normal
   way: init, TOC, authentication (the MCU answers "Saturn disc"), IP.BIN,
   first-read file.
5. Once the BIOS reads past the IP area, the MCU puts the header back, so
   Reset returns to the menu.

Saves go to the console's own backup memory, as with a real disc. SAROO's
SD-card save files are not used.

## What is different from SAROO's MCU firmware

- **Drive timing**, fitted to a real drive (`tests/cdtiming`, run2).
  Play, seek and pause read BUSY for 20 ms, then SEEK. Seeks take 96 ms
  for 300 sectors, 619 ms for 2,000, about 0.7 s for a full outward seek
  and 1 s inward. From the first report after the command, the position
  is the seek target. Data arrives at 150 sectors/s (2x) or 75 (1x), with
  the position reading the last sector + 1. At the end of a range the
  status is BUSY, PEND comes 14 ms later, then PAUSE. A full buffer stops
  the pickup, which resumes after a rotational wait. SAROO returns data
  at up to 11,000 sectors/s and seeks instantly.
- **Authentication** takes 4.45 s like the real drive: CSCT at 127 ms,
  EFLS at the end, position fields reading ffff meanwhile.
- **CD audio position and PEND.** Each I2S buffer slot records its FAD. The
  drive reports the sector that is playing, and raises PEND once the last
  one has played. SAROO reported the queued sector and raised PEND about
  0.43 s early, which is what broke music transitions (issues #338, #357).
- **No per-game workarounds** in the command layer: no Steam-Heart,
  Galaxy Fight or Sangokushi special cases, and no `play_delay`,
  `pend_delay` or `sector_delay` knobs.
- Get-then-delete removes every sector asked for, as the real block does.
  End-transfer counts words using the FPGA's own read counter.
- Large images seek in constant time (FatFS fast seek). Games are listed in
  alphabetical order.

## Game list

The menu reads `/SAROO/ISO` in SAROO's layouts: `<Game>/x.cue`, a loose
`x.iso` or `x.cue`, and `<Category>/<Game>/x.cue`. Entries are shown as
"Category / Game" in All and sorted A–Z. The Categories tab uses the folder
names under `/SAROO/ISO`; games without a category folder appear as Unfiled.
A folder with several images (one per disc, or patched copies) lists each
under its file name. `.cue` is preferred over `.iso` when a folder has both.

Folder names that end in a dot (`NiGHTS into Dreams...`) can't be opened:
FatFS drops trailing dots from paths. Rename those two folders.

## saroocfg.txt

Sections are `[global]` and `[<product ID>]` (SAROO's `[T-18506G V1.300]`
form matches too). Keys this firmware does not know, such as SAROO's
`M_xxxx` memory patches, are ignored.

```ini
[global]
timing = real        ; real (default) or fast
log = 1              ; MCU UART log level 0-3

[T-3101G]
cart = 1m            ; none, 1m, 4m (default), rom:/SAROO/ROM/file.bin
timing = fast
```

## Menu

The 320×240 screen keeps the title 16 pixels below the top edge and the
single row of controller hints 17 pixels above the bottom edge. Nine games
fit between the collection tabs and the footer. The hint labels are short:
**page**, **play/open**, **fast**, **favorite**, and **bk**. They change
with the current screen, so the category picker shows **open** and the boot
log shows **page** and **bk**.

| Button | Action |
|---|---|
| A / Start | boot with the configured timing |
| C | boot with fast loading (no seek or sector timing) |
| X | add or remove the selected game from Favorites |
| L / R | switch All, Favorites, Recent, Categories |
| Left / Right | page within the current list |
| Up / Down | move through the list |
| B | return from a category or the boot log |

Favorites and the last 16 launched games persist in
`/SAROO/menu_collections.dat`, keyed by image path so adding a game does not
move existing favorites. Categories follow the SD card's category folders;
there is no automatic genre classification. The menu uses 16×16 controller
icons from ElvGames' *Controller Buttons 16x16 Pixelart* pack. Its missing C
button and Saturn L/R labels were drawn to match the supplied sprites.
Credit: ElvGames.

The last two entries in All are **Boot the CD in the drive** (the FPGA hands the
bus back to the real CD block, then the console resets) and **Last boot
log**. The log lists the CD-block commands since the last boot (CR1–CR4,
then the response, and the HIRQ bits raised), with repeated status polls
folded into one line. The first 500 entries are kept and the rest is a
ring of the newest 1,800. A command that never finished shows as "...".
Lines starting `event ff..` come from the MCU: put results, buffer-full
stops, and a state snapshot once a second. The same log is written to
`/SAROO/fw_bootlog.txt` when the menu starts. If a game doesn't boot, press Reset and photograph
this screen.

## Tested

In the emulator (`../emu`, `fwtest.py`), 78 checks pass:

- Menu: list (sorted), mount with per-game settings, boot handover, header
  hide and restore.
- The BIOS's command sequence: init, TOC, authentication, the 16-sector IP
  read (105 ms; a real 2x drive takes about 112).
- ISO9660 directories and file reads, across a multi-file cue.
- CD audio: SEEK first, then the reported FAD advances at 75/s and stays
  within 2 sectors of the one playing. PEND arrives 3,000 ms into a
  3,000 ms track.
- Seek timing, repeat play, buffer full and resume, put transfers, no FIFO
  overflow.
- Get data raises only DRDY; EHST comes at End Data Transfer; End Data
  Transfer with nothing active answers ffff. Pause reads BUSY, then PAUSE.
  Authentication timing (CSCT, EFLS, status 4). Stop (seek to 0): BUSY
  with position ff, then STANDBY; a pause from there seeks to 150.
- OutRun's pattern: puts of 20/20/20/10/64/29 sectors into partitions 3-8
  while the drive streams into partition 0, then partition 8 read back.

**Headless Saturn (`../emu/mednafen`):** 50 Japanese games, most of them
ones SAROO patches, run 90 s against Mednafen's own CD block. All 50 get as
far as stock. See `COMPAT.md`, which also lists the games whose patches are
about cart RAM timing, which the emulator can't test.

**On a Saturn (JP, 2026-10-31):** the menu lists and boots games, and
OutRun (JP) boots through the stock BIOS from the emulated CD block, with
no patches, and plays normally with CD audio. The first hardware run found
a bug the emulator test had missed: get-then-delete kept a sector the game
had read only partly, so OutRun's data came out shifted.
Amagi Shien (Japan) and Hissatsu Pachinko Collection (Japan), which SAROO
patches because they hang at the SEGA logo, boot unpatched: like a real drive, the status now reads BUSY for
20 ms after a pause instead of going straight to PAUSE. The later drive
changes above (seek position, auth timing, end of range, report rate, stop) have
not been on hardware yet.

## Not covered (yet)

- The FPGA's cartridge-RAM timing (games that program ASR without wait
  states). This needs the FPGA work in `DESIGN.md`.
- MPEG card commands (answered as "no card"), CD+G subcode (empty packs),
  modem games, and cheat or debugger hooks.
- FPGA/MCU firmware updates from the menu. Use SAROO's firmware for those,
  then reinstall.
