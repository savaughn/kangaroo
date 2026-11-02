# Updating the MCU app and ssfirm from the menu

Status: implemented (2026-11-01), tested in the emulator only (`emu/fwtest.py`);
not run on hardware. Item 6 of `todo.md` assumed this needed a bootloader
design. It does not: on this cart both files are loaded from the SD card on
every boot, so an update is a file replace, and nothing here erases or
programs the MCU's flash, the bootloader or the SPI config.

## How each file reaches execution

**mcuapp.bin.** `SAROO/Firm_MCU/Main/main.c` `load_app()` (built into the
flash bootloader, Keil target "BootLoader", `-DBOOT`) opens
`/SAROO/mcuapp.bin`, `f_read`s the whole file to address 0 (ITCM), loads MSP
from word 0, sets the reset vector from word 1 and jumps. It runs after the
bootloader's own SD mount and `fpga_config()`, on every power-on, with no
checksum or size check. If the file is missing it logs "NO mcuapp file found",
blinks the no-firmware LED event and falls into the bootloader shell. The
app's own link script (`mcu-gcc/app.ld`) puts code in the 64 KB ITCM at 0,
`.data` in DTCM (`0x20000000`, 128 KB) with its load image in ITCM, and the
start-up (`mcu-gcc/startup.c`) copies `.data` itself.

Other evidence that it is a file load: `mcu-gcc/README.md` records a GCC build
verified on hardware by replacing the file (and going back to the Keil build by
copying `mcuapp_keil_v0.7.bin` over it), and `install.sh` and this project's
whole development loop do exactly that.

**ssfirm.bin.** `mcu/main.c` `load_firmware()` reads `/SAROO/ssfirm.bin` into
cart SDRAM at `FIRM_ADDR` on each start-up (`f_read` of the whole file). The
file is the CS0 boot header and menu; the next area, `LIST_ADDR`, starts at
`0x80000`.

**Not determined.** The bootloader binary is not in the repo, and no
bootloader image was read. The statement about it comes from the bootloader
source in `SAROO/Firm_MCU` (same project, target BootLoader) and the
hardware-verified file swap above. If the flashed bootloader were a different
build from that source, the swap evidence still holds for the observed
behaviour, but the missing-file and no-validation details would be unconfirmed.
`flash_update()` in the same source (flashes `/SAROO/update/mcuboot.bin` to the
MCU's flash) exists; this work does not use or call it.

## What is staged and how it is checked

Stage `/SAROO/update/mcuapp.bin` and `/SAROO/update/ssfirm.bin` (same names as
the installed files). The Start page rows **Update MCU app** and **Update
ssfirm** show the staged size, or why the file is rejected, or "none staged";
the version rows above them show what is running. An old MCU answers the
check with -1 and the rows say "MCU too old". The checks run in the MCU
(`mcu/fwupdate.c`), before anything is written:

- mcuapp: 1 KB to 64 KB (ITCM); initial SP in DTCM, 4-byte aligned; every
  non-zero entry of the 166-word vector table is a Thumb address past the
  table and inside the file; reset vector non-zero. SAROO's stock v0.7 and
  v0.9 images and our builds all pass.
- ssfirm: 16 KB to 512 KB; "SEGA SEGASATURN " at offset 0; the IP size at
  `0xe0` between 0x100 and the file size.

A refused file leaves the card byte for byte as it was, and the menu says why.
The check is of shape, not of content: a valid image that is the wrong build
still passes.

## Replace order and power loss

`MC_FW_UPDATE` (`0x0111`, arg 1 mcuapp, 2 ssfirm), in `fw_update()`:

1. Validate the staged file.
2. Copy it to `/SAROO/<name>.new` and read it back (size and CRC-32 against
   what was read from the staged file). On failure delete `.new`.
3. Delete `<name>.bak`, rename `<name>.bin` to `<name>.bak`.
4. Rename `<name>.new` to `<name>.bin` (FatFs `f_rename` does not replace, hence
   steps 3 and 4). If this fails, put `.bak` back.
5. Delete the staged file.

`install.sh`'s `mcuapp_saroo.bin` and `ssfirm_saroo.bin` are never touched.

A power cut before step 3 leaves the old file under its name; a stale `.new` is
overwritten by the next update. A cut after step 4 leaves the new file; a
staged file left behind just offers the same update again. Steps 3 to 4 are
two directory writes (milliseconds, no data copied), and between them there is
no `<name>.bin`:

- ssfirm: the MCU is running, and `fw_recover()` at start-up finds no
  `ssfirm.bin` and renames `.new` (complete, since it is only renamed after its
  read-back) or else `.bak` into place. Tested in `fwtest.py`.
- mcuapp: the bootloader finds no file and the cart does not start. That is
  the single window with no automatic recovery. Recover with the card in a PC:
  in `/SAROO`, rename `mcuapp.new` to `mcuapp.bin` (or `mcuapp.bak` if there is
  no `.new`). The card is removable, so this is not a brick.

FAT is not journalled: a cut during a single rename could in principle leave
both names pointing at the same data, which both recover paths tolerate. That
case was not tested.

After a successful update the menu asks for a power cycle; the running copies
(ITCM, cart SDRAM) are unchanged until then.

## Left out

- No staged version string: the rows show the staged size only, since neither
  image carries a version field the MCU could read without running it.
- No check that a staged ssfirm suits the running MCU, or the reverse.
- The FPGA update is separate (`MC_FPGA_CHECK`/`MC_FPGA_UPDATE`).
