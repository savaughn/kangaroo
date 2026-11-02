# Saving to the SD card instead of the console's backup memory (firmware plan, for review)

Status: proposal, nothing implemented. Second route, for games in `1m`, `4m` or
`rom:` cart mode only; `fpga/SAVES.md` is the main route and comes first. It
shares that route's `.BUP` layout, which replaces the `<product-id>.bin` image
described below (see "Verified contract" there). Firmware-side write-up. The
cartridge-side design (an emulated backup cart in the FPGA) is in
`fpga/SAVES.md`; this file covers the route that needs no FPGA change.

## Goal

Game saves currently go to the console's own 32 KB backup memory, the same
as a disc. The goal is to have the firmware write them to a file on the SAROO
SD card instead, so a user can copy, archive or edit a save on a PC. The
console's internal memory is left alone and can be used as before for games
whose saves stay internal.

`firmware/README.md` says SAROO's SD-card save files are not used. This plan
changes that, per game, and only when the user opts in.

## What the firmware does today

- Saves go to console NVRAM. Nothing in `firmware/mcu/` or `firmware/saturn/`
  touches a save file. `saturn/main.h` still declares `bup_init`,
  `sys_bup_init`, `use_sys_bup` and `need_bup`, but the implementations were
  removed with the rest of the old patch code.
- The MCU already has what it needs to write files: FatFs on `0:` (`mcu/main.c`
  mounts it), and the SD writes for `leds.txt`, `menu_collections.dat` and
  `fw_bootlog.txt` show the pattern.
- The menu already reads per-game settings from `/SAROO/saroocfg.txt`
  (`cfg_load`, `cfg_get` in `mcu/main.c`), which is where the new option goes.

## Design: redirect the BIOS backup library

The Saturn BIOS does saves through its backup library (`BUP_*` calls). The
library's init vector sits in high work RAM at `0x06000358`, and the proposal
in `fpga/SAVES.md` (approach B) re-points it at our `bup_init`. Our handler
then serves the `BUP_*` calls from an SD-backed image instead of NVRAM.

Steps, in the order they run:

1. **Mount time.** The menu reads `backup = sd` for the game (see below). If
   set, the MCU loads `/SAROO/BACKUP/<product-id>.bin` (or creates it empty,
   formatted, if missing) into a RAM buffer in the cart's work area and tells
   the Saturn side through the mailbox that the SD backup is active.
2. **Boot handover.** The Saturn menu installs the `0x06000358` redirect
   before it jumps to the game, and keeps a small resident handler alive
   during play. This is the part the rest of the plan depends on, and it is
   the fragile part `fpga/SAVES.md` warns about.
3. **Play.** `BUP_*` calls read and write the RAM buffer. Writes mark their
   block range dirty.
4. **Flush.** The Saturn side posts a flush request to the MCU when a write
   burst settles, and unconditionally when the game returns to the menu. The
   MCU writes dirty blocks back to SD (see safety below).

Files stay per game, not one file for all games, so a user can take one save
without carrying the rest.

## Save file format

- Path: `/SAROO/BACKUP/<product-id>.bin`, where the product ID is the same
  string the menu uses for the `[<product ID>]` section (for example
  `T-18506G V1.300`, with the space and dots mapped to `_` for FAT).
- Contents: the backup memory image the BIOS sees, the same layout the
  console's Backup Manager writes, so an existing Saturn save tool can read
  it. Size is set by the BIOS device format and is not chosen by the firmware.
- The format signature and the block layout must be read from the BIOS, not
  guessed. This is an open item (below).

## saroocfg.txt

```
[global]
backup = internal      ; default: console memory, as today
; backup = sd          ; this firmware's save files on the SD card
```

`backup` is read per game the same way `cart_boot` is (per game, falling back
to `[global]`). Default is `internal`, so nothing changes for users who do not
set it.

## Power-loss safety

- Write each dirty block to a temp file, `fsync`-equivalent, then rename over
  the image. FatFs rename is the closest thing to atomic here; a power cut
  before the rename leaves the old save.
- Keep the last good image as `<product-id>.bak` until the new one is written.
- A flush that is interrupted at mount time must not overwrite the image with
  an empty buffer. Mount-time loads that fail must leave the menu in
  `internal` mode and say so on screen.

## Coexistence

- A game that uses `cart = 1m`/`4m`/`rom:` already occupies the cartridge
  slot. The redirect lives in work RAM, not in the cart, so it does not
  conflict with the RAM cart on the firmware side. Test this combination
  before enabling it by default.
- Games that poke backup hardware directly, not through `BUP_*`, will still
  write to console NVRAM. That is the same gap approach B has everywhere and
  is why `fpga/SAVES.md` prefers approach A for the long term.

## Testing

1. **Mednafen first** (`emu/mednafen`): check that the redirect catches the
   `BUP_*` calls a game makes, and that a save written in the emulator
   round-trips through `<product-id>.bin` across a reset.
2. **Hardware** via `firmware/fpga/TESTPLAN.md` (extend it with these checks): a game writes a save, reset, the
   save persists; the file appears on the SD and a PC save tool reads it; with
   `backup = internal` the file is not created and behaviour is unchanged.
3. Pull the card mid-flush and confirm the `.bak` image is intact.

## Open items

- Exact `BUP_*` entry points used by the games in `PATCH_MATRIX.md`, and the
  BIOS format signature, from a disassembly of the stock BIOS (the BIOS is
  not in this repo).
- Whether the resident handler fits in work RAM alongside the drive buffers
  in `mcu/drive.c` and the Saturn side's stack.
- Whether to keep this route at all if approach A lands first. If the FPGA
  backup cart works, this firmware route becomes a fallback for cart-less
  setups only.
